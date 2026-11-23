#ifndef DMG_PLAYER_FUSED_H
#define DMG_PLAYER_FUSED_H
#include <gb/gb.h>

/* Return 1 when the sprite was composed directly, or 0 for the existing
 * res_read + lee_block fallback. Frame is 0..11; female selects girl data. */
uint8_t player_blit_aligned(uint8_t x, uint8_t y, uint8_t frame,
                            uint8_t female) BANKED;
#endif
