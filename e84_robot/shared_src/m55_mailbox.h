#pragma once
/* CM33 <-> CM55 frame mailbox in m33_m55_shared.
 * One writer per block. The request is written by the CM33 only, the result and
 * alive blocks by the CM55 only. Sequence numbers only ever increase, and either
 * core restarts from the highest sequence number already present in memory. */
#include <stdint.h>
#include <stddef.h>
#include "m55_result.h"        /* M55_SHARED_BASE, cache includes */
#include "m55_mbx_cfg.h"      /* M55_MBX_PAYLOAD_MAX */
#include "m55_status.h"       /* M55_STATUS_* result codes */

#define M55_MBX_OFFSET        0x1000u                 /* diag slots live below this */
#define M55_MBX_REQ_OFF       (M55_MBX_OFFSET)
#define M55_MBX_PAYLOAD_OFF   (M55_MBX_OFFSET + 0x40u)
#define M55_MBX_RES_OFF       (M55_MBX_PAYLOAD_OFF + M55_MBX_PAYLOAD_MAX + 0xC0u)   /* 0x3100 */
#define M55_MBX_ALIVE_OFF     (M55_MBX_RES_OFF + 0x40u)
#define M55_MBX_END_OFF       (M55_MBX_ALIVE_OFF + 0x40u)

#define M55_MBX_MAGIC_REQ     0x4D425851u             /* 'MBXQ' */
#define M55_MBX_MAGIC_RES     0x4D425852u             /* 'MBXR' */
#define M55_MBX_VERSION       1u

#define M55_MBX_STATE_IDLE    0u
#define M55_MBX_STATE_READY   1u                      /* request complete, CM55 may take it */

typedef struct {                       /* CM33 writes; CM55 only reads */
    uint32_t magic;
    uint32_t version;
    uint32_t seq;                      /* 0 = none; increases for every request */
    uint32_t seq_inv;                  /* ~seq, so random RAM is not mistaken for a sequence */
    uint32_t len;                      /* payload bytes, <= M55_MBX_PAYLOAD_MAX */
    uint32_t crc32;                    /* CRC32 of the payload */
    volatile uint32_t state;           /* written last */
    uint32_t reserved[9];
} m55_mbx_req_t;

typedef struct {                       /* CM55 writes; CM33 only reads */
    uint32_t magic;
    uint32_t version;
    volatile uint32_t taken_seq;       /* highest request already copied out; CM33 may overwrite the payload */
    volatile uint32_t begin_seq;       /* written first when publishing a result */
    int32_t  status;
    uint32_t out_hash;
    uint32_t decode_cycles;
    uint32_t invoke_cycles;
    uint8_t  top_idx[M55_TOP_N];
    int8_t   top_q[M55_TOP_N];
    uint8_t  pad[2];
    volatile uint32_t done_seq;        /* written last; result valid when begin_seq == done_seq */
    uint32_t reserved[4];
} m55_mbx_res_t;

typedef struct {                       /* CM55 writes; CM33 only reads */
    volatile uint32_t heartbeat;       /* incremented on every CM55 poll */
    uint32_t reserved[15];
} m55_mbx_alive_t;

_Static_assert(sizeof(m55_mbx_req_t)   == 64, "request header must be 64 bytes");
_Static_assert(sizeof(m55_mbx_res_t)   == 64, "result block must be 64 bytes");
_Static_assert(sizeof(m55_mbx_alive_t) == 64, "alive block must be 64 bytes");
_Static_assert(M55_MBX_OFFSET >= 2u * sizeof(m55_result_t), "diag slots overlap the mailbox");
_Static_assert(M55_MBX_END_OFF <= CYMEM_m33_m55_shared_SIZE, "mailbox does not fit in m33_m55_shared");
_Static_assert((M55_MBX_PAYLOAD_MAX % 32u) == 0u, "payload must be a whole number of cache lines");

#define M55_MBX_REQ      ((volatile m55_mbx_req_t *)(M55_SHARED_BASE + M55_MBX_REQ_OFF))
#define M55_MBX_PAYLOAD  ((volatile uint8_t *)(M55_SHARED_BASE + M55_MBX_PAYLOAD_OFF))
#define M55_MBX_RES      ((volatile m55_mbx_res_t *)(M55_SHARED_BASE + M55_MBX_RES_OFF))
#define M55_MBX_ALIVE    ((volatile m55_mbx_alive_t *)(M55_SHARED_BASE + M55_MBX_ALIVE_OFF))

/* cache maintenance: call after writing (clean) and before reading (invalidate) */
static inline void m55_mbx_clean(const volatile void *p, size_t n)
{
#if defined(__DCACHE_PRESENT) && (__DCACHE_PRESENT == 1U)
    SCB_CleanDCache_by_Addr((uint32_t *)(void *)(uintptr_t)p, (int32_t)n);
#else
    (void)p; (void)n;
#endif
    __DSB();
}
static inline void m55_mbx_inval(const volatile void *p, size_t n)
{
#if defined(__DCACHE_PRESENT) && (__DCACHE_PRESENT == 1U)
    SCB_InvalidateDCache_by_Addr((uint32_t *)(void *)(uintptr_t)p, (int32_t)n);
#else
    (void)p; (void)n;
#endif
    __DSB();
}

static inline uint32_t m55_mbx_crc32(const volatile uint8_t *p, uint32_t n)
{
    static const uint32_t t[16] = {
        0x00000000u, 0x1DB71064u, 0x3B6E20C8u, 0x26D930ACu, 0x76DC4190u, 0x6B6B51F4u, 0x4DB26158u, 0x5005713Cu,
        0xEDB88320u, 0xF00F9344u, 0xD6D6A3E8u, 0xCB61B38Cu, 0x9B64C2B0u, 0x86D3D2D4u, 0xA00AE278u, 0xBDBDF21Cu };
    uint32_t c = 0xFFFFFFFFu;
    while (n--) { c ^= *p++; c = (c >> 4) ^ t[c & 15u]; c = (c >> 4) ^ t[c & 15u]; }
    return ~c;
}

static inline int m55_mbx_req_valid(const volatile m55_mbx_req_t *q)
{
    return q->magic == M55_MBX_MAGIC_REQ && q->version == M55_MBX_VERSION &&
           (q->seq ^ q->seq_inv) == 0xFFFFFFFFu;
}

/* Highest sequence number found in memory (0 if the blocks hold nothing valid).
 * CM33 starts its next request at this +1; the CM55 starts from res.taken_seq. */
static inline uint32_t m55_mbx_max_seq(void)
{
    uint32_t m = 0;
    m55_mbx_inval(M55_MBX_REQ, sizeof(m55_mbx_req_t));
    m55_mbx_inval(M55_MBX_RES, sizeof(m55_mbx_res_t));
    if (m55_mbx_req_valid(M55_MBX_REQ) && M55_MBX_REQ->seq > m) { m = M55_MBX_REQ->seq; }
    if (M55_MBX_RES->magic == M55_MBX_MAGIC_RES && M55_MBX_RES->version == M55_MBX_VERSION) {
        if (M55_MBX_RES->taken_seq > m) { m = M55_MBX_RES->taken_seq; }
        if (M55_MBX_RES->begin_seq > m) { m = M55_MBX_RES->begin_seq; }
        if (M55_MBX_RES->done_seq  > m) { m = M55_MBX_RES->done_seq; }
    }
    return m;
}
