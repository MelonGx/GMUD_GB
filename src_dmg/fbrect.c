/* fbrect.c - fb_fill_rect(bank 26;HOME 溢出遷出,呼叫者全為 banked 代碼)
 *
 * 像素精確:首尾字節只動 [x,x+w) 覆蓋的位。字節粒度會把同字節內的
 * 鄰接像素一併抹掉(建角姓名清單游標擦除啃掉名字左緣,2026-07-10)。 */
#pragma bank 10
#include <gb/gb.h>
#include <stdint.h>
#include "fb.h"


/* Ordinary stack arguments, no shared scratch, interrupts remain enabled.
 * width is 1..20, rows is 1..144. The caller combines endpoint masks when
 * width is one; all other bytes are entirely covered by the rectangle. */
static void rect_fill_rows(uint8_t *p, uint8_t width, uint8_t rows,
                           uint8_t first, uint8_t last, uint8_t on)
                           __sdcccall(0) __naked
{
    p; width; rows; first; last; on;
__asm
    .MACRO RECT_FILL_BYTES value, ?skip16, ?skip8, ?skip4, ?skip2, ?skip1
    .if value
    ld a, #0xff
    .else
    xor a, a
    .endif
    bit 4, b
    jr z, skip16
    .rept 16
    ld (hl+), a
    .endm
skip16:
    bit 3, b
    jr z, skip8
    .rept 8
    ld (hl+), a
    .endm
skip8:
    bit 2, b
    jr z, skip4
    .rept 4
    ld (hl+), a
    .endm
skip4:
    bit 1, b
    jr z, skip2
    .rept 2
    ld (hl+), a
    .endm
skip2:
    bit 0, b
    jr z, skip1
    ld (hl+), a
skip1:
    .ENDM

    ldhl sp, #8
    ld a, (hl)
    or a, a
    jr nz, 4$

    ldhl sp, #6
    ld a, (hl+)
    cpl
    ld d, a
    ld a, (hl)
    cpl
    ld e, a
    ldhl sp, #4
    ld b, (hl)
    inc hl
    ld c, (hl)
    ldhl sp, #2
    ld a, (hl+)
    ld h, (hl)
    ld l, a
1$:
    push hl
    push bc
    ld a, (hl)
    and a, d
    ld (hl+), a
    dec b
    jr z, 3$
    dec b
    jr z, 2$
    RECT_FILL_BYTES 0
2$:
    ld a, (hl)
    and a, e
    ld (hl), a
3$:
    pop bc
    pop hl
    push de
    ld de, #20
    add hl, de
    pop de
    dec c
    jr nz, 1$
    ret

4$:
    ldhl sp, #6
    ld a, (hl+)
    ld d, a
    ld a, (hl)
    ld e, a
    ldhl sp, #4
    ld b, (hl)
    inc hl
    ld c, (hl)
    ldhl sp, #2
    ld a, (hl+)
    ld h, (hl)
    ld l, a
5$:
    push hl
    push bc
    ld a, (hl)
    or a, d
    ld (hl+), a
    dec b
    jr z, 7$
    dec b
    jr z, 6$
    RECT_FILL_BYTES 1
6$:
    ld a, (hl)
    or a, e
    ld (hl), a
7$:
    pop bc
    pop hl
    push de
    ld de, #20
    add hl, de
    pop de
    dec c
    jr nz, 5$
    ret
__endasm;
}

void fb_fill_rect(uint8_t x, uint8_t y, uint8_t w, uint8_t h,
                  uint8_t on) BANKED
{
    uint8_t bx0 = x >> 3;
    uint8_t bx1 = (uint8_t)(x + w - 1) >> 3;
    uint8_t m0 = (uint8_t)(0xFF >> (x & 7));
    uint8_t m1 = (uint8_t)(0xFF << (7 - ((uint8_t)(x + w - 1) & 7)));
    uint8_t v = on ? 0xFF : 0x00;
    uint8_t *p;
    uint8_t r, c;

    if (bx0 == bx1)
        m0 &= m1;

    /* Preserve the original wrap/offscreen semantics in the fallback. */
    if (w && h && x < 160 && y < FB_ROWS &&
        w <= (uint8_t)(160 - x) && h <= (uint8_t)(FB_ROWS - y)) {
        rect_fill_rows(&fb[(uint16_t)y * FB_STRIDE + bx0],
                       bx1 - bx0 + 1, h, m0, m1, on);
        fb_mark_dirty_rect(x, y, w, h);
        return;
    }

    for (r = 0; r < h; r++) {
        p = &fb[(uint16_t)(y + r) * FB_STRIDE + bx0];
        if (on)
            *p |= m0;
        else
            *p &= (uint8_t)~m0;
        if (bx0 == bx1)
            continue;
        p++;
        for (c = (uint8_t)(bx0 + 1); c < bx1; c++)
            *p++ = v;
        if (on)
            *p |= m1;
        else
            *p &= (uint8_t)~m1;
    }
    fb_mark_dirty_rect(x, y, w, h);
}
