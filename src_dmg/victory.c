/* 首通紀錄和本次開機的獎品 */
#pragma bank 14
#include <gb/gb.h>
#include <stddef.h>
#include <string.h>
#include "victory.h"
#include "sram_layout.h"
#include "text.h"
#include "textbank_res.h"
#include "goods.h"
#include "gamedata.h"
#include "fb.h"
#include "font.h"
#include "ui.h"

typedef struct {
    volatile uint8_t valid;
    uint8_t version, boss, mode;
    uint16_t hours;
    uint8_t minutes, seconds, reputation, kills, hunts, contracts;
    uint8_t name[MAX_NAME + 1], rank[9];
    uint8_t check;
} victory_t;

#define VICTORY_VALID 0xC7
#define VICTORY_VERSION 1
#define PRIZE_MAX 3
#define records ((victory_t *)SRAM_VICTORY)
typedef char victory_fits[(SRAM_VICTORY + 2 * sizeof(victory_t)
                           <= SRAM_SAVE_SLOT1) ? 1 : -1];

/* WRAM：領取狀態分槽，背包標記只屬於目前載入的角色。 */
static uint8_t claimed[2] = { 0, 0 };
static uint8_t prize_slots[PRIZE_MAX];   /* 格內數量的位移，0 表示沒有獎品 */

static uint8_t checksum(const victory_t *r)
{
    const uint8_t *p = (const uint8_t *)r;
    uint8_t i, sum = 0;

    for (i = 1; i < offsetof(victory_t, check); i++)
        sum = (uint8_t)((sum << 1) | (sum >> 7)) ^ p[i];
    return sum;
}

static uint8_t cleared(const victory_t *r)
{
    return r->valid == VICTORY_VALID && r->version == VICTORY_VERSION
        && r->boss >= 1 && r->boss <= 3 && r->mode <= 2
        && r->minutes < 60 && r->seconds < 60 && r->check == checksum(r);
}

void victory_record(uint8_t ex, const uint8_t *rank) BANKED
{
    victory_t *r = &records[active_slot];

    if (ex > 2 || cleared(r))
        return;

    r->valid = 0;
    r->version = VICTORY_VERSION;
    r->boss = ex + 1;
    r->mode = speed_mode <= 2 ? speed_mode : 0;
    r->hours = hero.game_hour;
    r->minutes = hero.game_min;
    r->seconds = hero.game_sec;
    r->reputation = hero.man_daode;
    r->kills = hero.npc_kill;
    r->hunts = hero.guan_kill;
    r->contracts = hero.si_kill;
    memcpy(r->name, hero.man_name, MAX_NAME);
    r->name[MAX_NAME] = 0;
    memcpy(r->rank, rank, 8);
    r->rank[8] = 0;
    r->check = checksum(r);
    r->valid = VICTORY_VALID;
}

void victory_load(void) NONBANKED
{
    memset(prize_slots, 0, sizeof prize_slots);
}

void victory_reset_slot(void) BANKED
{
    records[active_slot].valid = 0;
    claimed[active_slot] = 0;
    victory_load();
}

/* 按原始掉落表發放，戰鬥途中被擊落的武器也算。BOSS3 只有道袍。 */
static uint8_t prizes(const victory_t *r, uint8_t *ids)
{
    uint8_t n;
    uint16_t off;

    if (r->boss == 3)
        return 0;
    off = text_get_ptr(TC_NPC_DATA, BOSS1_NPC + r->boss - 1);
    res_read(&textbank_res, off + offsetof(npc_state_t, npc_goods), ids, PRIZE_MAX);
    for (n = 0; n < PRIZE_MAX && ids[n]; n++)
        ids[n] &= 0x7F;
    return n;
}

#define UNAVAILABLE 0
#define RECEIVED    1
#define BAG_FULL    2

