#pragma once
#include <stdint.h>
#include "cybsp.h"       /* CYMEM_m33_m55_shared_* from the generated cymem header */

/* Compact CM55 -> CM33 result, in m33_m55_shared (temporary Task 2 handoff;
 * Task 3 replaces this with the real mailbox protocol). */
#define M55_SHARED_BASE   ((uintptr_t)CYMEM_m33_m55_shared_START)   /* set in Device Configurator */
#define M55_RESULT_MAGIC  0x4D353552u        /* 'M55R' */
#define M55_STATE_IDLE    0u
#define M55_STATE_DONE    2u
#define M55_TOP_N         5

typedef struct {
    volatile uint32_t magic;
    uint32_t version;
    uint32_t seq;
    volatile uint32_t state;      /* written last */
    int32_t  status;              /* 0 = ok */
    uint32_t out_hash;            /* FNV-1a over the model output */
    uint32_t decode_cycles;       /* DWT cycles, JPEG slot only */
    uint32_t invoke_cycles;       /* DWT cycles for mtb_ml_model_invoke */
    uint8_t  top_idx[M55_TOP_N];  /* class indices, best first */
    int8_t   top_q[M55_TOP_N];    /* quantized scores */
    uint8_t  pad[2];
} m55_result_t;

_Static_assert(sizeof(m55_result_t) == 44, "m55_result_t layout");
_Static_assert(2u * sizeof(m55_result_t) <= CYMEM_m33_m55_shared_SIZE, "result slots do not fit in m33_m55_shared");
_Static_assert((CYMEM_m33_m55_shared_START % 32u) == 0u, "m33_m55_shared must be 32-byte aligned");

#define M55_SLOT_TENSOR  0       /* fixed g_test_image */
#define M55_SLOT_JPEG    1       /* frame_jpg through jpeg_to_tensor */
#define M55_RESULT(i)    (((volatile m55_result_t *)M55_SHARED_BASE) + (i))
