#include <gb/gb.h>
#include <string.h>
#include "res.h"

void res_read(const res_t *r, uint16_t off, uint8_t *dst, uint16_t n)
{
    uint8_t bank_save = _current_bank;
    uint8_t chunk = (uint8_t)(off >> 14);
    uint16_t rem = off & 0x3FFF;
    uint16_t take;

    while (n) {
        take = 16384 - rem;
        if (take > n)
            take = n;
        SWITCH_ROM(r->first_bank + chunk);
        memcpy(dst, r->chunks[chunk] + rem, take);
        dst += take;
        n -= take;
        rem = 0;
        chunk++;
    }
    SWITCH_ROM(bank_save);
}

/* Preserve the general reader's exact two-chunk semantics at xx3FFF. */
static uint16_t res_read16_cross(const res_t *r, uint16_t off)
{
    uint8_t b[2];
    res_read(r, off, b, 2);
    return (uint16_t)b[0] | ((uint16_t)b[1] << 8);
}

/* SDCC call 1: DE=resource, BC=offset; return little-endian value in BC.
 * Resource descriptors and chunk-pointer tables remain in HOME. The
 * source pointer comes from the table, so a chunk need not start at 4000.
 * IRQs stay enabled and the original current/hardware bank is restored. */
uint16_t res_read16(const res_t *r, uint16_t off) __naked
{
    r; off;
__asm
    ld a, b
    and a, #0x3F
    cp a, #0x3F
    jr nz, 1$
    ld a, c
    inc a
    jp z, _res_read16_cross
1$:
    ldh a, (__current_bank)
    push af
    ld a, b
    rlca
    rlca
    and a, #3
    ld l, a
    ld a, (de)
    add a, l
    push af                 ; Resource bank = first_bank + chunk
    inc de
    inc de                  ; Skip first_bank and nbanks
    ld a, (de)
    ld l, a
    inc de
    ld a, (de)
    ld d, a
    ld e, l                 ; DE = HOME chunk-pointer table
    ld a, b
    rlca
    rlca
    rlca
    and a, #6               ; Chunk index * sizeof(pointer)
    ld l, a
    ld h, #0
    add hl, de
    ld a, (hl+)
    ld e, a
    ld d, (hl)
    ld a, b
    and a, #0x3F
    ld b, a
    ld l, c
    ld h, b
    add hl, de              ; Source = chunks[chunk] + (off & 3FFF)
    pop af
    ldh (__current_bank), a
    ld (#_rROMB0), a
    ld a, (hl+)
    ld c, a
    ld b, (hl)
    pop af
    ldh (__current_bank), a
    ld (#_rROMB0), a
    ret
__endasm;
}