uint8_t victory_claim(void) BANKED
{
    const victory_t *r = &records[active_slot];
    uint8_t ids[PRIZE_MAX], slots[PRIZE_MAX];
    uint8_t i, n, found = 0;

    if (!cleared(r) || claimed[active_slot])
        return UNAVAILABLE;
    n = prizes(r, ids);
    if (!n)
        return UNAVAILABLE;
    for (i = 1; i < 2 * MAX_GOODS && found < n; i += 2)
        if (!hero.man_goods[i])
            slots[found++] = i;
    if (found < n)
        return BAG_FULL;

    for (i = 0; i < n; i++) {
        prize_slots[i] = slots[i];
        hero.man_goods[slots[i] - 1] = ids[i];
        hero.man_goods[slots[i]] = 1;
    }
    claimed[active_slot] = 1;
    return RECEIVED;
}

/* 丟棄、出售、交付同名物品時，優先消耗未裝備的獎品。 */
uint8_t victory_consumable(uint8_t id) NONBANKED
{
    uint8_t i, x;

    for (i = 0; i < PRIZE_MAX; i++) {
        x = prize_slots[i];
        if (x && hero.man_goods[x] && hero.man_goods[x - 1] == id)
            return x - 1;
    }
    return find_goods(id);
}

/* 戰利品替換同名物品時，將剩餘的一件視為普通物品。 */
void victory_reuse(uint8_t offset) BANKED
{
    uint8_t i, x;

    for (i = 0; i < PRIZE_MAX; i++) {
        x = prize_slots[i];
        if (x && (x == offset + 1 || (hero.man_goods[offset + 1]
                && hero.man_goods[x - 1] == hero.man_goods[offset])))
            prize_slots[i] = 0;
    }
}

static uint8_t clamp_stat(int16_t value)
{
    return value < 0 ? 0 : value > 255 ? 255 : (uint8_t)value;
}

/* 負加成可能已截在 0，不能直接反扣。 */
static void saved_stats(hero_save_t *copy)
{
    int16_t attack = 0, defense = 0, armor = 0;
    uint8_t i, id;

    copy->man_damage = 0;
    for (i = 0; i <= MAX_EQUIP; i++) {
        id = i == MAX_EQUIP ? copy->man_weapon : copy->man_equip[i];
        if (!(id & 0x80))
            continue;
        get_goods_attr(id & 0x7F);
        if (i == MAX_EQUIP)
            copy->man_damage = goods_attr[2];
        else
            armor += goods_attr[2];
        attack += (int8_t)goods_attr[3];
        defense += (int8_t)goods_attr[4];
    }
    copy->man_armor = clamp_stat(armor);
    copy->man_attack = clamp_stat(attack);
    copy->man_defense = clamp_stat(defense);
}

/* 只處理存檔副本，存檔後仍可使用身上的獎品。 */
void victory_filter_save(hero_save_t *copy) BANKED
{
    uint8_t i, x, id, refresh = 0;
    uint8_t *equipped;

    for (i = 0; i < PRIZE_MAX; i++) {
        x = prize_slots[i];
        if (!x)
            continue;
        id = copy->man_goods[x - 1];
        copy->man_goods[x - 1] = 0;
        if (!copy->man_goods[x])
            continue;
        copy->man_goods[x] = 0;
        get_goods_attr(id & 0x7F);
        equipped = goods_attr[0] == WEAPON_WU
                 ? &copy->man_weapon : &copy->man_equip[goods_attr[1]];
        if (*equipped != id)
            continue;
        *equipped = 0;
        refresh = 1;
    }
    if (refresh)
        saved_stats(copy);
}

/* 12px 字模，數值靠右對齊。 */
static void number(uint8_t right, uint8_t y, uint16_t value, uint8_t digits)
{
    do {
        right -= 6;
        font_draw_ascii(right, y, '0' + (uint8_t)(value % 10));
        value /= 10;
        if (digits)
            digits--;
    } while (value || digits);
}

