#ifndef DMG_FONT_BLIT_H
#define DMG_FONT_BLIT_H
#include <gb/gb.h>

/* Glyph sources must remain readable while ROM bank 10 is selected. */
void font_blit_rows(uint8_t x, uint8_t y, const uint8_t *g,
                    uint8_t n, uint8_t w, uint8_t two_bytes,
                    uint8_t replace) BANKED;
#endif
