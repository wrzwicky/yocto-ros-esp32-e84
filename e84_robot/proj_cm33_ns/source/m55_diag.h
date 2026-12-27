#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/* Zero the CM55 result slots. Call BEFORE Cy_SysEnableCM55(). */
void m55_diag_init_shared(void);

/* Create the task that prints the CM55 result slots. */
void m55_diag_start(void);

#ifdef __cplusplus
}
#endif
