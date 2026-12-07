#ifndef OPEN400I_QR_H
#define OPEN400I_QR_H

#include <stdint.h>

/* Versions 1-6: 21 to 41 modules a side, up to 134 bytes of text. */
#define QR_MAX_MODULES 41U
#define QR_MAX_BYTES 134U

/*
 * Encodes length bytes of text as a QR code (byte mode, error correction
 * level L). modules[y][x] is 1 for a dark module; *size is the number of
 * modules a side. Returns the version (1-6), or 0 when the text is longer
 * than QR_MAX_BYTES.
 */
int qr_encode(const char *text, uint32_t length, uint8_t modules[QR_MAX_MODULES][QR_MAX_MODULES],
              uint32_t *size);

#endif
