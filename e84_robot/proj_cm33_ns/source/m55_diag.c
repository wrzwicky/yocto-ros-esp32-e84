#include <stdio.h>
#include <stdint.h>
#include <inttypes.h>

#include "cybsp.h"
#include "FreeRTOS.h"
#include "task.h"
#include "m55_result.h"
#include "m55_diag.h"

#define TEST_IMAGE_HASH  0xa70a77a3u

static int slot_done(int i, m55_result_t *out)
{
    volatile m55_result_t *s = M55_RESULT(i);

#if defined(DCACHE_PRESENT) && (DCACHE_PRESENT == 1U)
    SCB_InvalidateDCache_by_Addr((uint32_t *)(void *)s,
                                (int32_t)sizeof *s);
#endif

    if (s->magic != M55_RESULT_MAGIC || s->state != M55_STATE_DONE) {
        return 0;
    }

    out->version       = s->version;
    out->seq           = s->seq;
    out->status        = s->status;
    out->out_hash      = s->out_hash;
    out->decode_cycles = s->decode_cycles;
    out->invoke_cycles = s->invoke_cycles;

    for (int k = 0; k < M55_TOP_N; k++) {
        out->top_idx[k] = s->top_idx[k];
        out->top_q[k]   = s->top_q[k];
    }

    return 1;
}

static void print_slot(int i, const m55_result_t *r)
{
    printf("[m55] slot %d: status=%" PRId32 " hash=0x%08" PRIx32
           "%s invoke=%" PRIu32 " cyc decode=%" PRIu32 " cyc\r\n",
           i, r->status, r->out_hash,
           (i == 0 && r->out_hash == TEST_IMAGE_HASH)
               ? " (matches npu_bench)" : "",
           r->invoke_cycles, r->decode_cycles);

    printf("[m55]   top:");
    for (int k = 0; k < M55_TOP_N; k++) {
        printf(" %u(%d)", (unsigned)r->top_idx[k], (int)r->top_q[k]);
    }
    printf("\r\n");
}

static void m55_diag_task(void *arg)
{
    (void)arg;

    m55_result_t r[2];
    int got[2] = {0, 0};

    vTaskDelay(pdMS_TO_TICKS(5000));

    for (int t = 0; t < 60 && !(got[0] && got[1]); t++) {
        for (int i = 0; i < 2; i++) {
            if (!got[i] && slot_done(i, &r[i])) {
                got[i] = 1;
                print_slot(i, &r[i]);
            }
        }
        vTaskDelay(pdMS_TO_TICKS(1000));
    }

    if (!(got[0] && got[1])) {
        printf("[m55] no result after 65 s (slots done: %d %d)\r\n",
               got[0], got[1]);
    }

    vTaskDelete(NULL);
}

void m55_diag_start(void)
{
    xTaskCreate(m55_diag_task, "m55diag", 1024, NULL,
                tskIDLE_PRIORITY + 1, NULL);
}

void m55_diag_init_shared(void)
{
    volatile uint32_t *p = (volatile uint32_t *)(void *)M55_RESULT(0);

    for (unsigned i = 0;
         i < (2u * sizeof(m55_result_t)) / 4u;
         i++) {
        p[i] = 0u;
    }

#if defined(DCACHE_PRESENT) && (DCACHE_PRESENT == 1U)
    SCB_CleanDCache_by_Addr((uint32_t *)(void *)p,
                            (int32_t)(2u * sizeof(m55_result_t)));
#endif

    __DSB();
}
