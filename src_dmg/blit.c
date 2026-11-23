/* Clipped map blits reside in bank 25; the UI copy stays in bank 26. */
#pragma bank 25
#include <gb/gb.h>
#include "blit.h"

__at(0xA800) uint8_t scroll_buf[20 * SCROLL_H];
uint8_t scroll_ring_x, scroll_ring_y;
uint8_t blit_clip_active;
uint8_t blit_clip_x0, blit_clip_x1, blit_clip_y0, blit_clip_y1;

/* 一行內把 src 的 w_bytes 字節按位移合成到 scroll_buf 行,含水平剪裁。
 * dst_x 可負。模式:print=範圍內覆寫,or=疊加,and=遮罩(範圍外不動)。 */
static void blit_row(int16_t dst_x, uint8_t *row, const uint8_t *src,
                     uint8_t w_bytes, uint8_t lcmd)
{
    int16_t bx = dst_x >> 3;            /* 目標起始字節(向下取整) */
    uint8_t shift = (uint8_t)(dst_x & 7);
    uint8_t i, v, out, valid;
    uint8_t carry = 0;
    int16_t o;

    for (i = 0; i <= w_bytes; i++) {
        v = (i < w_bytes) ? src[i] : 0;
        out = (uint8_t)((v >> shift) | carry);
        carry = shift ? (uint8_t)(v << (8 - shift)) : 0;

        o = bx + i;
        if (o < 0 || o >= 20)
            continue;
        o += scroll_ring_x;
        if (o >= 20) o -= 20;

        /* 此輸出字節中屬於圖形範圍的位 */
        valid = 0xFF;
        if (i == 0)
            valid = (uint8_t)(0xFF >> shift);
        if (i == w_bytes)
            valid &= shift ? (uint8_t)(0xFF << (8 - shift)) : 0x00;

        if (lcmd == LCMD_OR)
            row[o] |= out;                          /* out 範圍外必為 0 */
        else if (lcmd == LCMD_AND)
            row[o] &= (uint8_t)(out | ~valid);
        else                                        /* LCMD_PRINT */
            row[o] = (uint8_t)((row[o] & ~valid) | out);
    }
}

/* Four-byte actor rows use one ASM pass across the SRAM ring. fo_src/dst
 * select the linear and physical ring pointers; fo_w is physical X,
 * fo_h is the first vertical span, fo_len holds its remaining rows,
 * fo_dst_skip selects save, and fo_src_skip selects the
 * PRINT/OR/AND operation. No additional WRAM or interrupt masking is used.
 * Normal rows contain four unrolled bytes. Only X=17..19 needs the seam
 * loop. Vertical ring edges are handled once per span, with no Y check
 * in the ordinary row loop. */
