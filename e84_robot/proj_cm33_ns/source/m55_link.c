#include <stdio.h>
#include <string.h>
#include <inttypes.h>

#include "cybsp.h"
#include "FreeRTOS.h"
#include "task.h"
#include "m55_mailbox.h"
#include "m55_link.h"
#include "m55_status.h"

#define STALL_MS       2000u
#define SLOW_WARN_MS   2000u
#define PRINT_EVERY_MS 1000u
#define M55_CLK_KHZ    400000u
#define SCORE_NUM      4481u
#define SCORE_MILLI(q) ((uint32_t)(((int)(q) + 128) * SCORE_NUM / 1000u))

static const char *const k_coco[80] = {
    "person", "bicycle", "car", "motorcycle", "airplane", "bus",
    "train", "truck", "boat", "traffic light", "fire hydrant", "stop sign",
    "parking meter", "bench", "bird", "cat", "dog", "horse",
    "sheep", "cow", "elephant", "bear", "zebra", "giraffe",
    "backpack", "umbrella", "handbag", "tie", "suitcase", "frisbee",
    "skis", "snowboard", "sports ball", "kite", "baseball bat", "baseball glove",
    "skateboard", "surfboard", "tennis racket", "bottle", "wine glass", "cup",
    "fork", "knife", "spoon", "bowl", "banana", "apple",
    "sandwich", "orange", "broccoli", "carrot", "hot dog", "pizza",
    "donut", "cake", "chair", "couch", "potted plant", "bed",
    "dining table", "toilet", "tv", "laptop", "mouse", "remote",
    "keyboard", "cell phone", "microwave", "oven", "toaster", "sink",
    "refrigerator", "book", "clock", "vase", "scissors", "teddy bear",
    "hair drier", "toothbrush"
};

static uint32_t s_next_seq, s_sent_seq, s_hb_seen, s_ok, s_err;
static bool s_outstanding, s_stall_reported, s_printed_once;
static TickType_t s_sent_tick, s_hb_tick, s_last_print, s_last_slow;

static uint32_t ms_since(TickType_t t)
{
    return (uint32_t)((xTaskGetTickCount() - t) * portTICK_PERIOD_MS);
}

static const char *cls_name(unsigned i)
{
    return i < 80u ? k_coco[i] : "?";
}

__attribute__((weak)) void m55_link_recover(void)
{
    printf("[m55] no recovery action configured yet\r\n");
}

void m55_link_init(void)
{
    const uint32_t m = m55_mbx_max_seq();
    s_sent_seq = m;
    s_next_seq = m + 1u;
    s_outstanding = false;

    printf("[m55] link ready, starting at seq %" PRIu32 "\r\n",
           s_next_seq);
}

bool m55_link_ready(void)
{
    return !s_outstanding;
}

bool m55_link_send(const uint8_t *jpg, uint32_t len)
{
    if (len == 0u || len > M55_MBX_PAYLOAD_MAX) {
        return false;
    }

    volatile m55_mbx_req_t *q = M55_MBX_REQ;
    const uint32_t seq = s_next_seq;
    const uint32_t crc = m55_mbx_crc32(jpg, len);

    /* Hide the old request while rewriting it. */
    q->state = M55_MBX_STATE_IDLE;
    m55_mbx_clean(q, sizeof *q);

    memcpy((void *)M55_MBX_PAYLOAD, jpg, len);
    m55_mbx_clean(M55_MBX_PAYLOAD, (len + 31u) & ~31u);

    q->magic   = M55_MBX_MAGIC_REQ;
    q->version = M55_MBX_VERSION;
    q->seq     = seq;
    q->seq_inv = ~seq;
    q->len     = len;
    q->crc32   = crc;

    __DMB();
    q->state = M55_MBX_STATE_READY; /* Publish READY last. */
    m55_mbx_clean(q, sizeof *q);

    m55_mbx_inval(M55_MBX_ALIVE, sizeof(m55_mbx_alive_t));
    s_hb_seen = M55_MBX_ALIVE->heartbeat;
    s_sent_tick = s_hb_tick = xTaskGetTickCount();
    s_stall_reported = false;
    s_sent_seq = seq;
    s_next_seq = seq + 1u;
    s_outstanding = true;

    return true;
}

/*
 * The newest result as JSON text, waiting for the micro-ROS task to publish it. A result that
 * has not been published yet is replaced by a newer one. Class and error names contain no
 * quote characters, so no JSON escaping is needed.
 */
static char     latest_json[M55_LINK_JSON_CAPACITY];
static size_t   latest_json_length;
static uint32_t latest_json_serial;

static void store_latest_json(const char *json, int length)
{
    if (length <= 0 || (size_t)length >= sizeof latest_json) {
        return;
    }
    taskENTER_CRITICAL();
    memcpy(latest_json, json, (size_t)length + 1u);
    latest_json_length = (size_t)length;
    latest_json_serial++;
    taskEXIT_CRITICAL();
}

