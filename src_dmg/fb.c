#pragma bank 10
/* DMG 160x144 1bpp framebuffer.
 *
 * All 360 screen tiles occupy $8000-$967f. A raw STAT ISR switches
 * LCDC.4 at the rotated physical row-9 and row-0 boundaries, exposing
 * the full 384-pattern DMG tile RAM.
 * Each tile's two bitplanes hold separate monochrome frames. CPU copies
 * update only the hidden plane; a VBlank BGP change presents it atomically.
 * No CGB registers, VRAM DMA, or extra WRAM banks are used.
 */
#include <gb/gb.h>
#include <string.h>
#include "fb.h"
#include "blit.h"

uint8_t fb[FB_ROWS * FB_STRIDE];

/* A dirty bit for each plane: the hidden plane may be two frames old.
 * Updating only the current edit without remembering the other plane would
 * resurrect stale rows on the next palette flip. */
static uint8_t row_dirty[18];
static uint8_t ui_dirty_first[2][18];
static uint8_t ui_dirty_last[2][18];
static uint8_t frame_dirty;
static const uint8_t *frame_src;
static const uint8_t *frame_overlay;
static uint8_t frame_overlay_w;

/* Walking keeps one 18-row tile ring for each plane. LCDC.4 follows the
 * selected physical half at two dynamic raster boundaries per frame. */
typedef struct map_plane_t {
    uint16_t vx, vy;
    uint8_t px, py, name_w;
    uint8_t rot_x, rot_y, valid;
} map_plane_t;

static map_plane_t map_plane[2];
static uint16_t map_vx, map_vy;
static uint8_t map_px, map_py;
static uint8_t map_name_w;
static uint8_t frame_map;
static uint8_t map_cache_live;
static uint8_t tile_dirty[18][3];
static uint8_t tile_map_ids[32];
static uint8_t map_edge_x[2], map_edge_y[2];

extern volatile uint8_t fb_active_plane;
extern volatile uint8_t fb_present_plane;
extern volatile uint8_t fb_present_pending;
extern volatile uint8_t fb_active_rot_x, fb_present_rot_x;
extern volatile uint8_t fb_active_rot_y, fb_present_rot_y;
extern volatile uint8_t fb_active_top_lcdc, fb_present_top_lcdc;
extern volatile uint8_t fb_active_lyc_first, fb_present_lyc_first;
void fb_dmg_irq_init(void) NONBANKED;

static const uint8_t *dmg_copy_src;
static uint8_t *dmg_copy_dst;
static uint8_t dmg_copy_tiles;
static const uint8_t *dmg_map_src;
static uint8_t *dmg_map_dst;
static const uint8_t *dmg_cache_bits;
static uint8_t dmg_cache_plane, dmg_cache_rx, dmg_cache_ry;
static uint8_t dmg_cache_rows, dmg_cache_pr;
static const uint8_t *dmg_source_start, *dmg_source_resume;
static uint8_t dmg_source_ring_x, dmg_source_ring_y;
static uint8_t dmg_source_rx, dmg_source_pr, dmg_source_resume_row;

/* Hidden patterns use eight-byte fresh-edge bursts. With SCX%8=0 and
 * sprites/window off, the last store is at most 252+24=276 dots after
 * HBlank starts, eight dots before the next mode3. Acquisition enables
 * IRQs while waiting, rejects active LYC before disabling them for a burst,
 * and rechecks the busy mode immediately before the tight edge poll.
 * VBlank admission is restricted to LY144..151. */
