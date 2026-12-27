#pragma once
#include <stdbool.h>

/* Poll the CM33 request mailbox forever (10 ms when idle). ml_ready=false answers every
 * request with an error status instead of running the model. Never returns. */
void m55_mailbox_run(bool ml_ready);