/* Build the JSON for a successful result: top classes with scores, and the CM55 timings. */
static void store_result_json(uint32_t sequence, const uint8_t class_index[M55_TOP_N],
                              const int8_t quantized_score[M55_TOP_N],
                              uint32_t invoke_cycles, uint32_t decode_cycles)
{
    char json[M55_LINK_JSON_CAPACITY];
    int length = snprintf(json, sizeof json, "{\"seq\":%" PRIu32 ",\"status\":0,\"top\":[", sequence);
    for (int rank = 0; rank < M55_TOP_N && length > 0 && (size_t)length < sizeof json; rank++) {
        const uint32_t score_milli = SCORE_MILLI(quantized_score[rank]);
        length += snprintf(json + length, sizeof json - (size_t)length, "%s[\"%s\",%u.%03u]",
                           rank ? "," : "", cls_name(class_index[rank]),
                           (unsigned)(score_milli / 1000u), (unsigned)(score_milli % 1000u));
    }
    if (length > 0 && (size_t)length < sizeof json) {
        length += snprintf(json + length, sizeof json - (size_t)length,
                           "],\"invoke_ms\":%u,\"decode_ms\":%u}",
                           (unsigned)(invoke_cycles / M55_CLK_KHZ), (unsigned)(decode_cycles / M55_CLK_KHZ));
    }
    store_latest_json(json, length);
}

/* Build the JSON for a request the CM55 could not answer. */
static void store_error_json(uint32_t sequence, int32_t status)
{
    char json[M55_LINK_JSON_CAPACITY];
    const int length = snprintf(json, sizeof json, "{\"seq\":%" PRIu32 ",\"status\":%d,\"error\":\"%s\"}",
                                sequence, (int)status, m55_status_text(status));
    store_latest_json(json, length);
}

size_t m55_link_take_result_json(char *destination, size_t capacity, uint32_t *serial_seen)
{
    size_t copied = 0;
    taskENTER_CRITICAL();
    if (latest_json_serial != *serial_seen && latest_json_length < capacity) {
        memcpy(destination, latest_json, latest_json_length + 1u);
        copied = latest_json_length;
        *serial_seen = latest_json_serial;
    }
    taskEXIT_CRITICAL();
    return copied;
}

void m55_link_poll(void)
{
    if (!s_outstanding) {
        return;
    }

    volatile m55_mbx_res_t *res = M55_MBX_RES;
    m55_mbx_inval(res, sizeof *res);

    if (res->magic == M55_MBX_MAGIC_RES &&
        res->begin_seq == s_sent_seq &&
        res->done_seq == s_sent_seq) {

        const int32_t status = res->status;
        const uint32_t invoke = res->invoke_cycles;
        const uint32_t decode = res->decode_cycles;
        uint8_t idx[M55_TOP_N];
        int8_t q[M55_TOP_N];

        for (int k = 0; k < M55_TOP_N; k++) {
            idx[k] = res->top_idx[k];
            q[k] = res->top_q[k];
        }

        /* Re-read sequence markers to reject a torn result. */
        m55_mbx_inval(res, sizeof *res);
        if (res->begin_seq == s_sent_seq &&
            res->done_seq == s_sent_seq) {

            s_outstanding = false;

            if (status != 0) {
                s_err++;
                printf("[m55 seq=%" PRIu32 "] error status=%d (%s) (ok=%" PRIu32
                       " err=%" PRIu32 ")\r\n",
                       s_sent_seq, (int)status, m55_status_text(status), s_ok, s_err);
                store_error_json(s_sent_seq, status);
            } else {
                s_ok++;
                store_result_json(s_sent_seq, idx, q, invoke, decode);

                if (!s_printed_once ||
                    ms_since(s_last_print) >= PRINT_EVERY_MS) {
                    s_printed_once = true;
                    s_last_print = xTaskGetTickCount();

                    const uint32_t a = SCORE_MILLI(q[0]);
                    const uint32_t b = SCORE_MILLI(q[1]);

                    printf("[m55 seq=%" PRIu32 "] %s %u.%03u, %s %u.%03u"
                           " | invoke %u ms, decode %u ms\r\n",
                           s_sent_seq,
                           cls_name(idx[0]), (unsigned)(a / 1000u),
                           (unsigned)(a % 1000u),
                           cls_name(idx[1]), (unsigned)(b / 1000u),
                           (unsigned)(b % 1000u),
                           (unsigned)(invoke / M55_CLK_KHZ),
                           (unsigned)(decode / M55_CLK_KHZ));
                }
            }
            return;
        }
    }

    /* Still waiting: is the CM55 alive? */
    m55_mbx_inval(M55_MBX_ALIVE, sizeof(m55_mbx_alive_t));
    const uint32_t hb = M55_MBX_ALIVE->heartbeat;

    if (hb != s_hb_seen) {
        s_hb_seen = hb;
        s_hb_tick = xTaskGetTickCount();
        s_stall_reported = false;
    }

    if (ms_since(s_hb_tick) >= STALL_MS) {
        if (!s_stall_reported) {
            s_stall_reported = true;
            printf("[m55] heartbeat frozen for %u ms, seq %" PRIu32
                   " unanswered\r\n",
                   (unsigned)ms_since(s_hb_tick), s_sent_seq);
            m55_link_recover();
        }
    } else if (ms_since(s_sent_tick) >= SLOW_WARN_MS &&
               ms_since(s_last_slow) >= SLOW_WARN_MS) {
        s_last_slow = xTaskGetTickCount();
        printf("[m55] seq %" PRIu32
               " slow: %u ms, heartbeat still advancing\r\n",
               s_sent_seq, (unsigned)ms_since(s_sent_tick));
    }
}
