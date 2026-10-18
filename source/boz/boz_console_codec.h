#ifndef BOZ_CONSOLE_CODEC_H
#define BOZ_CONSOLE_CODEC_H

#include <stddef.h>
#include <stdint.h>

int boz_console_binary_to_text(const uint8_t *binary, size_t binary_size, char **text_out, size_t *text_size_out);
int boz_console_text_to_binary(const uint8_t *original, size_t original_size, const char *text, size_t text_size, uint8_t **binary_out, size_t *binary_size_out,
                               size_t *error_line_out);

#endif
