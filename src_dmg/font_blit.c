#pragma bank 10
#include "font_blit.h"
#include "fb.h"

/* Only the main thread draws glyphs. IRQ handlers never use this scratch. */
static const uint8_t *font_blit_src;
static uint8_t *font_blit_dst;
static uint8_t font_blit_n;
static uint8_t font_blit_shift, font_blit_two;
static uint8_t font_blit_rep, font_blit_flags;
static uint8_t font_blit_keep0, font_blit_keep1, font_blit_keep2;

/* Exact unshifted 24-bit masks for every defined width 0..24. */
static const uint8_t font_blit_masks[25][3] = {
    {0x00, 0x00, 0x00}, {0x80, 0x00, 0x00}, {0xC0, 0x00, 0x00},
    {0xE0, 0x00, 0x00}, {0xF0, 0x00, 0x00}, {0xF8, 0x00, 0x00},
    {0xFC, 0x00, 0x00}, {0xFE, 0x00, 0x00}, {0xFF, 0x00, 0x00},
    {0xFF, 0x80, 0x00}, {0xFF, 0xC0, 0x00}, {0xFF, 0xE0, 0x00},
    {0xFF, 0xF0, 0x00}, {0xFF, 0xF8, 0x00}, {0xFF, 0xFC, 0x00},
    {0xFF, 0xFE, 0x00}, {0xFF, 0xFF, 0x00}, {0xFF, 0xFF, 0x80},
    {0xFF, 0xFF, 0xC0}, {0xFF, 0xFF, 0xE0}, {0xFF, 0xFF, 0xF0},
    {0xFF, 0xFF, 0xF8}, {0xFF, 0xFF, 0xFC}, {0xFF, 0xFF, 0xFE},
    {0xFF, 0xFF, 0xFF}
};

