/* DMG/MGB startup, MBC1 + 512 KiB ROM + 8 KiB SRAM.
 * All cartridge RAM work buffers use the single SRAM bank in mode0.
 */
#include <gb/gb.h>
#include "fb.h"
#include "game.h"

void main(void)
{
    ENABLE_RAM;
    SWITCH_16_8_MODE_MBC1;
    SWITCH_RAM_MBC1(0);
    fb_init();
    SHOW_BKG;
    DISPLAY_ON;
    for (;;) {
        game_boot();
        gmud_loop();
    }
}
