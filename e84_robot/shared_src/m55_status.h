#pragma once
/*
 * m55_status.h
 *
 * Result and error codes shared by the CM33 and the CM55. The CM55 reports one of these in the
 * result block for every request; the CM33 only sees the number, so both cores must read the
 * same table. Plain #defines, so C and C++ can both include it.
 * The numbers are part of the shared-memory protocol: change a name freely, never a value.
 */
#include <stdint.h>

#define M55_STATUS_OK                           0

/* Set only by the boot-time self-test on the CM55. */
#define M55_STATUS_SELFTEST_HASH_MISMATCH       1

/* Decoding the JPEG into the model input (jpeg_tensor.c). */
#define M55_STATUS_JPEG_LIBJPEG_ERROR           (-1)
#define M55_STATUS_JPEG_BAD_HEADER              (-2)
#define M55_STATUS_JPEG_UNEXPECTED_SIZE         (-3)

/* Running the model (ml_infer.c). */
#define M55_STATUS_INFER_INVOKE_FAILED          (-10)
#define M55_STATUS_INFER_SET_INPUT_FAILED       (-11)

/* The request itself was unusable (m55_mailbox_task.c). */
#define M55_STATUS_MAILBOX_BAD_LENGTH           (-20)
#define M55_STATUS_MAILBOX_BAD_CRC              (-21)

/* The model failed to load at CM55 startup, so no request can be answered. */
#define M55_STATUS_MODEL_NOT_LOADED             (-30)

/* Human-readable text for a status code, for log lines. */
static inline const char *m55_status_text(int32_t status)
{
    switch (status) {
    case M55_STATUS_OK:                         return "ok";
    case M55_STATUS_SELFTEST_HASH_MISMATCH:     return "self-test output hash mismatch";
    case M55_STATUS_JPEG_LIBJPEG_ERROR:         return "libjpeg error";
    case M55_STATUS_JPEG_BAD_HEADER:            return "bad JPEG header";
    case M55_STATUS_JPEG_UNEXPECTED_SIZE:       return "JPEG has unexpected size";
    case M55_STATUS_INFER_INVOKE_FAILED:        return "model invoke failed";
    case M55_STATUS_INFER_SET_INPUT_FAILED:     return "setting model input failed";
    case M55_STATUS_MAILBOX_BAD_LENGTH:         return "bad payload length";
    case M55_STATUS_MAILBOX_BAD_CRC:            return "payload CRC mismatch";
    case M55_STATUS_MODEL_NOT_LOADED:           return "model not loaded";
    default:                                    return "unknown status";
    }
}
