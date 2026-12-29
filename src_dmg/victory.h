#ifndef VICTORY_H
#define VICTORY_H

#include "save.h"

#define BOSS1_NPC 126

void victory_record(uint8_t ex, const uint8_t *rank) BANKED;
void victory_reset_slot(void) BANKED;
void victory_load(void) NONBANKED;
void victory_filter_save(hero_save_t *copy) BANKED;
void victory_reuse(uint8_t offset) BANKED;
uint8_t victory_consumable(uint8_t id) NONBANKED;
uint8_t victory_claim(void) BANKED;
void victory_page(void) BANKED;

#endif
