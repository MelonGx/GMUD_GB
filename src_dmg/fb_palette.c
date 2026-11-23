/* Dynamic DMG raster interrupts reside in HOME, independent of banks. */
#include <gb/gb.h>
#include <gb/isr.h>
#include "menu_input.h"

volatile uint8_t fb_active_plane;
volatile uint8_t fb_present_plane;
volatile uint8_t fb_present_pending;
volatile uint8_t fb_active_rot_x, fb_present_rot_x;
volatile uint8_t fb_active_rot_y, fb_present_rot_y;
volatile uint8_t fb_active_top_lcdc, fb_present_top_lcdc;
volatile uint8_t fb_active_lyc_first, fb_present_lyc_first;

/* The current LYC is the last scanline before a physical row-9 or row-0
 * boundary. Toggle LCDC.4 in its HBlank, or immediately if LY advanced.
 * The second boundary is 72 lines later; after that, disable coincidence
 * with LYC255 until VBlank restores the active plane's first boundary. */
void fb_lcd_isr(void) NONBANKED __naked
{
__asm
    push af
    push bc
    ldh a, (0x45)
    ld b, a
1$:
    ldh a, (0x41)
    and a, #3
    jr z, 2$
    ldh a, (0x44)
    cp a, b
    jr z, 1$
2$:
    ldh a, (0x40)
    xor a, #0x10
    ldh (0x40), a
    ld a, b
    cp a, #72
    jr nc, 3$
    add a, #72
    jr 4$
3$:
    ld a, #255
4$:
    ldh (0x45), a
    pop bc
    pop af
    reti
__endasm;
}

ISR_VECTOR(VECTOR_STAT, fb_lcd_isr)

void fb_vbl_isr(void) NONBANKED
{
    if (fb_present_pending) {
        fb_active_plane = fb_present_plane;
        fb_active_rot_x = fb_present_rot_x;
        fb_active_rot_y = fb_present_rot_y;
        SCX_REG = fb_active_rot_x << 3;
        SCY_REG = fb_active_rot_y << 3;
        fb_active_top_lcdc = fb_present_top_lcdc;
        fb_active_lyc_first = fb_present_lyc_first;
        LCDC_REG = (LCDC_REG & (uint8_t)~LCDCF_BG9C00)
                 | (fb_active_plane ? LCDCF_BG9C00 : 0);
        BGP_REG = fb_active_plane ? 0xF0 : 0xCC;
        fb_present_pending = 0;
    }
    LCDC_REG = (LCDC_REG & (uint8_t)~LCDCF_BG8000) | fb_active_top_lcdc;
    LYC_REG = fb_active_lyc_first;
    /* A delayed line-143 STAT can coexist with higher-priority VBlank.
     * It belongs to the previous frame and must not toggle the new top. */
    IF_REG &= (uint8_t)~LCD_IFLAG;

    if (menu_joy_active) {
        uint8_t raw = joypad();
        uint8_t pressed = raw & (uint8_t)~menu_joy_prev;
        menu_joy_prev = raw;
        menu_joy_now = raw;
        if (pressed) {
            uint8_t next = (menu_joy_head + 1) & (MENU_JOY_QUEUE_SIZE - 1);
            if (next != menu_joy_tail) {
                menu_joy_queue[menu_joy_head] = pressed;
                menu_joy_head = next;
            }
        }
    }
}

void fb_dmg_irq_init(void) NONBANKED
{
    disable_interrupts();
    fb_active_plane = 0;
    fb_present_plane = 0;
    fb_present_pending = 0;
    fb_active_rot_x = fb_present_rot_x = 0;
    fb_active_rot_y = fb_present_rot_y = 0;
    fb_active_top_lcdc = fb_present_top_lcdc = LCDCF_BG8000;
    fb_active_lyc_first = fb_present_lyc_first = 71;
    BGP_REG = 0xCC;
    LYC_REG = 71;
    STAT_REG = STATF_LYC;
    IF_REG &= (uint8_t)~LCD_IFLAG;
    add_VBL(fb_vbl_isr);
    set_interrupts(VBL_IFLAG | LCD_IFLAG);
}