static void draw_result(const victory_t *r)
{
    static const uint8_t modes[3][4] = { "EXT", "ADV", "BSC" };

    font_draw_text(8, 20, r->name);
    font_draw_text(71, 20, modes[r->mode]);
    font_draw_text(122, 20, "BOSS");
    font_draw_ascii(146, 20, '0' + r->boss);

    font_draw_text(8, 35, "\xCD\xA8\xB9\xD8\xCA\xB1\xBC\xE4"); /* 通关时间 */
    number(116, 35, r->hours, 2);
    font_draw_ascii(116, 35, ':');
    number(134, 35, r->minutes, 2);
    font_draw_ascii(134, 35, ':');
    number(152, 35, r->seconds, 2);

    font_draw_text(8, 50, "\xC6\xC0\xB6\xA8");     /* 评定 */
    font_draw_text(38, 50, r->rank);
    font_draw_text(104, 50, "\xC3\xFB\xC9\xF9");   /* 名声 */
    number(152, 50, r->reputation, 1);
    font_draw_text(8, 65, "\xBF\xB3\xC9\xB1");   /* 砍杀 */
    number(52, 65, r->kills, 1);
    font_draw_text(58, 65, "\xD7\xB7\xC9\xB1");  /* 追杀 */
    number(102, 65, r->hunts, 1);
    font_draw_text(108, 65, "\xC9\xB1\xCB\xC0"); /* 杀死 */
    number(152, 65, r->contracts, 1);
}

static void draw_prizes(const uint8_t *ids, uint8_t n)
{
    uint8_t line[25], i, len = 0;
    const uint8_t *name;

    for (i = 0; i < n; i++) {
        if (i && len < sizeof line - 1)
            line[len++] = ' ';
        name = get_goods_name(ids[i]);
        while (*name != 0xFF && len < sizeof line - 1)
            line[len++] = *name++;
    }
    line[len] = 0;
    font_draw_text(80 - len * 3, 87, line);
}

static void draw_page(uint8_t status)
{
    const victory_t *r = &records[active_slot];
    uint8_t ids[PRIZE_MAX], n, can_claim = 0;

    fb_clear();
    ui_hline(8, 37, 8);
    font_draw_text(44, 2, "\xCA\xD7\xB4\xCE\xCD\xA8\xB9\xD8\xBC\xC7\xC2\xBC"); /* 首次通关记录 */
    ui_hline(122, 151, 8);
    if (!cleared(r)) {
        font_draw_text(56, 64, "\xC9\xD0\xCE\xB4\xCD\xA8\xB9\xD8"); /* 尚未通关 */
    } else {
        draw_result(r);
        n = prizes(r, ids);
        if (n) {
            ui_hline(8, 151, 81);
            draw_prizes(ids, n);
            if (claimed[active_slot]) {
                font_draw_text(23, 103, "\xB1\xBE\xB4\xCE\xD2\xD1\xC1\xEC \xBD\xB1\xC6\xB7\xB2\xBB\xB4\xE6\xB5\xB5"); /* 本次已领 奖品不存档 */
            } else {
                can_claim = 1;
                if (status == BAG_FULL)
                    font_draw_text(47, 103, n == 2 ? "\xB1\xB3\xB0\xFC\xD0\xE8\xC1\xF4" "2\xB8\xF1" : "\xB1\xB3\xB0\xFC\xD0\xE8\xC1\xF4" "3\xB8\xF1"); /* 背包需留2/3格 */
                else
                    font_draw_text(11, 103, "\xC3\xBF\xB4\xCE\xBF\xAA\xBB\xFA\xBF\xC9\xC1\xEC \xBD\xB1\xC6\xB7\xB2\xBB\xB4\xE6\xB5\xB5"); /* 每次开机可领 奖品不存档 */
            }
        }
    }
    if (can_claim) {
        font_draw_text(26, 123, "A \xC1\xEC\xBD\xB1"); /* A 领奖 */
        ui_invert(20, 121, 48, 17);
    }
    font_draw_text(can_claim ? 98 : 62, 123, "B \xB7\xB5\xBB\xD8"); /* B 返回 */
    fb_flush();
}

void victory_page(void) BANKED
{
    uint8_t key, status;

    draw_page(UNAVAILABLE);
    for (;;) {
        key = wait_key();
        if (key == K_ESC)
            return;
        if (key == K_CR) {
            status = victory_claim();
            if (status != UNAVAILABLE)
                draw_page(status);
        }
    }
}