static void actor4_ring(void) __naked
{
__asm
    .MACRO ACTOR4_BYTE cmd
    .if cmd
    ld a, (de)
    .if cmd-3
    and a, (hl)
    .else
    or a, (hl)
    .endif
    ld (de), a
    inc hl
    inc de
    .else
    ld a, (hl+)
    ld (de), a
    inc de
    .endif
    .ENDM

    .MACRO ACTOR4_ADVANCE amount, save, ?carry
    .if save
    ld a, l
    add a, #amount
    ld l, a
    jr nc, carry
    inc h
    .else
    ld a, e
    add a, #amount
    ld e, a
    jr nc, carry
    inc d
    .endif
carry:
    .ENDM

    .MACRO ACTOR4_NEXT save, row, ?short, ?wrap
    ld a, (#_fo_len)
    or a, a
    ret z
    ld b, a
    cp a, #144
    jr c, short
    sub a, #144
    ld (#_fo_len), a
    ld b, #144
    jr wrap
short:
    xor a, a
    ld (#_fo_len), a
wrap:
    .if save
    ld a, l
    sub a, #0x40
    ld l, a
    ld a, h
    sbc a, #0x0B
    ld h, a
    .else
    ld a, e
    sub a, #0x40
    ld e, a
    ld a, d
    sbc a, #0x0B
    ld d, a
    .endif
    jp row
    .ENDM

    .MACRO ACTOR4_SEAM_BYTE cmd, save, ?next
    ACTOR4_BYTE cmd
    dec c
    jr nz, next
    .if save
    ld a, l
    sub a, #20
    ld l, a
    jr nc, next
    dec h
    .else
    ld a, e
    sub a, #20
    ld e, a
    jr nc, next
    dec d
    .endif
next:
    .ENDM

    .MACRO ACTOR4_ROWS cmd, save, ?seam, ?row, ?seam_row
    ld a, (#_fo_w)
    cp a, #17
    jp nc, seam
row:
    .rept 4
    ACTOR4_BYTE cmd
    .endm
    ACTOR4_ADVANCE 16, save
    dec b
    jp nz, row
    ACTOR4_NEXT save, row
seam:
seam_row:
    ld a, (#_fo_w)
    ld c, a
    ld a, #20
    sub a, c
    ld c, a
    .rept 4
    ACTOR4_SEAM_BYTE cmd, save
    .endm
    ACTOR4_ADVANCE 36, save ; The horizontal seam already subtracted 20
    dec b
    jp nz, seam_row
    ACTOR4_NEXT save, seam_row
    .ENDM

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
    or a, a
    ret z
    ld a, (#_fo_dst_skip)
    or a, a
    jp nz, 4$
    ld a, (#_fo_src_skip)
    cp a, #3
    jp z, 2$
    cp a, #4
    jp z, 3$
1$:
    ACTOR4_ROWS 0, 0
2$:
    ACTOR4_ROWS 3, 0
3$:
    ACTOR4_ROWS 4, 0
4$:
    ACTOR4_ROWS 0, 1
__endasm;
}

/* Incoming horizontal edges contain one byte from each four-byte image
 * row. The caller keeps clipping and vertical ring spans unchanged.
 * fo_src_skip selects PRINT/OR/AND here; no extra state or DI is needed.
 * A normal row costs 88 T for PRINT or 96 T for AND/OR, including the
 * row branch. Both pointer carries take the same time as no carry. */
static void narrow1_stride4(void) __naked
{
__asm
    .MACRO NARROW1_ROWS cmd, ?row, ?src_carry, ?dst_carry
row:
    .if cmd
    ld a, (de)
    .if cmd-3
    and a, (hl)
    .else
    or a, (hl)
    .endif
    ld (de), a
    .else
    ld a, (hl)
    ld (de), a
    .endif
    ld a, l
    add a, #4
    ld l, a
    jr nc, src_carry
    inc h
src_carry:
    ld a, e
    add a, #20
    ld e, a
    jr nc, dst_carry
    inc d
dst_carry:
    dec b
    jr nz, row
    ret
    .ENDM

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
    or a, a
    ret z
    ld a, (#_fo_src_skip)
    cp a, #3
    jp z, 2$
    cp a, #4
    jp z, 3$
    NARROW1_ROWS 0
2$:
    NARROW1_ROWS 3
3$:
    NARROW1_ROWS 4
__endasm;
}

static void aligned_ring(uint8_t x, uint8_t y, const uint8_t *s,
                         uint8_t stride, uint8_t w, uint8_t h, uint8_t cmd)
{
    uint16_t row = (uint16_t)y + scroll_ring_y;
    uint8_t px = x + scroll_ring_x, py;
    uint8_t nw, nh, offset;
    if (px >= 20) px -= 20;
    if (row >= SCROLL_H) row -= SCROLL_H;
    py = (uint8_t)row;
    if (w == 4 && stride == 4) {
        fo_src = s;
        fo_dst = scroll_buf + (uint16_t)py * 20 + px;
        fo_w = px;
        nh = SCROLL_H - py;
        if (nh > h) nh = h;
        fo_h = nh;
        fo_len = h - nh;
        fo_src_skip = cmd;
        fo_dst_skip = 0;
        actor4_ring();
        return;
    }
    while (h) {
        nh = SCROLL_H - py;
        if (nh > h) nh = h;
        offset = 0;
        do {
            nw = 20 - px;
            if (nw > w - offset) nw = w - offset;
            fo_dst = scroll_buf + (uint16_t)py * 20 + px;
            fo_src = s + offset;
            fo_h = nh;
            if (nw == 4 && stride == 4) {
                if (cmd == LCMD_OR) fo_or();
                else if (cmd == LCMD_AND) fo_and();
                else fo_copy();
            } else if (nw == 1 && stride == 4) {
                fo_src_skip = cmd;
                narrow1_stride4();
            } else {
                fo_w = nw;
                fo_src_skip = stride - nw;
                fo_dst_skip = 20 - nw;
                if (cmd == LCMD_OR) fo_or_clip();
                else if (cmd == LCMD_AND) fo_and_clip();
                else fo_copy_clip();
            }
            offset += nw;
            px = 0;
        } while (offset < w);
        px = x + scroll_ring_x;
        if (px >= 20) px -= 20;
        s += (uint16_t)nh * stride;
        h -= nh;
        py = 0;
    }
}

/* Save/restore the actor's four-byte rows across either SRAM ring edge. */
void scroll_actor_copy(uint8_t *linear, uint8_t x, uint8_t y,
                       uint8_t h, uint8_t save) BANKED
{
    uint16_t row = (uint16_t)y + scroll_ring_y;
    uint8_t px = (x >> 3) + scroll_ring_x, py, nh;
    if (px >= 20) px -= 20;
    if (row >= SCROLL_H) row -= SCROLL_H;
    py = (uint8_t)row;
    if (save) {
        fo_src = scroll_buf + (uint16_t)py * 20 + px;
        fo_dst = linear;
    } else {
        fo_src = linear;
        fo_dst = scroll_buf + (uint16_t)py * 20 + px;
    }
    fo_w = px;
    nh = SCROLL_H - py;
    if (nh > h) nh = h;
    fo_h = nh;
    fo_len = h - nh;
    fo_src_skip = LCMD_PRINT;
    fo_dst_skip = save;
    actor4_ring();
}

void lee_block(int16_t x, int16_t y, const uint8_t *img,
               uint8_t w_bytes, uint8_t h, uint8_t lcmd) BANKED
{
    uint8_t r, r0 = 0, i0 = 0, i1, n;
    int16_t bx;
    uint8_t *d;
    const uint8_t *s;

    /* 垂直剪裁 */
    if (y < 0) {
        r0 = (uint8_t)-y;
        if (r0 >= h)
            return;
    }
    if (y + h > SCROLL_H) {
        if (y >= SCROLL_H)
            return;
        h = (uint8_t)(SCROLL_H - y);
    }

    if (blit_clip_active) {
        if (y + r0 < blit_clip_y0)
            r0 = (uint8_t)(blit_clip_y0 - y);
        if (y + h > (int16_t)blit_clip_y1 + 1)
            h = (uint8_t)(blit_clip_y1 + 1 - y);
        if (y + r0 > blit_clip_y1 || y + h <= blit_clip_y0 || h <= r0)
            return;
    }

    if (!blit_clip_active && (x & 7) == 0 && x >= 0 && w_bytes == 4 && x + 32 <= 160
        && y >= 0 && (uint8_t)(y + h) <= SCROLL_H
        && !scroll_ring_x && !scroll_ring_y) {
        /* 最快路徑:整塊在屏內且對齊 → 匯編例程 */
        fo_dst = &scroll_buf[(uint16_t)y * 20 + (x >> 3)];
        fo_src = img;
        fo_h = h;
        if (lcmd == LCMD_OR)
            fo_or();
        else if (lcmd == LCMD_AND)
            fo_and();
        else
            fo_copy();
        return;
    }

    if ((x & 7) == 0) {
        /* 快路徑:字節對齊(速度為 8 的倍數時恆成立),剪裁一次算好 */
        bx = x >> 3;
        i1 = w_bytes;
        if (bx < 0) {
            if (bx + w_bytes <= 0)
                return;
            i0 = (uint8_t)-bx;
        }
        if (bx + w_bytes > 20) {
            if (bx >= 20)
                return;
            i1 = (uint8_t)(20 - bx);
        }
        if (blit_clip_active) {
            if (bx + i0 < blit_clip_x0)
                i0 = (uint8_t)(blit_clip_x0 - bx);
            if (bx + i1 > (int16_t)blit_clip_x1 + 1)
                i1 = (uint8_t)(blit_clip_x1 + 1 - bx);
            if (bx + i0 > blit_clip_x1 || bx + i1 <= blit_clip_x0 || i0 >= i1)
                return;
        }
        n = i1 - i0;
        if (!n || h <= r0)
            return;
        if (scroll_ring_x || scroll_ring_y) {
            aligned_ring((uint8_t)(bx + i0), (uint8_t)(y + r0),
                         img + (uint16_t)r0 * w_bytes + i0,
                         w_bytes, n, h - r0, lcmd);
            return;
        }
        d = &scroll_buf[(uint16_t)(y + r0) * 20 + (bx + i0)];
        s = img + (uint16_t)r0 * w_bytes + i0;
        if (!n || h <= r0)
            return;
        fo_dst = d;
        fo_src = s;
        fo_h = h - r0;
        if (n == 4 && w_bytes == 4) {
            if (lcmd == LCMD_OR)
                fo_or();
            else if (lcmd == LCMD_AND)
                fo_and();
            else
                fo_copy();
        } else if (n == 1 && w_bytes == 4) {
            fo_src_skip = lcmd;
            narrow1_stride4();
        } else {
            fo_w = n;
            fo_src_skip = w_bytes - n;
            fo_dst_skip = 20 - n;
            if (lcmd == LCMD_OR)
                fo_or_clip();
            else if (lcmd == LCMD_AND)
                fo_and_clip();
            else
                fo_copy_clip();
        }
        return;
    }

    /* 一般路徑:任意位移(低速/特殊繪製用) */
    for (r = r0; r < h; r++) {
        uint16_t py = (uint16_t)(y + r) + scroll_ring_y;
        if (py >= SCROLL_H) py -= SCROLL_H;
        blit_row(x, &scroll_buf[(uint16_t)py * 20],
                 img + (uint16_t)r * w_bytes, w_bytes, lcmd);
    }
}
