/*
 * m55_mailbox_task.c
 *
 * CM55 side of the CM33 <-> CM55 frame mailbox. The memory layout and the one-writer-per-block
 * rules are described in m55_mailbox.h.
 *
 * The CM33 writes one JPEG request at a time into shared memory. This loop polls for a new
 * request, copies it into private memory, checks it, runs the model on it and publishes the
 * answer. The CM55 never writes the request block, and the CM33 never writes the result or
 * alive blocks.
 *
 * Sequence numbers only ever increase. After a CM55 restart the loop resumes from the last
 * answer it published, so a request that was taken but never answered is processed again.
 */
#include <string.h>
#include <stdint.h>
#include "cybsp.h"
#include "FreeRTOS.h"
#include "task.h"
#include "m55_mailbox.h"
#include "ml_infer.h"
#include "m55_status.h"
#include "m55_mailbox_task.h"

/* How long to sleep when there is no new request. */
#define IDLE_POLL_INTERVAL_MS         10u

/* Cache maintenance works on whole cache lines, so shared buffers are sized and aligned to them. */
#define CACHE_LINE_BYTES              32u
#define WORD_SIZE_BYTES               4u

_Static_assert((M55_MBX_PAYLOAD_MAX % CACHE_LINE_BYTES) == 0u, "payload size must be whole cache lines");

/*
 * Every JPEG file starts with the start-of-image marker (FF D8) followed by the FF that begins
 * the first segment. Anything else in a request is not a JPEG.
 */
#define JPEG_SIGNATURE_BYTES          3u
static const uint8_t jpeg_signature[JPEG_SIGNATURE_BYTES] = { 0xFFu, 0xD8u, 0xFFu };

/*
 * Private copy of the request's JPEG. Working from a copy lets the CM33 reuse the shared
 * payload area as soon as the copy is done, while the CM55 is still decoding.
 * It also ensures that if the checksum matches, the buffer will not have been altered.
 */
static uint8_t request_jpeg_copy[M55_MBX_PAYLOAD_MAX] __attribute__((aligned(CACHE_LINE_BYTES)));

/* Sequence number of the newest request this core has copied out of shared memory. */
static uint32_t last_taken_sequence;

/* True if the data is long enough to hold a JPEG signature and starts with one. */
static bool starts_with_jpeg_signature(const uint8_t *data, uint32_t byte_count)
{
    if (byte_count < JPEG_SIGNATURE_BYTES) {
        return false;
    }
    return memcmp(data, jpeg_signature, JPEG_SIGNATURE_BYTES) == 0;
}

static uint32_t round_up_to_cache_line(uint32_t byte_count)
{
    return (byte_count + CACHE_LINE_BYTES - 1u) & ~(CACHE_LINE_BYTES - 1u);
}

/*
 * Prepare the result block at startup. If it already holds a valid block (the CM55 restarted
 * while the CM33 kept running), continue from the last answer that was published so unanswered
 * requests are redone. Otherwise (power-up, random memory) clear it and start from sequence 0.
 */
static void initialize_result_block(volatile m55_mbx_res_t *result_block)
{
    m55_mbx_inval(result_block, sizeof *result_block);
    if (result_block->magic == M55_MBX_MAGIC_RES && result_block->version == M55_MBX_VERSION) {
        last_taken_sequence = result_block->done_seq;
        return;
    }

    volatile uint32_t *block_words = (volatile uint32_t *)(void *)result_block;
    for (unsigned word_index = 0; word_index < sizeof *result_block / WORD_SIZE_BYTES; word_index++) {
        block_words[word_index] = 0u;
    }
    result_block->version = M55_MBX_VERSION;
    result_block->magic = M55_MBX_MAGIC_RES;
    m55_mbx_clean(result_block, sizeof *result_block);
    last_taken_sequence = 0;
}

/* Tell the CM33 the request payload has been copied out and may be overwritten. */
static void publish_request_taken(volatile m55_mbx_res_t *result_block, uint32_t request_sequence)
{
    result_block->taken_seq = request_sequence;
    m55_mbx_clean(result_block, sizeof *result_block);
}

/*
 * Publish the answer to a request. The sequence number is written first and last, with barriers
 * in between, so the CM33 can tell a complete result (both equal) from one still being written.
 */
