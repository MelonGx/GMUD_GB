/* fastops.c - 熱路徑的 SM83 匯編例程(行為與 C 版完全一致,純性能)
 *
 * 適用條件:目標 x 字節對齊且整塊在 scroll_buf 內(速度 8 的行走恆滿足);
 * 邊緣/位移情形仍走 blit.c 的通用路徑。
 */
#include <stdint.h>

uint8_t *fo_dst;            /* scroll_buf 內目標(塊左上角所在字節) */
const uint8_t *fo_src;      /* 圖塊資料(每行 4 字節連續) */
uint8_t fo_h;               /* 行數(32 或 48) */

/* print:整塊覆寫 */
void fo_copy(void) __naked
{
__asm
    ld  a, (#_fo_src)
    ld  l, a
    ld  a, (#_fo_src+1)
    ld  h, a
    ld  a, (#_fo_dst)
    ld  e, a
    ld  a, (#_fo_dst+1)
    ld  d, a
    ld  a, (#_fo_h)
    ld  b, a
1$:
    ld  a, (hl+)
    ld  (de), a
    inc de
    ld  a, (hl+)
    ld  (de), a
    inc de
    ld  a, (hl+)
    ld  (de), a
    inc de
    ld  a, (hl+)
    ld  (de), a
    inc de
    ld  a, e            ; de += 16(下一行)
    add a, #16
    ld  e, a
    jr  nc, 2$
    inc d
2$:
    dec b
    jr  nz, 1$
    ret
__endasm;
}

/* or:疊加 */
void fo_or(void) __naked
{
__asm
    ld  a, (#_fo_src)
    ld  l, a
    ld  a, (#_fo_src+1)
    ld  h, a
    ld  a, (#_fo_dst)
    ld  e, a
    ld  a, (#_fo_dst+1)
    ld  d, a
    ld  a, (#_fo_h)
    ld  b, a
1$:
    ld  a, (de)
    or  a, (hl)
    ld  (de), a
    inc hl
    inc de
    ld  a, (de)
    or  a, (hl)
    ld  (de), a
    inc hl
    inc de
    ld  a, (de)
    or  a, (hl)
    ld  (de), a
    inc hl
    inc de
    ld  a, (de)
    or  a, (hl)
    ld  (de), a
    inc hl
    inc de
    ld  a, e
    add a, #16
    ld  e, a
    jr  nc, 2$
    inc d
2$:
    dec b
    jr  nz, 1$
    ret
__endasm;
}

/* and:遮罩 */
void fo_and(void) __naked
{
__asm
    ld  a, (#_fo_src)
    ld  l, a
    ld  a, (#_fo_src+1)
    ld  h, a
    ld  a, (#_fo_dst)
    ld  e, a
    ld  a, (#_fo_dst+1)
    ld  d, a
    ld  a, (#_fo_h)
    ld  b, a
1$:
    ld  a, (de)
    and a, (hl)
    ld  (de), a
    inc hl
    inc de
    ld  a, (de)
    and a, (hl)
    ld  (de), a
    inc hl
    inc de
    ld  a, (de)
    and a, (hl)
    ld  (de), a
    inc hl
    inc de
    ld  a, (de)
    and a, (hl)
    ld  (de), a
    inc hl
    inc de
    ld  a, e
    add a, #16
    ld  e, a
    jr  nc, 2$
    inc d
2$:
    dec b
    jr  nz, 1$
    ret
__endasm;
}

/* 通用整塊拷貝(捲動平移用)。fo_len = 字節數(>0)。
 * fwd:fo_dst/fo_src = 起點,升序(dst<src 的重疊左移安全)
 * bwd:fo_dst/fo_src = 「最後一字節」,降序(dst>src 的重疊右移安全)
 * 32B 展開 ≈6.3 cy/B(舊逐字節版 13 cy/B,捲動子步省 ~77 線,
 * 2026-07-15 行走提速)。32B 對齊時只在塊尾處理 DE 進位,
 * 省去每字節的 16 位元 INC/DEC；中斷開放,重疊拷貝順序不變。 */
uint16_t fo_len;
uint8_t fo_i;               /* 尾巴字節數(內部) */

void fo_copy_fwd(void) __naked
{
__asm
    ld  a, (#_fo_src)
    ld  l, a
    ld  a, (#_fo_src+1)
    ld  h, a
    ld  a, (#_fo_dst)
    ld  e, a
    ld  a, (#_fo_dst+1)
    ld  d, a
    ld  a, (#_fo_len)
    ld  c, a
    ld  a, (#_fo_len+1)
    ld  b, a
    ld  a, c
    and a, #31
    ld  (#_fo_i), a         ; 尾巴 = len % 32
    .rept 5
    srl b
    rr  c
    .endm                   ; bc = len / 32
    ld  a, e
    and a, #31
    jp  z, 5$              ; Aligned 32B blocks carry DE only at block end
1$:
    ld  a, b
    or  a, c
    jp  z, 3$
    .rept 32
    ld  a, (hl+)
    ld  (de), a
    inc de
    .endm
    dec bc
    jr  1$
5$:
    ld  a, b
    or  a, c
    jr  z, 3$
    .rept 32
    ld  a, (hl+)
    ld  (de), a
    inc e
    .endm
    ld  a, e
    or  a, a
    jr  nz, 6$
    inc d
6$:
    dec bc
    jr  5$
3$:
    ld  a, (#_fo_i)
    or  a, a
    ret z
    ld  b, a
4$:
    ld  a, (hl+)
    ld  (de), a
    inc de
    dec b
    jr  nz, 4$
    ret
__endasm;
}

void fo_copy_bwd(void) __naked
{
__asm
    ld  a, (#_fo_src)
    ld  l, a
    ld  a, (#_fo_src+1)
    ld  h, a
    ld  a, (#_fo_dst)
    ld  e, a
    ld  a, (#_fo_dst+1)
    ld  d, a
    ld  a, (#_fo_len)
    ld  c, a
    ld  a, (#_fo_len+1)
    ld  b, a
    ld  a, c
    and a, #31
    ld  (#_fo_i), a
    .rept 5
    srl b
    rr  c
    .endm
    ld  a, e
    and a, #31
    cp  a, #31
    jp  z, 5$              ; Descending blocks start at the last byte
1$:
    ld  a, b
    or  a, c
    jp  z, 3$
    .rept 32
    ld  a, (hl-)
    ld  (de), a
    dec de
    .endm
    dec bc
    jr  1$
5$:
    ld  a, b
    or  a, c
    jr  z, 3$
    .rept 32
    ld  a, (hl-)
    ld  (de), a
    dec e
    .endm
    ld  a, e
    cp  a, #0xFF
    jr  nz, 6$
    dec d
6$:
    dec bc
    jr  5$
3$:
    ld  a, (#_fo_i)
    or  a, a
    ret z
    ld  b, a
4$:
    ld  a, (hl-)
    ld  (de), a
    dec de
    dec b
    jr  nz, 4$
    ret
__endasm;
}

/* DMG 的動態 STAT 分割不能被 320B 的 DI 區段延後。
 * 保留舊介面 fo_h=320B 塊數,改走可隨時插入中斷的順向拷貝。
 * 不借用 SP,所以中斷可在任何字節後安全進入。 */

void fo_copy_pop(void) __naked
{
__asm
    ld  a, (#_fo_h)
    ld  l, a
    ld  h, #0
    add hl, hl              ; 2 * fo_h
    add hl, hl              ; 4 * fo_h
    add hl, hl              ; 8 * fo_h
    add hl, hl              ; 16 * fo_h
    add hl, hl              ; 32 * fo_h
    add hl, hl              ; 64 * fo_h
    ld  d, h
    ld  e, l
    add hl, hl              ; 128 * fo_h
    add hl, hl              ; 256 * fo_h
    add hl, de              ; 320 * fo_h
    ld  a, l
    ld  (#_fo_len), a
    ld  a, h
    ld  (#_fo_len+1), a
    jp  _fo_copy_fwd
__endasm;
}

/* 主角底圖快照:scroll_buf(行距 20,每行 4 字節)→ 連續緩衝。
 * fo_src = scroll_buf 內左上角,fo_dst = 連續目標,fo_h = 行數。
 * (復原方向 = fo_copy:連續 → 行距 20) */
void fo_save(void) __naked
{
__asm
    ld  a, (#_fo_src)
    ld  l, a
    ld  a, (#_fo_src+1)
    ld  h, a
    ld  a, (#_fo_dst)
    ld  e, a
    ld  a, (#_fo_dst+1)
    ld  d, a
    ld  a, (#_fo_h)
    ld  b, a
1$:
    ld  a, (hl+)
    ld  (de), a
    inc de
    ld  a, (hl+)
    ld  (de), a
    inc de
    ld  a, (hl+)
    ld  (de), a
    inc de
    ld  a, (hl+)
    ld  (de), a
    inc de
    ld  a, l            ; hl += 16(下一行)
    add a, #16
    ld  l, a
    jr  nc, 2$
    inc h
2$:
    dec b
    jr  nz, 1$
    ret
__endasm;
}

/* 大塊直拷(16B 顆粒):fo_src→fo_dst,fo_h = 16B 單位數(≤255)。
 * 內層 16 字節展開,≈6.25 cy/B(memcpy ≈8.3);sync 2880B 省 ~26 線。 */
void fo_copy16(void) __naked
{
__asm
    ld  a, (#_fo_src)
    ld  l, a
    ld  a, (#_fo_src+1)
    ld  h, a
    ld  a, (#_fo_dst)
    ld  e, a
    ld  a, (#_fo_dst+1)
    ld  d, a
    ld  a, (#_fo_h)
    ld  b, a
1$:
    .rept 16
    ld  a, (hl+)
    ld  (de), a
    inc de
    .endm
    dec b
    jr  nz, 1$
    ret
__endasm;
}
