/* fb.h - 1bpp 偽幀緩衝,對應原版 NC2000 的 LCD 顯存模型
 *
 * 全屏 160x144(20 字節 x 144 行,bit7 為最左像素)。
 */
#ifndef FB_H
#define FB_H
#include <stdint.h>
#include <gb/gb.h>      /* BANKED */

#define FB_STRIDE   20
#define FB_ROWS     144

extern uint8_t fb[FB_ROWS * FB_STRIDE];

/* DMG:360 個獨立 tile,依循環行原點切換 LCDC.4 編址,清屏 */
void fb_init(void) BANKED;

/* 全部清 0(白)並標記全屏髒 */
void fb_clear(void) NONBANKED;

/* 把 (x,y) 起 w*h 像素矩形填 0/1(像素精確;bank 26,fbrect.c) */
void fb_fill_rect(uint8_t x, uint8_t y, uint8_t w, uint8_t h,
                  uint8_t on) BANKED;

/* 標記像素行區間 [y, y+h) 為髒(字模繪製後呼叫) */
void fb_mark_dirty(uint8_t y, uint8_t h) NONBANKED;
void fb_mark_dirty_rect(uint8_t x, uint8_t y, uint8_t w, uint8_t h) BANKED;

/* Select an already composed 160x144 1bpp buffer (WRAM or cartridge SRAM).
 * A regular flush copies it into fb before UI drawing. Walking can stream
 * from the selected buffer directly, leaving that full copy until UI entry. */
void fb_present(const uint8_t *src) NONBANKED;
void fb_present_overlay(const uint8_t *src, const uint8_t *overlay,
                        uint8_t width_px) NONBANKED;

/* Walking context enables per-plane world tile reuse. Each plane has one
 * eighteen-row ring; SCX/SCY expose it through the 32x32 hardware tile map,
 * and the raster split follows its displayed row origin.
 * force_full rebuilds both caches.
 * A scroll_buf source uses its current SRAM ring offsets. Stream flushing
 * reads that ring directly; regular flushing materializes it before UI
 * drawing and applies the map title after the background copy. */
void fb_present_map(const uint8_t *src, const uint8_t *overlay,
                    uint8_t width_px, uint16_t vx, uint16_t vy,
                    uint8_t px, uint8_t py, uint8_t force_full) BANKED;

/* 把髒的 tile 行轉 2bpp 寫入 VRAM(STAT 安全,LCD 開著也能用) */
void fb_flush(void) BANKED;

/* DMG 行走刷新:從選定緩衝直接寫隱藏位面,VBlank 翻面後返回。 */
void fb_flush_stream(void) BANKED;

/* Wait for any pending DMG VBlank palette commit. */
void fb_stream_drain(void) BANKED;

/* Finish stale ordinary UI pixels while input is idle.
 * Returns1 only after an identical-frame commit. */
uint8_t fb_ui_idle_sync(void) BANKED;

#endif
