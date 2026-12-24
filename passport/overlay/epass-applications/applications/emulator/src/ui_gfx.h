#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "epass_game.h"

/* App-local primitives layered on game_framebuffer_t. RGB565 is the fast path;
 * ARGB8888 remains supported for host/other callers. Coordinates are physical
 * pixels in the 360x640 logical layout. */

void ui_gfx_fill(game_framebuffer_t *fb, int x, int y, int w, int h,
                 uint32_t argb);
void ui_gfx_round_rect(game_framebuffer_t *fb, int x, int y, int w, int h,
                       int radius, uint32_t fill, uint32_t border,
                       int border_width);
void ui_gfx_circle(game_framebuffer_t *fb, int cx, int cy, int radius,
                   uint32_t fill, uint32_t border, int border_width);

int ui_text_width(const char *text, int scale);
void ui_text_center(game_framebuffer_t *fb, int cx, int y, const char *text,
                    int scale, uint32_t argb);

/* Make an ASCII-safe, ellipsized display copy. Non-printable/non-ASCII bytes
 * become '?'. max_chars counts output characters, excluding NUL. */
void ui_text_fit(char *dst, size_t dst_size, const char *src,
                 size_t max_chars);
