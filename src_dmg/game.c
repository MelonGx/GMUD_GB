/* game.c - 主選單與角色維護,逐例程移植原版 game.s
 *
 * 對照表:show_game_menu/main_menu/sys_menu/neili_menu/show_look_menu/
 *   show_hp/show_desc/show_score/show_more/save_game/end_game/
 *   setup_maxhp → 同名
 * 開機流程 game: 段與建角維護(game_boot/new_game/set_attr/clear_apply/
 *   check_player)在 create.c(bank 28,隨模組③遷出救 bank25 空間)
 * 結束遊戲:原版退回文曲星系統;GBC 無宿主 → quit_flag 回標題畫面
 * 代碼在 bank 25。
 */
#pragma bank 26
#include <gb/gb.h>
#include <string.h>
#include "game.h"
#include "save.h"
#include "victory.h"
#include "text.h"
#include "menu.h"
#include "menutext.h"
#include "ui.h"
#include "font.h"
#include "fb.h"
#include "blit.h"
#include "skill.h"
#include "goods.h"
#include "le16_write_body.h"
#include "serve.h"
#include "cheat.h"
#include "gamedata.h"
#include "task.h"
#include "fight_internal.h"

#define MAIN_X0   8
#define MAIN_Y0   1
#define FRAME_Y0  4
#define SYS_X0    114
#define LOOK_X0   6
#define LOOK_X1   156
#define LOOK_ROWS 5
#define LOOK_TEXT_Y (FRAME_Y0 + MENU_ROW_H)
#define LOOK_Y1   (LOOK_TEXT_Y + LOOK_ROWS * MENU_ROW_H + 1)
#define SAVE_INTERVAL 300

uint8_t quit_flag;
uint32_t save_time;             /* create.c(game_boot)錨定 */

#define tplbuf (gfx_scratch + 192)      /* 模板工作副本(≤184B) */

static void putw(uint8_t *p, const void *v)
{
    LE16_PUTW_BODY(a);
}

/* ---- 查看:show_more 分頁(5 行;DOWN 續頁,LEFT/RIGHT/ESC 回推) ---- */
static void show_more(void)
{
    uint8_t k, line, y;

    for (;;) {
        fb_fill_rect(LOOK_X0, LOOK_TEXT_Y,
                     LOOK_X1 - LOOK_X0,
                     LOOK_Y1 - LOOK_TEXT_Y - 1, 0);
        y = LOOK_TEXT_Y;
        for (line = 0; line < LOOK_ROWS; line++, y += MENU_ROW_H) {
            show_one_line(LOOK_X0 / 6, y);
            /* show_one_line 已跳過行終符；與 show_string 同樣判斷雙 0。 */
            if (*ss_ptr == 0) {
                fb_flush();
                return;
            }
        }
        font_draw_ascii(108, LOOK_TEXT_Y + (LOOK_ROWS - 1) * MENU_ROW_H + 4, 'v');
        fb_flush();
        for (;;) {
            k = wait_key();
            if (k == K_DOWN)
                break;                      /* 續頁 */
            if (k == K_LEFT || k == K_RIGHT || k == K_ESC) {
                push_key(k);                /* 回推給查看頁籤 */
                return;
            }
        }
    }
}

/* ---- 查看·狀態(show_hp) ---- */
static void show_hp(void)
{
    varbuf[0] = percent(hero.man_effhp, hero.man_maxhp);
    memcpy(tplbuf, mt_hp_msg, sizeof mt_hp_msg);
    fix_mt_hp_msg(tplbuf);
    format_string(tplbuf);
    ss_ptr = OutBuf;
    show_more();
}

/* ---- 查看·描述(show_desc) ---- */
static void show_desc(void)
{
    uint8_t g = hero.man_gender;
    uint8_t per;

    if (g > 2) g = 2;              /* Old cheat values must not overrun the label table. */
    putw(varbuf, gd_find_name(pai_name_tbl, hero.man_pai));

    varbuf[2] = mt_xingbei[g << 1];         /* 男/女/？ 字符本體 */
    varbuf[3] = mt_xingbei[(g << 1) + 1];

    if (hero.man_age < 16) {
        putw(varbuf + 4, mt_no_per_msg);
    } else {
        const uint8_t *tbl;
        if (g == 0)
            tbl = mt_man_per_desc;
        else if (g == 1)
            tbl = mt_girl_per_desc;
        else
            tbl = (hero.game_hour & 1) ? mt_man_per_desc
                                       : mt_girl_per_desc;
        per = hero.man_per;
        if (per < 10)
            per = 10;
        if (per > 31)
            per = 31;
        per = (uint8_t)(per - 10) / 3;      /* 8 檔;低值使用第一檔 */
        putw(varbuf + 4, tbl + (uint16_t)per * 18);
    }

    obj_flag = 0x80;
    set_obj(0);
    get_skill_desc();
    putw(varbuf + 6, skill_desc_buf);
    putw(varbuf + 8, strong_desc_buf);
    mt_wuyi_rec[0] = 8;                     /* {8, dw varbuf+6} */
    putw(mt_wuyi_rec + 1, varbuf + 6);
    mt_chushou_rec[0] = 4;
    putw(mt_chushou_rec + 1, varbuf + 8);

    memcpy(tplbuf, mt_desc_msg, sizeof mt_desc_msg);
    fix_mt_desc_msg(tplbuf);
    format_string(tplbuf);
    ss_ptr = OutBuf;
    show_more();
}

