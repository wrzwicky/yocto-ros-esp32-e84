#pragma once
/* Largest JPEG the CM33 hands to the CM55. Plain #define so C and C++ can both include it.
 * The CM33 receive buffer (RX_DATA_CAP in microros_task.cpp) is 16 KiB, so that is the
 * most it can ever receive. FrameStore drops anything bigger than this. Keep it a multiple of 32. */
#define M55_MBX_PAYLOAD_MAX   (16u * 1024u)
