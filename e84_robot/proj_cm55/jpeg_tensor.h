#pragma once
#include <stdint.h>

/* Decoder quality. Defaults are the accurate path; override with DEFINES+= in the Makefile.
 * ML_JPEG_DCT=JDCT_ISLOW (accurate, default) or ML_JPEG_DCT=JDCT_IFAST (fast).
 * ML_JPEG_FANCY=1 (fancy chroma upsampling, default) or ML_JPEG_FANCY=0 (fast upsampling) */
#ifndef ML_JPEG_DCT
#define ML_JPEG_DCT   JDCT_ISLOW
#endif
#ifndef ML_JPEG_FANCY
#define ML_JPEG_FANCY 1
#endif

/* Decode a 320x240 baseline JPEG at 6/8 scale (240x180) into the centre of a
 * 256x256x3 int8 tensor; padding is gray 114 (-14 as int8). dst must be
 * word-aligned and IN_BYTES (196608) long. Returns 0 on success, <0 on error:
 * an M55_STATUS_JPEG_* code (see m55_status.h). */
int jpeg_to_tensor(const unsigned char *jpg, unsigned long len, int8_t *dst, int dct);