static void font_blit_mask(void) __naked
{
__asm
    ld a, (#_font_blit_keep0)
    ld b, a
    ld a, (#_font_blit_keep1)
    ld c, a
    ld a, (#_font_blit_shift)
    ld l, a
    ld a, (#_font_blit_keep2)
    inc l
    dec l
    jr z, 2$
1$:
    srl b
    rr c
    rra
    dec l
    jr nz, 1$
2$:
    cpl
    ld (#_font_blit_keep2), a
    ld a, c
    cpl
    ld (#_font_blit_keep1), a
    ld a, b
    cpl
    ld (#_font_blit_keep0), a
    ret
__endasm;
}

/* Shift B:C:A together so each glyph row needs one variable shift loop.
 * A starts at zero; at most seven RRA operations never recycle a set low
 * bit. DE advances through the WRAM glyph, HL through framebuffer rows.
 * Every destination operation matches the old C loop, including glyph
 * bits outside the requested width in replacement mode. */
static void font_blit_run(void) __naked
{
__asm
    ld a, (#_font_blit_dst)
    ld l, a
    ld a, (#_font_blit_dst+1)
    ld h, a
    ld a, (#_font_blit_src)
    ld e, a
    ld a, (#_font_blit_src+1)
    ld d, a
1$:
    ld a, (de)
    inc de
    ld b, a
    ld c, #0
    ld a, (#_font_blit_two)
    or a, a
    jr z, 2$
    ld a, (de)
    inc de
    ld c, a
2$:
    push hl
    ld a, (#_font_blit_shift)
    or a, a
    jr z, 4$
    ld l, a
    xor a, a
3$:
    srl b
    rr c
    rra
    dec l
    jr nz, 3$
4$:
    pop hl
    push af
    ld a, (#_font_blit_rep)
    or a, a
    jr z, 8$

    ld a, (#_font_blit_keep0)
    and a, (hl)
    or a, b
    ld (hl+), a
    ld a, (#_font_blit_flags)
    bit 0, a
    jr z, 12$
    ld a, (#_font_blit_keep1)
    and a, (hl)
    or a, c
    ld (hl+), a
    ld a, (#_font_blit_flags)
    bit 1, a
    jr z, 11$
    pop af
    ld b, a
    ld a, (#_font_blit_keep2)
    and a, (hl)
    or a, b
    ld (hl), a
    push af
    jr 11$

8$:
    ld a, (hl)
    or a, b
    ld (hl+), a
    ld a, (#_font_blit_flags)
    bit 0, a
    jr z, 12$
    ld a, (hl)
    or a, c
    ld (hl+), a
    ld a, (#_font_blit_flags)
    bit 1, a
    jr z, 11$
    pop af
    or a, a
    jr z, 10$
    or a, (hl)
    ld (hl), a
10$:
    push af
11$:
    ld bc, #18
    jr 13$
12$:
    ld bc, #19
13$:
    pop af
    add hl, bc
    ld a, (#_font_blit_n)
    dec a
    ld (#_font_blit_n), a
    jp nz, 1$
    ret
__endasm;
}

/* The 13-row OR path covers the ordinary 12px font at even pixel
 * offsets. Rotate each source byte once, mask its two fragments, and
 * unroll the fixed height so mode/edge/shift/count tests leave the row.
 * All other inputs use the original general implementation above. */
static void font_blit_or13(void) __naked
{
__asm
    .MACRO OR13_ROW shift, two
    ld a, (de)
    inc de
    .rept shift
    rrca
    .endm
    .if shift
    ld b, a
    and a, #(0xFF >> shift)
    .endif
    or a, (hl)
    ld (hl+), a
    .if two
    ld a, (de)
    inc de
    .rept shift
    rrca
    .endm
    .if shift
    ld c, a
    xor a, b
    and a, #(0xFF >> shift)
    xor a, b
    .endif
    or a, (hl)
    ld (hl+), a
    .if shift
    ld a, c
    and a, #(0xFF << (8 - shift))
    or a, (hl)
    ld (hl+), a
    ld bc, #17
    .else
    ld bc, #18
    .endif
    .else
    .if shift
    ld a, b
    and a, #(0xFF << (8 - shift))
    or a, (hl)
    ld (hl+), a
    ld bc, #18
    .else
    ld bc, #19
    .endif
    .endif
    add hl, bc
    .ENDM

    ld a, (#_font_blit_dst)
    ld l, a
    ld a, (#_font_blit_dst+1)
    ld h, a
    ld a, (#_font_blit_src)
    ld e, a
    ld a, (#_font_blit_src+1)
    ld d, a
    ld a, (#_font_blit_two)
    or a, a
    jp nz, 5$
    ld a, (#_font_blit_shift)
    or a, a
    jr z, 1$
    cp a, #2
    jp z, 2$
    cp a, #4
    jp z, 3$
    jp 4$
1$:
    .rept 13
    OR13_ROW 0, 0
    .endm
    jp 9$
2$:
    .rept 13
    OR13_ROW 2, 0
    .endm
    jp 9$
3$:
    .rept 13
    OR13_ROW 4, 0
    .endm
    jp 9$
4$:
    .rept 13
    OR13_ROW 6, 0
    .endm
    jp 9$
5$:
    ld a, (#_font_blit_shift)
    or a, a
    jp z, 6$
    cp a, #2
    jp z, 7$
    cp a, #4
    jp z, 8$
    .rept 13
    OR13_ROW 6, 1
    .endm
    jp 9$
6$:
    .rept 13
    OR13_ROW 0, 1
    .endm
    jp 9$
7$:
    .rept 13
    OR13_ROW 2, 1
    .endm
    jp 9$
8$:
    .rept 13
    OR13_ROW 4, 1
    .endm
9$:
    xor a, a
    ld (#_font_blit_n), a
    ret
__endasm;
}

void font_blit_rows(uint8_t x, uint8_t y, const uint8_t *g,
                    uint8_t n, uint8_t w, uint8_t two_bytes,
                    uint8_t replace) BANKED
{
    uint8_t bx = x >> 3;
    uint8_t m2 = 0;

    font_blit_src = g;
    font_blit_dst = &fb[(uint16_t)y * FB_STRIDE + bx];
    font_blit_n = n;
    font_blit_shift = x & 7;
    font_blit_two = two_bytes;
    font_blit_rep = replace;
    font_blit_flags = (uint8_t)(bx + 1) < FB_STRIDE ? 1 : 0;
    if (replace) {
        font_blit_keep0 = font_blit_masks[w][0];
        font_blit_keep1 = font_blit_masks[w][1];
        font_blit_keep2 = font_blit_masks[w][2];
        font_blit_mask();
        m2 = (uint8_t)~font_blit_keep2;
    }
    if ((uint8_t)(bx + 2) < FB_STRIDE && (!replace || m2))
        font_blit_flags |= 2;
    if (n) {
        if (n == 13 && !replace && font_blit_flags == 3
            && !(font_blit_shift & 1))
            font_blit_or13();
        else
            font_blit_run();
    }
    if (x >= 160)
        fb_mark_dirty(y, n);
    else
        fb_mark_dirty_rect(x & 0xF8, y, 24, n);
}
