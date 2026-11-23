/* Ordinary UI entry restores the linear map image before drawing. */
#pragma bank 26
#include "blit.h"
#include "fb.h"

/* fo_src is the first physical ring byte, fo_dst the linear destination,
 * fo_h the complete row count. Copy both horizontal spans in one row pass
 * instead of configuring/calling fo_copy_clip twice per vertical span.
 * The two spans are copied in ascending byte order with IRQs enabled.
 * The absolute ring bounds are the scroll_buf ABI from blit.h. */
static void scroll_copy_ring(void) __naked
{
__asm
    .MACRO RING_BYTES ?skip16, ?skip8, ?skip4, ?skip2, ?skip1
    bit 4, b
    jr z, skip16
    .rept 16
    ld a, (hl+)
    ld (de), a
    inc de
    .endm
skip16:
    bit 3, b
    jr z, skip8
    .rept 8
    ld a, (hl+)
    ld (de), a
    inc de
    .endm
skip8:
    bit 2, b
    jr z, skip4
    .rept 4
    ld a, (hl+)
    ld (de), a
    inc de
    .endm
skip4:
    bit 1, b
    jr z, skip2
    .rept 2
    ld a, (hl+)
    ld (de), a
    inc de
    .endm
skip2:
    bit 0, b
    jr z, skip1
    ld a, (hl+)
    ld (de), a
    inc de
skip1:
    .ENDM

    ld a, (#_fo_src)
    ld l, a
    ld a, (#_fo_src+1)
    ld h, a
    ld a, (#_fo_dst)
    ld e, a
    ld a, (#_fo_dst+1)
    ld d, a
    ld a, (#_scroll_ring_x)
    ld c, a
    ld a, (#_fo_h)
    ld b, a
    or a, a
    ret z
1$:
    push bc
    ld a, #20
    sub a, c
    ld b, a
    RING_BYTES
    ld a, l
    sub a, #20
    ld l, a
    jr nc, 2$
    dec h
2$:
    ld b, c
    RING_BYTES
    ld a, l
    add a, #20
    ld l, a
    jr nc, 3$
    inc h
3$:
    ld a, h
    cp a, #0xB3
    jr nz, 4$
    ld a, l
    cp a, #0x40
    jr c, 4$
    ld bc, #0xF4C0
    add hl, bc
4$:
    pop bc
    dec b
    jp nz, 1$
    ret
__endasm;
}

/* At most two vertical and two horizontal spans convert the SRAM ring.
 * This is used for the title strip during walking and a full UI snapshot. */
void scroll_copy_to(uint8_t *dst, uint8_t rows) BANKED
{
    uint8_t py = scroll_ring_y, n;
    if (scroll_ring_x) {
        fo_src = scroll_buf + (uint16_t)py * 20 + scroll_ring_x;
        fo_dst = dst;
        fo_h = rows;
        scroll_copy_ring();
        return;
    }
    while (rows) {
        n = SCROLL_H - py;
        if (n > rows) n = rows;
        fo_src = scroll_buf + (uint16_t)py * 20;
        fo_dst = dst;
        fo_len = (uint16_t)n * 20;
        fo_copy_fwd();
        dst += (uint16_t)n * 20;
        rows -= n;
        py = 0;
    }
}

void scroll_materialize(void) BANKED
{
    if (scroll_ring_x || scroll_ring_y) {
        scroll_copy_to(fb, SCROLL_H);
        fo_src = fb;
        fo_dst = scroll_buf;
        fo_h = 9;
        fo_copy_pop();
        scroll_ring_x = scroll_ring_y = 0;
    }
}

void scroll_to_lcd(void) BANKED
{
    if (scroll_ring_x || scroll_ring_y)
        scroll_materialize();
    else {
        fo_src = scroll_buf;
        fo_dst = fb;
        fo_h = 9;
        fo_copy_pop();
    }
    fb_mark_dirty(0, SCROLL_H);
}
