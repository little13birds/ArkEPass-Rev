#ifndef SONIX_TEXT_CONV_H
#define SONIX_TEXT_CONV_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Convert raw text bytes (UTF-8/16 BOM, UTF-8, GBK/CP936, Shift-JIS/CP932, or Latin-1)
 * to a newly allocated NUL-terminated UTF-8 string. Caller must free(). */
char *sonix_text_to_utf8(const uint8_t *data, size_t len, bool allow_utf16_no_bom);

#endif