/* ---- 查看·屬性(show_score) ---- */
static void show_score(void)
{
    memcpy(tplbuf, mt_score_msg, sizeof mt_score_msg);
    fix_mt_score_msg(tplbuf);
    format_string(tplbuf);
    ss_ptr = OutBuf;
    show_more();
}

static const show_fn look_s[3] = { show_hp, show_desc, show_score };
/* look_menu(01000100b/3/00010000b/ICON_MENU1):CR 即退 */
static const cmenu_t look_menu =
    { 3, 3, 1, 0, MSTYLE_ICON1, 4, MF_SHOW_OWNS_INPUT,
      0, look_s, mt_look_menu_items, 0 };

/* 等效 show_look_menu:外框 + 頁籤選單 */
static uint8_t show_look_menu(void)
{
    fb_fill_rect(LOOK_X0 - 1, FRAME_Y0 - 2,
                 LOOK_X1 - LOOK_X0 + 2,
                 LOOK_Y1 - (FRAME_Y0 - 2) + 1, 0);
    ui_hline(LOOK_X0 - 1, LOOK_X1, FRAME_Y0 - 2);
    ui_hline(LOOK_X0 - 1, LOOK_X1, LOOK_Y1);
    ui_vline(LOOK_X0 - 1, FRAME_Y0 - 2, LOOK_Y1);
    ui_vline(LOOK_X1, FRAME_Y0 - 2, LOOK_Y1);

    pop_menu(LOOK_X0 + 8 * 6, FRAME_Y0, &look_menu);
    scroll_to_lcd();
    return 0;
}

/* ---- 功能·內力(neili_menu) ---- */
static uint8_t to_dazuo(void)
{
    dazuo_cmd();
    return 0;
}

static uint8_t to_jiali(void)
{
    jiali();
    scroll_to_lcd();
    fb_flush();
    return 0;
}

static uint8_t to_xiqi(void)
{
    recover();
    scroll_to_lcd();
    fb_flush();
    return 0;
}

static uint8_t to_heal(void)
{
    heal();
    scroll_to_lcd();
    fb_flush();
    return 0;
}

static const menu_fn neili_h[4] = { to_dazuo, to_jiali, to_xiqi, to_heal };
static const cmenu_t neili_menu =
    { 4, 1, 0, 1, MSTYLE_ARROW, 0, 0, neili_h, 0, mt_neili_menu_items, 0 };

/* 等效 show_neili_menu:PullMenu 1 → 獨立運行,退出即全退 */
static uint8_t show_neili_menu(void)
{
    scroll_to_lcd();
    fb_flush();
    pop_menu(SYS_X0, FRAME_Y0 + 8, &neili_menu);
    scroll_to_lcd();
    fb_flush();
    return 2;
}

/* 等效 show_practice(PullMenu 1 同上) */
static uint8_t show_practice(void)
{
    scroll_to_lcd();
    fb_flush();
    practice_cmd();
    return 2;
}

/* ---- 存檔/結束 ---- */
static uint8_t save_game(void)
{
    memcpy(hero.npc_stat_buf, npc_stat_buf, 32);
    save_store();
    setup_maxhp_cmd();
    save_time = hero.mud_age + SAVE_INTERVAL;
    format_string(mt_save_succ_msg);
    message_box(72, 10, 72 + 12 * 5, 26);
    scroll_to_lcd();
    fb_flush();
    return 1;                               /* 回主選單 */
}

static uint8_t end_game(void)
{
    if (!confirm_box(6, 20, 6 + 12 * 12, 48, mt_confirm_msg)) {
        scroll_to_lcd();
        fb_flush();
        return 1;                           /* no:回主選單 */
    }
    if (hero.mud_age >= save_time) {
        if (confirm_box(12, 32, 12 + 12 * 12, 32 + 38, mt_if_save_msg)) {
            memcpy(hero.npc_stat_buf, npc_stat_buf, 32);
            save_store();
        }
    }
    quit_flag = 1;                          /* 等效 exit_game */
    return 2;
}

/* ---- 速度設定(GBC 新增,用戶要求)----
 * EXT:打坐/練功 400ms,學習 250 tick/s;ADV/BSC:打坐/練功約 x8,
 * 學習暫同 EXT。其餘顯示與獎勵差異見 save.h;選單不顯示倍率。 */