static void publish_inference_result(volatile m55_mbx_res_t *result_block,
                                     uint32_t request_sequence,
                                     const m55_result_t *inference_result)
{
    result_block->begin_seq = request_sequence;
    __DMB();
    result_block->status = inference_result->status;
    result_block->out_hash = inference_result->out_hash;
    result_block->decode_cycles = inference_result->decode_cycles;
    result_block->invoke_cycles = inference_result->invoke_cycles;
    for (int rank = 0; rank < M55_TOP_N; rank++) {
        result_block->top_idx[rank] = inference_result->top_idx[rank];
        result_block->top_q[rank] = inference_result->top_q[rank];
    }
    __DMB();
    result_block->done_seq = request_sequence;
    m55_mbx_clean(result_block, sizeof *result_block);
}

void m55_mailbox_run(bool ml_ready)
{
    volatile m55_mbx_req_t   *request_header = M55_MBX_REQ;
    volatile m55_mbx_res_t   *result_block   = M55_MBX_RES;
    volatile m55_mbx_alive_t *alive_block    = M55_MBX_ALIVE;

    initialize_result_block(result_block);

    for (;;) {
        /*
         * Show the CM33 that this core is alive. It can tell a slow inference from a dead core
         * by whether this counter keeps changing.
         */
        alive_block->heartbeat = alive_block->heartbeat + 1u;
        m55_mbx_clean(alive_block, sizeof *alive_block);

        /*
         * Look for a new request. Only a complete, valid request that is newer than the last one
         * taken counts. Otherwise sleep briefly and look again.
         */
        m55_mbx_inval(request_header, sizeof *request_header);
        bool new_request_available = m55_mbx_req_valid(request_header) &&
                                     request_header->state == M55_MBX_STATE_READY &&
                                     request_header->seq > last_taken_sequence;
        if (!new_request_available) {
            vTaskDelay(pdMS_TO_TICKS(IDLE_POLL_INTERVAL_MS));
            continue;
        }

        const uint32_t request_sequence = request_header->seq;
        const uint32_t jpeg_length      = request_header->len;
        const uint32_t expected_crc     = request_header->crc32;

        m55_result_t inference_result;
        memset(&inference_result, 0, sizeof inference_result);
        int status = 0;

        /*
         * Reject impossible lengths. Otherwise copy the payload into private memory, then read
         * the header again: if the sequence number changed during the copy the data may be a mix
         * of two requests, so discard it and look again.
         */
        if (jpeg_length == 0u || jpeg_length > M55_MBX_PAYLOAD_MAX) {
            status = M55_STATUS_MAILBOX_BAD_LENGTH;
        } else {
            Cy_GPIO_Write(CYBSP_LED_RGB_GREEN_PORT, CYBSP_LED_RGB_GREEN_PIN, CYBSP_LED_STATE_ON);
            m55_mbx_inval(M55_MBX_PAYLOAD, round_up_to_cache_line(jpeg_length));
            memcpy(request_jpeg_copy, (const void *)M55_MBX_PAYLOAD, jpeg_length);
            m55_mbx_inval(request_header, sizeof *request_header);
            if (request_header->seq != request_sequence) {
                continue;
            }
        }

        /* Record that this request has been taken. From now on the CM33 may overwrite the payload. */
        last_taken_sequence = request_sequence;
        publish_request_taken(result_block, request_sequence);

        /*
         * Check the copy against the CRC the CM33 computed, then confirm it starts like a JPEG,
         * then decode and run the model.
         * If the model never loaded, every request is answered with an error instead of silence.
         */
        if (status == 0 && m55_mbx_crc32(request_jpeg_copy, jpeg_length) != expected_crc) {
            status = M55_STATUS_MAILBOX_BAD_CRC;
        }
        if (status == 0 && !starts_with_jpeg_signature(request_jpeg_copy, jpeg_length)) {
            status = M55_STATUS_JPEG_BAD_HEADER;
        }
        if (status == 0) {
            status = ml_ready ? ml_infer_run_jpeg(request_jpeg_copy, jpeg_length, &inference_result)
                              : M55_STATUS_MODEL_NOT_LOADED;
        }

        /* Publish the answer, whether it is a real result or an error status. */
        inference_result.status = status;
        publish_inference_result(result_block, request_sequence, &inference_result);
        Cy_GPIO_Write(CYBSP_LED_RGB_GREEN_PORT, CYBSP_LED_RGB_GREEN_PIN, CYBSP_LED_STATE_OFF);
    }
}
