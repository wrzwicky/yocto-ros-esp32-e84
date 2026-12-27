#if defined(__ARM_FEATURE_MVE) && (__ARM_FEATURE_MVE & 1)
#include <arm_mve.h>
#define HAVE_MVE_SCAN 1
#endif
#include <stdint.h>
#include <string.h>

#include "cybsp.h"
#include "mtb_ml_common.h"
#include "mtb_ml.h"
#include "mtb_ml_model.h"
#include MTB_ML_INCLUDE_MODEL_FILE(MODEL_NAME)
#include "jpeglib.h"
#include "jpeg_tensor.h"

#include "ml_infer.h"
#include "m55_status.h"


#define IN_BYTES         (256 * 256 * 3)
#define NPOS             1344                    /* 32^2 + 16^2 + 8^2 */
#define BOX_CH           4
#define NCLS             80
#define MTB_ML_PRIORITY  (3)                     /* NPU interrupt; LPTimer uses 1 */
#define TEST_IMAGE_HASH  0xa70a77a3u             /* npu_bench expected output hash */

extern const int8_t g_test_image[];                          /* test_image.c */
extern const unsigned char frame_jpg[];                      /* frame_jpg.c */
extern unsigned int frame_jpg_len;

static mtb_ml_model_t *s_model;
static MTB_ML_DATA_T  *s_out;
static int             s_out_size;

static uint32_t fnv1a(const uint8_t *p, size_t n)
{ uint32_t h = 2166136261u; while (n--) { h ^= *p++; h *= 16777619u; } return h; }

static int8_t row_max(const int8_t *row)       /* NPOS = 84 * 16, no tail */
{
#if defined(HAVE_MVE_SCAN)
    int8x16_t acc = vdupq_n_s8(-128);
    for (int p = 0; p < NPOS; p += 16) { acc = vmaxq_s8(acc, vld1q_s8(row + p)); }
    return vmaxvq_s8(-128, acc);
#else
    int8_t m = -128;
    for (int p = 0; p < NPOS; p++) { if (row[p] > m) { m = row[p]; } }
    return m;
#endif
}

/* out is [84][1344] channel-major: channels 0-3 box, 4..83 class scores */
static void class_max_all(const int8_t *out, int8_t best[NCLS])
{
    for (int c = 0; c < NCLS; c++) { best[c] = row_max(out + (BOX_CH + c) * NPOS); }
}

static void top_n(const int8_t best[NCLS], m55_result_t *r)
{
    uint8_t used[NCLS] = {0};
    for (int k = 0; k < M55_TOP_N; k++) {
        int bi = -1, bv = -129;
        for (int c = 0; c < NCLS; c++) {
            if (!used[c] && best[c] > bv) { bv = best[c]; bi = c; }
        }
        used[bi] = 1;
        r->top_idx[k] = (uint8_t)bi;
        r->top_q[k]   = (int8_t)bv;
    }
}

cy_rslt_t ml_infer_init(void)
{
    DCB->DEMCR |= DCB_DEMCR_TRCENA_Msk;          /* DWT cycle counter */
    DWT->CYCCNT = 0;
    DWT->CTRL  |= DWT_CTRL_CYCCNTENA_Msk;

    mtb_ml_init(MTB_ML_PRIORITY);

    mtb_ml_model_bin_t model_bin = {MTB_ML_MODEL_BIN_DATA(MODEL_NAME)};
    cy_rslt_t rc = mtb_ml_model_init(&model_bin, NULL, &s_model);
    if (CY_RSLT_SUCCESS != rc) { return rc; }

    mtb_ml_model_get_output_tensor(s_model, &s_out, &s_out_size, 0);
    if (s_out_size != (BOX_CH + NCLS) * NPOS) { return (cy_rslt_t)-1; }
    return CY_RSLT_SUCCESS;
}

static int invoke_and_scan(m55_result_t *r)
{
    uint32_t t0 = DWT->CYCCNT;
    cy_rslt_t rc = mtb_ml_model_invoke(s_model);
    r->invoke_cycles = DWT->CYCCNT - t0;
    if (CY_RSLT_SUCCESS != rc) { return M55_STATUS_INFER_INVOKE_FAILED; }

    int8_t best[NCLS];
    class_max_all((const int8_t *)s_out, best);
    top_n(best, r);
    r->out_hash = fnv1a((const uint8_t *)s_out, (size_t)s_out_size);
    return 0;
}

int ml_infer_run_tensor(const int8_t *input, m55_result_t *r)
{
    memset(r, 0, sizeof *r);
    if (CY_RSLT_SUCCESS != mtb_ml_model_inputs(s_model, (MTB_ML_DATA_T *)input, 0)) { return M55_STATUS_INFER_SET_INPUT_FAILED; }
    return invoke_and_scan(r);
}

int ml_infer_run_jpeg(const unsigned char *jpg, unsigned long len, m55_result_t *r)
{
    memset(r, 0, sizeof *r);
    uint32_t t0 = DWT->CYCCNT;
    int rc = jpeg_to_tensor(jpg, len, (int8_t *)s_model->inputs[0].ptr, ML_JPEG_DCT);
    r->decode_cycles = DWT->CYCCNT - t0;
    if (rc) { return rc; }                       /* an M55_STATUS_JPEG_* code */
    return invoke_and_scan(r);
}

void ml_result_publish(int slot, const m55_result_t *r)
{
    volatile m55_result_t *d = M55_RESULT(slot);
    d->state = M55_STATE_IDLE;
    d->version = 1u;
    d->seq = r->seq;
    d->status = r->status;
    d->out_hash = r->out_hash;
    d->decode_cycles = r->decode_cycles;
    d->invoke_cycles = r->invoke_cycles;
    for (int k = 0; k < M55_TOP_N; k++) { d->top_idx[k] = r->top_idx[k]; d->top_q[k] = r->top_q[k]; }
    d->magic = M55_RESULT_MAGIC;
    __DMB();
    d->state = M55_STATE_DONE;                   /* written last */
    SCB_CleanDCache_by_Addr((uint32_t *)(void *)d, (int32_t)sizeof *d);
    __DSB();
}

int ml_selftest(void)
{
    m55_result_t r;
    int bad = 0;

    int rc = ml_infer_run_tensor(g_test_image, &r);
    r.seq = 1;
    r.status = rc ? rc : ((r.out_hash == TEST_IMAGE_HASH) ? M55_STATUS_OK : M55_STATUS_SELFTEST_HASH_MISMATCH);   /* 1 = hash mismatch */
    bad |= (r.status != 0);
    ml_result_publish(M55_SLOT_TENSOR, &r);

    rc = ml_infer_run_jpeg(frame_jpg, frame_jpg_len, &r);
    r.seq = 1;
    r.status = rc;
    bad |= (r.status != 0);
    ml_result_publish(M55_SLOT_JPEG, &r);
    return bad;
}