static const uint8_t it_ext[] = "EXT";
static const uint8_t it_adv[] = "ADV";
static const uint8_t it_bsc[] = "BSC";
static const uint8_t it_speed[] = "\xCB\xD9\xB6\xC8 ";      /* 速度 */

static uint8_t set_speed(void)
{
    if (menu_set != 2)
        fenshen_disable_bsc_feature();
    speed_mode = menu_set;
    return 1;
}

static const menu_fn spd_h[3] = { set_speed, set_speed, set_speed };
static const uint8_t *const spd_items[3] = { it_ext, it_adv, it_bsc };
static const cmenu_t speed_menu =
    { 3, 1, 0, 1, MSTYLE_RADIO, 4, MF_USESET, spd_h, 0, spd_items, 0 };

#define SPEED_X 84
#define SPEED_Y (FRAME_Y0 + 8)
#define SPEED_BG_XBYTE ((SPEED_X - 2) / 8)
#define SPEED_BG_Y (SPEED_Y - 1)
#define SPEED_BG_BYTES 6
#define SPEED_BG_ROWS (3 * MENU_ROW_H + 2)
#define speed_bg (gfx_scratch + 192)

static uint8_t show_speed_menu(void)
{
    uint8_t row;

    /* 保存框及 13px 字模覆蓋的 x=80..127、y=11..51。
     * 靜態速度選單不使用 tplbuf，暫借其區域 246B 保存父選單背景。 */
    for (row = 0; row < SPEED_BG_ROWS; row++)
        memcpy(speed_bg + (uint16_t)row * SPEED_BG_BYTES,
               fb + ((uint16_t)SPEED_BG_Y + row) * FB_STRIDE + SPEED_BG_XBYTE,
               SPEED_BG_BYTES);
    menu_set = (speed_mode <= 2) ? speed_mode : 0;  /* 游標=現值 */
    pop_menu(SPEED_X, SPEED_Y, &speed_menu);
    for (row = 0; row < SPEED_BG_ROWS; row++)
        memcpy(fb + ((uint16_t)SPEED_BG_Y + row) * FB_STRIDE + SPEED_BG_XBYTE,
               speed_bg + (uint16_t)row * SPEED_BG_BYTES,
               SPEED_BG_BYTES);
    fb_mark_dirty(SPEED_BG_Y, SPEED_BG_ROWS);
    return 0;                               /* 回功能選單 */
}

static const uint8_t it_victory[] = "\xCD\xA8\xB9\xD8 ";  /* 通关 */
static const uint8_t it_cheat[] = "\xD7\xF7\xB1\xD7 ";  /* 作弊 */

static uint8_t show_victory_menu(void) NONBANKED
{
    victory_page();
    scroll_to_lcd();
    fb_flush();
    return 0;
}

static uint8_t show_cheat_menu(void) NONBANKED
{
    cheat_main();
    scroll_to_lcd();
    fb_flush();
    return 0;
}

/* 功能選單:原版 4 項 + 速度 + 通關 + 作弊(yobdc) */
static const menu_fn sys_h[7] = {
    show_neili_menu, show_practice, save_game, end_game,
    show_speed_menu, show_victory_menu, show_cheat_menu,
};
static const uint8_t *const sys_items[7] = {
    mt_sys_menu_i0, mt_sys_menu_i1, mt_sys_menu_i2, mt_sys_menu_i3,
    it_speed, it_victory, it_cheat,
};
static const cmenu_t sys_menu =
    { 6, 1, 0, 1, MSTYLE_ARROW, 0, 0, sys_h, 0, sys_items, 0 };
static const cmenu_t sys_menu_cheat =
    { 7, 1, 0, 1, MSTYLE_ARROW, 0, 0, sys_h, 0, sys_items, 0 };

static uint8_t show_sys_menu(void)
{
    const cmenu_t *m = yobdc_mode() ? &sys_menu_cheat : &sys_menu;
    uint8_t r = pop_menu(SYS_X0, FRAME_Y0, m);

    scroll_to_lcd();
    return (r == 0xFE) ? 2 : 0;
}

/* ---- 主選單 ---- */
static const menu_fn main_h[4] = {
    show_look_menu, show_goods, show_skills, show_sys_menu,
};
/* main_menu(00000000b/4/10000100b/ARROW):橫排 4 項帶框 */
static const cmenu_t main_menu =
    { 4, 4, 1, 1, MSTYLE_ARROW, 0, 0, main_h, 0, mt_main_menu_items, 0 };

void show_game_menu(void) BANKED
{
    scroll_to_lcd();
    pop_menu(MAIN_X0, MAIN_Y0, &main_menu);
    scroll_to_lcd();
    fb_flush();
}

/* setup_maxhp_cmd → create.c(bank 28,省 bank 25 空間)
 * 開機/建角段(game_boot/new_game/set_attr/clear_apply/check_player)
 * → create.c(bank 28) */
