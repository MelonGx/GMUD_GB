/* Byte-aligned clipped blits with independent row strides.
 * Interrupts stay enabled for the DMG raster splits. */
#include "blit.h"

uint8_t fo_w, fo_src_skip, fo_dst_skip;

void fo_copy_clip(void) __naked
{
__asm
    ld a, (#_fo_src)
    ld l, a
    ld a, (#_fo_src+1)
    ld h, a
    ld a, (#_fo_dst)
    ld e, a
    ld a, (#_fo_dst+1)
    ld d, a
    ld a, (#_fo_h)
    ld b, a
1$:
    ld a, (#_fo_w)
    ld c, a
2$:
    ld a, (hl)
    ld (de), a
    inc hl
    inc de
    dec c
    jr nz, 2$
    ld a, (#_fo_dst_skip)
    add a, e
    ld e, a
    jr nc, 3$
    inc d
3$:
    ld a, (#_fo_src_skip)
    add a, l
    ld l, a
    jr nc, 4$
    inc h
4$:
    dec b
    jr nz, 1$
    ret
__endasm;
}

void fo_or_clip(void) __naked
{
__asm
    ld a, (#_fo_src)
    ld l, a
    ld a, (#_fo_src+1)
    ld h, a
    ld a, (#_fo_dst)
    ld e, a
    ld a, (#_fo_dst+1)
    ld d, a
    ld a, (#_fo_h)
    ld b, a
1$:
    ld a, (#_fo_w)
    ld c, a
2$:
    ld a, (de)
    or a, (hl)
    ld (de), a
    inc hl
    inc de
    dec c
    jr nz, 2$
    ld a, (#_fo_dst_skip)
    add a, e
    ld e, a
    jr nc, 3$
    inc d
3$:
    ld a, (#_fo_src_skip)
    add a, l
    ld l, a
    jr nc, 4$
    inc h
4$:
    dec b
    jr nz, 1$
    ret
__endasm;
}

void fo_and_clip(void) __naked
{
__asm
    ld a, (#_fo_src)
    ld l, a
    ld a, (#_fo_src+1)
    ld h, a
    ld a, (#_fo_dst)
    ld e, a
    ld a, (#_fo_dst+1)
    ld d, a
    ld a, (#_fo_h)
    ld b, a
1$:
    ld a, (#_fo_w)
    ld c, a
2$:
    ld a, (de)
    and a, (hl)
    ld (de), a
    inc hl
    inc de
    dec c
    jr nz, 2$
    ld a, (#_fo_dst_skip)
    add a, e
    ld e, a
    jr nc, 3$
    inc d
3$:
    ld a, (#_fo_src_skip)
    add a, l
    ld l, a
    jr nc, 4$
    inc h
4$:
    dec b
    jr nz, 1$
    ret
__endasm;
}


