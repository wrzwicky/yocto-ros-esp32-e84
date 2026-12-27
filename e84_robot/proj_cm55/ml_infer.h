#pragma once
#include <stdint.h>
#include "cy_result.h"
#include "m55_result.h"

cy_rslt_t ml_infer_init(void);

/* Both return 0 on success; fill *r (not the shared copy). */
int ml_infer_run_tensor(const int8_t *input, m55_result_t *r);
int ml_infer_run_jpeg(const unsigned char *jpg, unsigned long len, m55_result_t *r);

/* Copy a result into shared slot i and make it visible to the CM33. */
void ml_result_publish(int slot, const m55_result_t *r);

/* Fixed-input proof: runs both paths and publishes slots 0 and 1. */
int ml_selftest(void);
