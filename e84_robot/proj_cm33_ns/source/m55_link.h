#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

void m55_link_init(void);                              /* once, from consumer task */
bool m55_link_ready(void);                             /* true when a new frame may be sent */
bool m55_link_send(const uint8_t *jpg, uint32_t len);  /* false if frame cannot be sent */
void m55_link_poll(void);                              /* collect result, watch timeouts */
void m55_link_recover(void);                           /* weak stub; override to reset chip */

/* Longest JSON text m55_link produces, including the terminating NUL. */
#define M55_LINK_JSON_CAPACITY  320u

/*
 * Copy the newest result, as JSON text, into destination if it is newer than *serial_seen.
 * Returns the text length (0 if there is nothing new) and updates *serial_seen.
 */
size_t m55_link_take_result_json(char *destination, size_t capacity, uint32_t *serial_seen);

#ifdef __cplusplus
}
#endif
