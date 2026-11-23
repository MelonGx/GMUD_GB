#pragma bank 11
#include <gb/gb.h>
#include "blit.h"
#include "player_fused.h"

extern const uint8_t player_b0[], player_girl_b0[];

/* HL=destination, DE=image, BC=mask=image+2304. C temporarily holds
 * (destination & mask); recover the mask low address from image E after
 * each byte. INC E carries both image D and mask B at the same boundary.
 * This uses no sprite staging buffer and works with arbitrary source
 * alignment. All scratch storage is shared with ordinary fastops. */
static void player_fused_span(void) __naked
{
__asm
    .MACRO PLAYER_BYTE ?no_carry
    ld a, (bc)
    and a, (hl)
    ld c, a
    ld a, (de)
    or a, c
    ld (hl+), a
    inc e
    jr nz, no_carry
    inc d
    inc b
no_carry:
    ld c, e
    .ENDM

    .MACRO PLAYER_NEXT_ROW width, loop, ?source_carry
    .ifne 4-width
    ld a, e
    add a, #(4-width)
    ld e, a
    jr nc, source_carry
    inc d
    inc b
source_carry:
    ld c, e
    .endif
    ld a, l
    add a, #(20-width)
    ld l, a
    ld a, h
    adc a, #0
    ld h, a
    ld a, (#_fo_h)
    dec a
    ld (#_fo_h), a
    jp nz, loop
    ret
    .ENDM

    ld a, (#_fo_src)
    ld e, a
    ld c, a
    ld a, (#_fo_src+1)
    ld d, a
    add a, #9
    ld b, a
    ld a, (#_fo_dst)
    ld l, a
    ld a, (#_fo_dst+1)
    ld h, a
    ld a, (#_fo_w)
    cp a, #4
    jp z, 4$
    cp a, #3
    jp z, 3$
    cp a, #2
    jp z, 2$
1$:
    PLAYER_BYTE
    PLAYER_NEXT_ROW 1, 1$
2$:
    .rept 2
    PLAYER_BYTE
    .endm
    PLAYER_NEXT_ROW 2, 2$
3$:
    .rept 3
    PLAYER_BYTE
    .endm
    PLAYER_NEXT_ROW 3, 3$
4$:
    .rept 4
    PLAYER_BYTE
    .endm
    PLAYER_NEXT_ROW 4, 4$
__endasm;
}

uint8_t player_blit_aligned(uint8_t x, uint8_t y, uint8_t frame,
                            uint8_t female) BANKED
{
    const uint8_t *image;
    uint8_t px, height, rows, left;
    uint16_t py;
    if ((x & 7) || x > 128 || y >= SCROLL_H || frame >= 12 || blit_clip_active)
        return 0;
    image = (female ? player_girl_b0 : player_b0) + (uint16_t)frame * 192;
    height = SCROLL_H - y;
    if (height > 48) height = 48;
    px = (x >> 3) + scroll_ring_x;
    if (px >= 20) px -= 20;
    py = (uint16_t)y + scroll_ring_y;
    if (py >= SCROLL_H) py -= SCROLL_H;
    left = 20 - px;
    if (left > 4) left = 4;
    while (height) {
        rows = SCROLL_H - (uint8_t)py;
        if (rows > height) rows = height;
        fo_src = image;
        fo_dst = scroll_buf + py * 20 + px;
        fo_h = rows;
        fo_w = left;
        player_fused_span();
        if (left < 4) {
            fo_src = image + left;
            fo_dst = scroll_buf + py * 20;
            fo_h = rows;
            fo_w = 4 - left;
            player_fused_span();
        }
        image += (uint16_t)rows * 4;
        height -= rows;
        py = 0;
    }
    return 1;
}