static void copy_plane_row(void) __naked
{
__asm
    ; Shared guard preserves BC/DE and returns HL plus a preloaded data byte.
    ; BIT on borrowed HL samples the fresh blank edge every 24 dots.
    ; readsrc=(hl) for vertical patterns; (hl+) for contiguous tile-map IDs.
    .MACRO DMG_WAIT_BURST readsrc, ?phase, ?mode0, ?busy, ?open, ?enable, ?restart, ?off, ?ready
    ld a, readsrc
    push hl
    ld hl, #0xFF41
enable:
    ei
    nop
phase:
    bit 1, (hl)
    jr nz, busy
    bit 0, (hl)
    jr z, mode0
    di
    ld l, #0x44
    bit 7, (hl)
    jr z, restart
    bit 3, (hl)
    jr nz, restart
    jr ready
restart:
    ld l, #0x41
    jr enable
mode0:
    dec l
    bit 7, (hl)
    jr z, off
    inc l
    jr phase
off:
    di
    jr ready
busy:
    di
    bit 2, (hl)
    jr nz, enable
    bit 1, (hl)
    jr z, enable
open:
    bit 1, (hl)
    jr nz, open
ready:
    pop hl
    .ENDM

    ; Last pattern store: 252 dots after STAT observation +24 edge lateness.
    ; This leaves 8 dots before the next Mode3 with SCX%8=0, no sprites/window.
    .MACRO DMG_PATTERN_BURST
    DMG_WAIT_BURST (hl)
    ld (de), a
    add hl, bc
    inc e
    inc e
    .rept 6
    ld a, (hl)
    ld (de), a
    add hl, bc
    inc e
    inc e
    .endm
    ld a, (hl)
    ld (de), a
    ei
    inc e
    inc e
    .ENDM

    ; Pattern burst leaves source+140 and destination E+16. Complete the
    ; cursor advance in 56 dots, before the next fresh-edge acquisition.
    .MACRO DMG_ADVANCE_TILE ?nocarry
    ld a, e
    cp a, #2
    jr nc, nocarry
    inc d
nocarry:
    ld a, l
    add a, #0x75
    ld l, a
    ld a, h
    adc a, #0xFF
    ld h, a
    .ENDM

    ; Last map store: 208 dots after STAT observation +24 edge lateness.
    ; 52 dots remain; two ten-ID bursts cover one visible 20-ID map row.
    .MACRO DMG_MAP_BURST
    DMG_WAIT_BURST (hl+)
    ld (de), a
    inc e
    .rept 8
    ld a, (hl+)
    ld (de), a
    inc e
    .endm
    ld a, (hl+)
    ld (de), a
    ei
    inc e
    .ENDM

    ld a, (#_dmg_copy_src)
    ld l, a
    ld a, (#_dmg_copy_src+1)
    ld h, a
    ld a, (#_dmg_copy_dst)
    ld e, a
    ld a, (#_dmg_copy_dst+1)
    ld d, a
    ld bc, #20
1$:
    .rept 4
    DMG_PATTERN_BURST
    DMG_ADVANCE_TILE
    .endm
    ld a, (#_dmg_copy_tiles)
    sub a, #4
    ld (#_dmg_copy_tiles), a
    jp nz, 1$
    ret
__endasm;
}

/* Eight stride-32 stores fit within 252+24=276 dots of the fresh HBlank
 * observation. ADD HL,BC carries between map rows; no low-byte-only wrap.
 * The guard leaves BC/DE intact and preloads the first source byte. */
static void copy_tile_map_column(void) __naked
{
__asm
    .MACRO DMG_MAP_COLUMN_BURST
    DMG_WAIT_BURST (de)
    ld (hl), a
    add hl, bc
    inc de
    .rept 6
    ld a, (de)
    ld (hl), a
    add hl, bc
    inc de
    .endm
    ld a, (de)
    ld (hl), a
    ei
    add hl, bc
    inc de
    .ENDM

    ld a, (#_dmg_map_src)
    ld e, a
    ld a, (#_dmg_map_src+1)
    ld d, a
    ld a, (#_dmg_map_dst)
    ld l, a
    ld a, (#_dmg_map_dst+1)
    ld h, a
    ld bc, #32
    .rept 4
    DMG_MAP_COLUMN_BURST
    .endm
    ret
__endasm;
}

/* Every row contains32 IDs: three ten-byte bursts followed by two bytes.
 * Row starts are32-byte aligned, so INC E cannot wrap before the last ID.
 * The final low-byte wrap is unused: each invocation receives a new row. */
static void copy_tile_map_row(void) __naked
{
__asm
    ld a, (#_dmg_map_src)
    ld l, a
    ld a, (#_dmg_map_src+1)
    ld h, a
    ld a, (#_dmg_map_dst)
    ld e, a
    ld a, (#_dmg_map_dst+1)
    ld d, a
    .rept 3
    DMG_MAP_BURST
    .endm
    DMG_WAIT_BURST (hl+)
    ld (de), a
    inc e
    ld a, (hl+)
    ld (de), a
    ei
    ret
__endasm;
}

/* A short ordinary UI span uses the same fresh-edge pattern burst as
 * complete rows. Each span is inside one 20-tile row; full carry after
 * destination +16 is necessary at tile15/16. IRQs remain enabled outside
 * the existing eight-byte transfer and VBlank commits stay unchanged. */
static void copy_plane_span(void) __naked
{
__asm
    ld a, (#_dmg_copy_src)
    ld l, a
    ld a, (#_dmg_copy_src+1)
    ld h, a
    ld a, (#_dmg_copy_dst)
    ld e, a
    ld a, (#_dmg_copy_dst+1)
    ld d, a
    ld bc, #20
1$:
    DMG_PATTERN_BURST
    DMG_ADVANCE_TILE
    ld a, (#_dmg_copy_tiles)
    dec a
    ld (#_dmg_copy_tiles), a
    jp nz, 1$
    ret
__endasm;
}

static void invalidate_map_cache(void) NONBANKED
{
    map_plane[0].valid = 0;
    map_plane[1].valid = 0;
    frame_map = 0;
    if (map_cache_live) {
        /* A UI edit must materialize both complete ordinary frames before
         * sparse row updates can safely resume with identity tile maps. */
        memset(row_dirty, 3, sizeof(row_dirty));
        map_cache_live = 0;
    }
}

/* Preserve the public HOME ABI while moving clipping and row bookkeeping
 * to bank10. This frees HOME space for rectangle marks at existing callers. */
void fb_mark_dirty(uint8_t y, uint8_t h) NONBANKED
{
    fb_mark_dirty_rect(0, y, 160, h);
}

/* Each hidden plane has its own pending span. A shared span could grow
 * indefinitely when successive cursor edits alternate the two planes.
 * A coarse row mark supersedes a span until that plane is uploaded. */
void fb_mark_dirty_rect(uint8_t x, uint8_t y, uint8_t w, uint8_t h) BANKED
{
    uint8_t first, last, left, right, r, plane;
    uint16_t end;

    if (!w || !h || x >= 160 || y >= FB_ROWS)
        return;
    invalidate_map_cache();
    frame_src = fb;
    frame_overlay = 0;
    frame_dirty = 1;
    first = y >> 3;
    end = (uint16_t)y + h - 1;
    last = end >= FB_ROWS ? 17 : (uint8_t)(end >> 3);
    left = x >> 3;
    end = (uint16_t)x + w - 1;
    right = end >= 160 ? 19 : (uint8_t)(end >> 3);
    if (!left && right == 19) {
        for (r = first; r <= last; r++)
            row_dirty[r] = 3;
    } else {
        for (plane = 0; plane < 2; plane++) {
            for (r = first; r <= last; r++) {
                if (ui_dirty_first[plane][r] > left)
                    ui_dirty_first[plane][r] = left;
                if (ui_dirty_last[plane][r] < right)
                    ui_dirty_last[plane][r] = right;
            }
        }
    }
}

void fb_clear(void) NONBANKED
{
    invalidate_map_cache();
    frame_src = fb;
    frame_overlay = 0;
    memset(fb, 0, sizeof(fb));
    memset(row_dirty, 3, sizeof(row_dirty));
    frame_dirty = 1;
}

static const uint8_t overlay_mask[8] =
    { 0, 0x80, 0xC0, 0xE0, 0xF0, 0xF8, 0xFC, 0xFE };

/* Copy the same twelve 12-byte overlay rows without C stack temporaries
 * or twelve memcpy calls. HL/DE retain their source/destination pointers.
 * BC holds the partial-byte mask and whole-byte width; only ordinary stack
 * pushes are used, so the DMG raster and VBlank IRQs remain enabled.
 * Keeping the original row pointers also preserves the old width arithmetic
 * for every uint8_t width, including widths above the usual 96-pixel title. */
static void apply_frame_overlay(void) __naked
{
__asm
    .MACRO OVERLAY_BYTES ?skip16, ?skip8, ?skip4, ?skip2, ?skip1
    bit 4, c
    jr z, skip16
    .rept 16
    ld a, (hl+)
    ld (de), a
    inc de
    .endm
skip16:
    bit 3, c
    jr z, skip8
    .rept 8
    ld a, (hl+)
    ld (de), a
    inc de
    .endm
skip8:
    bit 2, c
    jr z, skip4
    .rept 4
    ld a, (hl+)
    ld (de), a
    inc de
    .endm
skip4:
    bit 1, c
    jr z, skip2
    .rept 2
    ld a, (hl+)
    ld (de), a
    inc de
    .endm
skip2:
    bit 0, c
    jr z, skip1
    ld a, (hl+)
    ld (de), a
    inc de
skip1:
    .ENDM

    ld a, (#_frame_overlay)
    ld l, a
    ld a, (#_frame_overlay+1)
    ld h, a
    or a, l
    ret z
    ld a, (#_frame_overlay_w)
    or a, a
    ret z
    push hl
    and a, #7
    ld c, a
    ld b, #0
    ld hl, #_overlay_mask
    add hl, bc
    ld b, (hl)
    ld a, (#_frame_overlay_w)
    .rept 3
    rrca
    .endm
    and a, #31
    ld c, a
    pop hl
    ld de, #_fb
    ld a, #12
    push af
1$:
    push bc
    push de
    push hl
    OVERLAY_BYTES
    ld a, b
    or a, a
    jr z, 2$
    ld a, (de)
    ld c, a
    xor a, (hl)
    and a, b
    xor a, c
    ld (de), a
2$:
    pop hl
    pop de
    pop bc
    ld a, l
    add a, #12
    ld l, a
    jr nc, 3$
    inc h
3$:
    ld a, e
    add a, #20
    ld e, a
    jr nc, 4$
    inc d
4$:
    pop af
    dec a
    ret z
    push af
    jp 1$
__endasm;
}

static void sync_frame_source(void)
{
    if (frame_src != fb) {
        if (frame_src == scroll_buf && (scroll_ring_x || scroll_ring_y)) {
            /* Materialize the world before applying the title: the SRAM
             * background must remain free of the fixed screen overlay. */
            scroll_materialize();
        } else {
            fo_src = frame_src;
            fo_dst = fb;
            fo_h = sizeof(fb) / 320;
            fo_copy_pop(); /* DMG implementation keeps IRQs enabled. */
        }
        apply_frame_overlay();
        frame_src = fb;
        frame_overlay = 0;
    }
}

void fb_present(const uint8_t *src) NONBANKED
{
    invalidate_map_cache();
    frame_src = src;
    frame_overlay = 0;
    memset(row_dirty, 3, sizeof(row_dirty));
    frame_dirty = 1;
}

void fb_present_overlay(const uint8_t *src, const uint8_t *overlay,
                        uint8_t width_px) NONBANKED
{
    invalidate_map_cache();
    frame_src = src;
    frame_overlay = overlay;
    frame_overlay_w = width_px;
    memset(row_dirty, 3, sizeof(row_dirty));
    frame_dirty = 1;
}

void fb_present_map(const uint8_t *src, const uint8_t *overlay,
                    uint8_t width_px, uint16_t vx, uint16_t vy,
                    uint8_t px, uint8_t py, uint8_t force_full) BANKED
{
    frame_src = src;
    frame_overlay = overlay;
    frame_overlay_w = width_px;
    map_vx = vx;
    map_vy = vy;
    map_px = px;
    map_py = py;
    map_name_w = overlay ? width_px : 0;
    frame_map = 1;
    frame_dirty = 1;
    if (force_full) {
        map_plane[0].valid = 0;
        map_plane[1].valid = 0;
    }
}

static void wait_present(void)
{
    while (fb_present_pending)
        vsync();
}

/* Mark logical screen tiles, clipping translated old actor/name rectangles
 * before converting coordinates. All camera movement remains tile-aligned. */
static const uint8_t rect_left[60] = {
    0xFF, 0xFF, 0x0F, 0xFE, 0xFF, 0x0F, 0xFC, 0xFF, 0x0F, 0xF8, 0xFF, 0x0F, 0xF0, 0xFF, 0x0F, 0xE0, 0xFF, 0x0F, 0xC0, 0xFF, 0x0F, 0x80, 0xFF, 0x0F, 0x00, 0xFF, 0x0F, 0x00, 0xFE, 0x0F, 0x00, 0xFC, 0x0F, 0x00, 0xF8, 0x0F, 0x00, 0xF0, 0x0F, 0x00, 0xE0, 0x0F, 0x00, 0xC0, 0x0F, 0x00, 0x80, 0x0F, 0x00, 0x00, 0x0F, 0x00, 0x00, 0x0E, 0x00, 0x00, 0x0C, 0x00, 0x00, 0x08
};
static const uint8_t rect_right[60] = {
    0x01, 0x00, 0x00, 0x03, 0x00, 0x00, 0x07, 0x00, 0x00, 0x0F, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x3F, 0x00, 0x00, 0x7F, 0x00, 0x00, 0xFF, 0x00, 0x00, 0xFF, 0x01, 0x00, 0xFF, 0x03, 0x00, 0xFF, 0x07, 0x00, 0xFF, 0x0F, 0x00, 0xFF, 0x1F, 0x00, 0xFF, 0x3F, 0x00, 0xFF, 0x7F, 0x00, 0xFF, 0xFF, 0x00, 0xFF, 0xFF, 0x01, 0xFF, 0xFF, 0x03, 0xFF, 0xFF, 0x07, 0xFF, 0xFF, 0x0F
};
static uint8_t rect_mask[3];

/* SDCC call 1: DE=x, BC=y; width/height are two callee-cleaned stack bytes.
 * Clip signed coordinates before using compact byte indexes. Three masks
 * cover the twenty logical columns; each touched row only performs three
 * ORs. Interrupt handlers do not access this main-thread scratch storage. */
static void mark_tile_rect(int16_t x, int16_t y, uint8_t w, uint8_t h) __naked
{
    x; y; w; h;
__asm
    push bc                  ; Preserve signed Y while clipping X
    ldhl sp, #4
    ld a, (hl)
    ld l, a
    ld h, #0
    add hl, de               ; Signed right edge = x + width
    bit 7, h
    jp nz, 90$
    ld a, h
    or a, l
    jp z, 90$
    ld a, h
    or a, a
    jr nz, 1$
    ld a, l
    cp a, #160
    jr c, 2$
1$:
    ld l, #160
2$:
    bit 7, d
    jr nz, 3$
    ld a, d
    or a, a
    jp nz, 90$
    ld a, e
    cp a, l
    jp nc, 90$
    jr 4$
3$:
    ld e, #0
4$:
    ld a, l
    dec a
    srl a
    srl a
    srl a
    ld b, a                  ; Last tile column
    ld a, e
    srl a
    srl a
    srl a
    ld c, a                  ; First tile column
    ld l, c
    ld h, #0
    ld e, l
    ld d, h
    add hl, hl
    add hl, de
    ld de, #_rect_left
    add hl, de
    push hl
    ld l, b
    ld h, #0
    ld e, l
    ld d, h
    add hl, hl
    add hl, de
    ld de, #_rect_right
    add hl, de
    ld e, l
    ld d, h
    pop hl
    ld a, (de)
    and a, (hl)
    ld (#_rect_mask), a
    inc de
    inc hl
    ld a, (de)
    and a, (hl)
    ld (#_rect_mask+1), a
    inc de
    inc hl
    ld a, (de)
    and a, (hl)
    ld (#_rect_mask+2), a
    pop bc                   ; Restore signed Y; original stack layout
    ldhl sp, #3
    ld a, (hl)
    ld l, a
    ld h, #0
    add hl, bc               ; Signed bottom edge = y + height
    bit 7, h
    jp nz, 91$
    ld a, h
    or a, l
    jp z, 91$
    ld a, h
    or a, a
    jr nz, 5$
    ld a, l
    cp a, #144
    jr c, 6$
5$:
    ld l, #144
6$:
    bit 7, b
    jr nz, 7$
    ld a, b
    or a, a
    jp nz, 91$
    ld a, c
    cp a, l
    jp nc, 91$
    jr 8$
7$:
    ld c, #0
8$:
    ld a, l
    dec a
    srl a
    srl a
    srl a
    ld b, a                  ; Last tile row
    ld a, c
    srl a
    srl a
    srl a
    ld c, a                  ; First tile row
    ld a, b
    sub a, c
    inc a
    ld b, a                  ; Number of dirty rows
    ld l, c
    ld h, #0
    ld e, l
    ld d, h
    add hl, hl
    add hl, de
    ld de, #_tile_dirty
    add hl, de
9$:
    ld a, (#_rect_mask)
    or a, (hl)
    ld (hl+), a
    ld a, (#_rect_mask+1)
    or a, (hl)
    ld (hl+), a
    ld a, (#_rect_mask+2)
    or a, (hl)
    ld (hl+), a
    dec b
    jr nz, 9$
    jr 91$
90$:
    pop bc
91$:
    pop hl
    pop af                   ; Callee removes width and height
    jp (hl)
__endasm;
}

static uint8_t rotate_ring(uint8_t old, int16_t delta, uint8_t size)
{
    int16_t pos = old + (delta >> 3);
    while (pos < 0) pos += size;
    while (pos >= size) pos -= size;
    return (uint8_t)pos;
}

/* SCX/SCY expose a20x18 physical ring through a32x32 hardware map.
 * High map columns20..31 already duplicate physical0..11; high rows18..31
 * duplicate physical0..13. A32-map wrap only needs corrected low columns
 * [0,rot_x-12) and low rows[0,rot_y-14). Each plane remembers its actual
 * map shape independently of the invalidatable world-cache metadata. */
static void build_tile_map(uint8_t plane, uint8_t rot_x, uint8_t rot_y)
{
    uint8_t edge_x = rot_x > 12 ? rot_x - 12 : 0;
    uint8_t edge_y = rot_y > 14 ? rot_y - 14 : 0;
    uint8_t old_x = map_edge_x[plane], old_y = map_edge_y[plane];
    uint8_t first, last, c, r, px, py, row_base;
    uint8_t *map = (uint8_t *)(plane ? 0x9C00 : 0x9800);

    first = old_x < edge_x ? old_x : edge_x;
    last = old_x > edge_x ? old_x : edge_x;
    for (c = first; c < last; c++) {
        px = c < edge_x ? c + 12 : c;
        for (r = 0; r < 32; r++) {
            py = r < edge_y ? r + 14 : r;
            if (py >= 18) py -= 18;
            tile_map_ids[r] = (uint8_t)(py * 20u + px);
        }
        dmg_map_src = tile_map_ids;
        dmg_map_dst = map + c;
        copy_tile_map_column();
    }

    first = old_y < edge_y ? old_y : edge_y;
    last = old_y > edge_y ? old_y : edge_y;
    for (r = first; r < last; r++) {
        py = r < edge_y ? r + 14 : r;
        row_base = (uint8_t)(py * 20u);
        for (c = 0; c < 32; c++) {
            px = c < edge_x ? c + 12 : c;
            if (px >= 20) px -= 20;
            tile_map_ids[c] = row_base + px;
        }
        dmg_map_src = tile_map_ids;
        dmg_map_dst = map + (uint16_t)r * 32;
        copy_tile_map_row();
    }
    map_edge_x[plane] = edge_x;
    map_edge_y[plane] = edge_y;
}

static const uint16_t cache_row_address[18] = {
    0x8000, 0x8140, 0x8280, 0x83C0, 0x8500, 0x8640,
    0x8780, 0x88C0, 0x8A00, 0x8B40, 0x8C80, 0x8DC0,
    0x8F00, 0x9040, 0x9180, 0x92C0, 0x9400, 0x9540
};

/* HL advances by one logical column and DE by one physical tile. The
 * 20 dirty bits are shifted directly from three bytes, avoiding 360 C
 * array indexes, integer promotions and run-search iterations. BC is
 * saved around dirty tiles and unrolled runs of two or four tiles.
 * Run interiors contain no bitmap or ring bookkeeping, letting the
 * next fresh-edge guard acquire the next scanline's HBlank. Clean prefixes
 * and zero suffixes use the separately verified 1..8-column skip helper:
 * a source or destination ring wraps iff C <= rotation < oldC. */
static void copy_map_pixels_fast(void) __naked
{
__asm
    ld a, #<_tile_dirty
    ld (#_dmg_cache_bits), a
    ld a, #>_tile_dirty
    ld (#_dmg_cache_bits+1), a
    ld a, #18
    ld (#_dmg_cache_rows), a
    ld a, (#_dmg_cache_ry)
    ld (#_dmg_cache_pr), a
    ld a, (#_dmg_source_ring_x)
    ld (#_dmg_source_rx), a
    ld a, (#_dmg_source_ring_y)
    ld (#_dmg_source_pr), a
    ld a, (#_dmg_source_start)
    ld l, a
    ld a, (#_dmg_source_start+1)
    ld h, a
    ld a, (#_frame_overlay)
    ld b, a
    ld a, (#_frame_overlay+1)
    or a, b
    jr z, 1$
    ld hl, #_fb
    xor a, a
    ld (#_dmg_source_rx), a
    ld (#_dmg_source_pr), a
1$:
    push hl
    ld a, (#_dmg_cache_pr)
    add a, a
    ld e, a
    ld d, #0
    ld hl, #_cache_row_address
    add hl, de
    ld a, (hl+)
    ld e, a
    ld d, (hl)
    ld a, (#_dmg_cache_rx)
    ld l, a
    ld h, #0
    .rept 4
    add hl, hl
    .endm
    add hl, de
    ld a, (#_dmg_cache_plane)
    add a, l
    ld e, a
    ld d, h
    pop hl
    ld c, #20
    call 90$
2$:
    ; Logical runs align to four or two columns, so they cannot cross the
    ; dirty bitmap byte loaded at remaining columns 20, 12 or 4.
    ld a, c
    and a, #3
    jp nz, 21$
    ld a, b
    and a, #15
    cp a, #15
    jp nz, 21$
    ; A wrap after the final tile is handled below. Reject an interior
    ; source or destination wrap (rotation - remaining == -1..-3).
    ld a, (#_dmg_source_rx)
    sub a, c
    cp a, #0xFD
    jp nc, 21$
    ld a, (#_dmg_cache_rx)
    sub a, c
    cp a, #0xFD
    jp nc, 21$
    push bc
    ld bc, #20
    .rept 4
    DMG_PATTERN_BURST
    DMG_ADVANCE_TILE
    .endm
    pop bc
    .rept 4
    srl b
    dec c
    .endm
    jp 51$
21$:
    ld a, c
    and a, #1
    jp nz, 22$
    ld a, b
    and a, #3
    cp a, #3
    jp nz, 22$
    ld a, (#_dmg_source_rx)
    sub a, c
    cp a, #0xFF
    jp z, 22$
    ld a, (#_dmg_cache_rx)
    sub a, c
    cp a, #0xFF
    jp z, 22$
    push bc
    ld bc, #20
    .rept 2
    DMG_PATTERN_BURST
    DMG_ADVANCE_TILE
    .endm
    pop bc
    .rept 2
    srl b
    dec c
    .endm
    jp 51$
22$:
    srl b
    jr nc, 4$
    push bc
    ld bc, #20
    DMG_PATTERN_BURST
    ld a, e
    cp a, #2
    jr nc, 3$
    inc d
3$:
    ld a, l
    add a, #0x75             ; Source +140-139 = next logical column
    ld l, a
    ld a, h
    adc a, #0xFF
    ld h, a
    pop bc
    jr 5$
4$:
    bit 0, b                 ; An isolated clean tile keeps the short path
    jr nz, 40$
    jp 100$                  ; Consume the rest of this clean run together
40$:
    inc hl
    ld a, e
    add a, #16
    ld e, a
    jr nc, 5$
    inc d
5$:
    dec c
51$:
    ld a, (#_dmg_source_rx)
    cp a, c                  ; Source is a separate 20-column SRAM ring
    jr nz, 50$
    ld a, l
    sub a, #20
    ld l, a
    jr nc, 50$
    dec h
50$:
    ld a, c
    or a, a
    jp z, 7$
    ld a, (#_dmg_cache_rx)
    cp a, c                  ; Ring wraps when remaining columns == rot_x
    jr nz, 6$
    ld a, e
    sub a, #0x40
    ld e, a
    ld a, d
    sbc a, #1                ; Physical row width = 320 bytes
    ld d, a
6$:
    ld a, c
    and a, #7
    cp a, #4                 ; Read bytes at remaining columns 12 and 4
    call z, 90$
    jp 2$
7$:
    ld a, (#_dmg_cache_rows)
    dec a
    ld (#_dmg_cache_rows), a
    ret z
    cp a, #16
    jr nz, 70$
    ld a, (#_frame_overlay)
    ld b, a
    ld a, (#_frame_overlay+1)
    or a, b
    jr z, 70$
    ld a, (#_dmg_source_resume)
    ld l, a
    ld a, (#_dmg_source_resume+1)
    ld h, a
    ld a, (#_dmg_source_ring_x)
    ld (#_dmg_source_rx), a
    ld a, (#_dmg_source_resume_row)
    ld (#_dmg_source_pr), a
    jr 8$
70$:
    ld bc, #160              ; Source columns have wrapped back to row start
    add hl, bc
    ld a, (#_dmg_source_pr)
    inc a
    cp a, #18
    jr nz, 71$
    xor a, a
    ld bc, #0xF4C0           ; -2880: pixel row 144 wraps to row zero
    add hl, bc
71$:
    ld (#_dmg_source_pr), a
8$:
    ld a, (#_dmg_cache_pr)
    inc a
    cp a, #18
    jr nz, 9$
    xor a, a
9$:
    ld (#_dmg_cache_pr), a
    jp 1$
90$:
    push hl
    ld a, (#_dmg_cache_bits)
    ld l, a
    ld a, (#_dmg_cache_bits+1)
    ld h, a
    ld b, (hl)
    inc hl
    ld a, l
    ld (#_dmg_cache_bits), a
    ld a, h
    ld (#_dmg_cache_bits+1), a
    pop hl
    ret
100$:
    ; The first clean bit has already been removed by SRL B. If B is
    ; nonzero, stop before its first dirty bit and restore that bit to B.
    ld a, b
    or a, a
    jr z, 103$
    ld a, #1
101$:
    srl b
    jr c, 102$
    inc a
    jr 101$
102$:
    rl b
    jr 104$
103$:
    ; A zero byte/suffix ends at remaining columns 12, 4, or zero.
    ld a, c
    sub a, #4
    and a, #7
    jr nz, 104$
    ld a, #8
104$:
    cp a, c                  ; Last bitmap byte contains only four tiles
    jr c, 105$
    ld a, c
105$:
    cp a, #1
    jp z, 40$                ; Avoid run setup for a one-column zero suffix
    push bc
    ld b, a                  ; B = clean run length; C = remaining columns
    ld a, c
    sub a, b
    ld c, a
    ld a, l
    add a, b
    ld l, a
    jr nc, 106$
    inc h
106$:
    ld a, b
    swap a                   ; Run length <=8: destination advances 16*n
    add a, e
    ld e, a
    jr nc, 107$
    inc d
107$:
    ld a, (#_dmg_source_rx)
    sub a, c
    jr c, 108$
    cp a, b
    jr nc, 108$
    ld a, l
    sub a, #20
    ld l, a
    jr nc, 108$
    dec h
108$:
    ld a, c
    or a, a
    jr z, 111$
    ld a, (#_dmg_cache_rx)
    sub a, c
    jr c, 109$
    cp a, b
    jr nc, 109$
    ld a, e
    sub a, #0x40
    ld e, a
    ld a, d
    sbc a, #1
    ld d, a
109$:
    ld a, c
    pop bc                   ; Restore shifted bitmap, keep updated C
    ld c, a
    jp 6$                    ; Load a new bitmap byte only at 12/4 columns
111$:
    ld a, c
    pop bc
    ld c, a
    jp 7$
__endasm;
}

static void copy_map_pixels(const uint8_t *src, uint8_t plane,
                            uint8_t rot_x, uint8_t rot_y)
{
    dmg_cache_plane = plane;
    dmg_cache_rx = rot_x;
    dmg_cache_ry = rot_y;
    dmg_source_ring_x = src == scroll_buf ? scroll_ring_x : 0;
    dmg_source_ring_y = src == scroll_buf ? (scroll_ring_y >> 3) : 0;
    dmg_source_start = src + (uint16_t)dmg_source_ring_y * 160
                          + dmg_source_ring_x;
    dmg_source_resume_row = dmg_source_ring_y + 2;
    if (dmg_source_resume_row >= 18) dmg_source_resume_row -= 18;
    dmg_source_resume = src + (uint16_t)dmg_source_resume_row * 160
                           + dmg_source_ring_x;
    copy_map_pixels_fast();
}

static void commit_plane(uint8_t plane, uint8_t rot_x, uint8_t rot_y)
{
    uint8_t q = rot_y;
    fb_present_plane = plane;
    fb_present_rot_x = rot_x;
    fb_present_rot_y = rot_y;
    fb_present_top_lcdc = rot_y < 9 ? LCDCF_BG8000 : 0;
    if (q >= 9) q -= 9;
    fb_present_lyc_first = (uint8_t)(((9 - q) << 3) - 1);
    if (!(LCDC_REG & LCDCF_ON)) {
        fb_active_plane = plane;
        fb_active_rot_x = rot_x;
        fb_active_rot_y = rot_y;
        SCX_REG = rot_x << 3;
        SCY_REG = rot_y << 3;
        fb_active_top_lcdc = fb_present_top_lcdc;
        fb_active_lyc_first = fb_present_lyc_first;
        LCDC_REG = (LCDC_REG & (uint8_t)~(LCDCF_BG9C00 | LCDCF_BG8000))
                 | (plane ? LCDCF_BG9C00 : 0) | fb_active_top_lcdc;
        LYC_REG = fb_active_lyc_first;
        BGP_REG = plane ? 0xF0 : 0xCC;
    } else {
        fb_present_pending = 1;
        wait_present();
    }
}

static void flush_map(const uint8_t *src, uint8_t plane)
{
    map_plane_t *old = &map_plane[plane];
    int16_t dx = (int16_t)(map_vx - old->vx);
    int16_t dy = (int16_t)(map_vy - old->vy);
    uint8_t rot_x, rot_y;

    if (!old->valid || (dx & 7) || (dy & 7)
        || dx <= -160 || dx >= 160 || dy <= -144 || dy >= 144) {
        rot_x = rot_y = 0;
        memset(tile_dirty, 0xFF, sizeof(tile_dirty));
    } else {
        rot_x = rotate_ring(old->rot_x, dx, 20);
        rot_y = rotate_ring(old->rot_y, dy, 18);
        memset(tile_dirty, 0, sizeof(tile_dirty));

        if (dx > 0)
            mark_tile_rect(160 - dx, 0, (uint8_t)dx, 144);
        else if (dx < 0)
            mark_tile_rect(0, 0, (uint8_t)-dx, 144);
        /* One full-height ring needs only the incoming visible edge. */
        if (dy > 0)
            mark_tile_rect(0, 144 - dy, 160, (uint8_t)dy);
        else if (dy < 0)
            mark_tile_rect(0, 0, 160, (uint8_t)-dy);
        mark_tile_rect((int16_t)old->px - dx, (int16_t)old->py - dy,
                       32, 48);
        /* Upward camera movement can move old title pixels below row 1. */
        mark_tile_rect(-dx, -dy, old->name_w, 12);
        mark_tile_rect(map_px, map_py, 32, 48);
        mark_tile_rect(0, 0, map_name_w, 12);
    }

    copy_map_pixels(src, plane, rot_x, rot_y);
    build_tile_map(plane, rot_x, rot_y);
    old->vx = map_vx;
    old->vy = map_vy;
    old->px = map_px;
    old->py = map_py;
    old->name_w = map_name_w;
    old->rot_x = rot_x;
    old->rot_y = rot_y;
    old->valid = 1;
    map_cache_live = 1;
    memset(row_dirty, 0, sizeof(row_dirty));
    frame_dirty = 0;
    commit_plane(plane, rot_x, rot_y);
}

static void flush_dirty(uint8_t direct)
{
    uint8_t r, plane, bit, first, last;
    const uint8_t *src = direct ? frame_src : fb;

    wait_present();
    if (!frame_dirty)
        return;

    if (direct && !frame_map && src == scroll_buf
        && (scroll_ring_x || scroll_ring_y)) {
        /* Generic UI paths use ordinary linear rows, including overlays. */
        scroll_materialize();
    }

    /* Walking reads the SRAM frame directly. Only the first two tile rows
     * need a WRAM copy for the 12-line map-name overlay. Keep frame_src so
     * the next regular flush materializes the whole frame before UI drawing. */
    if (direct && src != fb && frame_overlay) {
        if (src == scroll_buf && (scroll_ring_x || scroll_ring_y)) {
            scroll_copy_to(fb, 16);
        } else {
            fo_src = src;
            fo_dst = fb;
            fo_h = 1;
            fo_copy_pop();
        }
        apply_frame_overlay();
    }

    plane = fb_active_plane ^ 1;
    if (frame_map) {
        flush_map(src, plane);
        return;
    }
    bit = (uint8_t)(1 << plane);
    for (r = 0; r < 18; r++) {
        first = ui_dirty_first[plane][r];
        last = ui_dirty_last[plane][r];
        if (!(row_dirty[r] & bit) && first >= 20)
            continue;
        dmg_copy_src = src + (uint16_t)r * 160;
        if (direct && frame_overlay && r < 2)
            dmg_copy_src = fb + (uint16_t)r * 160;
        dmg_copy_dst = (uint8_t *)(0x8000 + (uint16_t)r * 320 + plane);
        if (row_dirty[r] & bit) {
            /* Full scene/window sync retains the original row copier. */
            dmg_copy_tiles = 20;
            copy_plane_row();
        } else {
            dmg_copy_src += first;
            dmg_copy_dst += (uint16_t)first * 16;
            dmg_copy_tiles = last - first + 1;
            copy_plane_span();
        }
        row_dirty[r] &= (uint8_t)~bit;
        ui_dirty_first[plane][r] = 20;
        ui_dirty_last[plane][r] = 0;
    }
    frame_dirty = 0;
    /* Restore this plane's hardware shape even after cache invalidation. */
    build_tile_map(plane, 0, 0);
    map_plane[plane].rot_x = 0;
    map_plane[plane].rot_y = 0;
    commit_plane(plane, 0, 0);
}

void fb_flush(void) BANKED
{
    sync_frame_source();
    flush_dirty(0);
}

/* Commit directly from the selected SRAM/WRAM frame; sync fb on UI entry. */
void fb_flush_stream(void) BANKED
{
    flush_dirty(1);
}

/* While waiting for input, finish the other plane using the displayed
 * pixels. A cold map needs its second plane before the first movement;
 * warm map planes retain their ordinary incremental update path. */
uint8_t fb_ui_idle_sync(void) BANKED
{
    uint8_t r, plane, bit;

    if (frame_dirty || fb_present_pending)
        return 0;
    plane = fb_active_plane ^ 1;
    if (frame_map) {
        if (frame_src == scroll_buf && map_cache_live && !map_plane[plane].valid) {
            frame_dirty = 1;
            flush_dirty(1);
            return 1;
        }
        return 0;
    }
    if (frame_src != fb)
        return 0;
    bit = (uint8_t)(1 << plane);
    for (r = 0; r < 18; ++r) {
        if ((row_dirty[r] & bit) || ui_dirty_first[plane][r] < 20) {
            frame_dirty = 1;
            flush_dirty(0);
            return 1;
        }
    }
    return 0;
}

void fb_stream_drain(void) BANKED
{
    wait_present();
}

void fb_init(void) BANKED
{
    uint8_t x, y, px, py;
    uint8_t *map = (uint8_t *)0x9800;

    DISPLAY_OFF;
    HIDE_SPRITES;
    HIDE_WIN;
    DISABLE_OAM_DMA;
    SCX_REG = 0;
    SCY_REG = 0;
    LCDC_REG = LCDCF_BG8000 | LCDCF_BGON;
    memset((void *)0x8000, 0, 0x1800);
    /* Both complete32x32 maps start with the canonical20x18 ring. */
    for (y = 0; y < 32; y++) {
        py = y >= 18 ? y - 18 : y;
        for (x = 0; x < 32; x++) {
            px = x >= 20 ? x - 20 : x;
            map[(uint16_t)y * 32 + x] =
            map[0x400 + (uint16_t)y * 32 + x] =
                (uint8_t)((uint16_t)py * 20 + px);
        }
    }
    map_edge_x[0] = map_edge_x[1] = 0;
    map_edge_y[0] = map_edge_y[1] = 0;

    memset(ui_dirty_first, 20, sizeof(ui_dirty_first));
    memset(ui_dirty_last, 0, sizeof(ui_dirty_last));
    fb_clear();
    fb_dmg_irq_init();
}
