# 英雄坛说 GBC 移植
#
# ROM: MBC5 + 32KB SRAM + 電池(-yt 0x1B -ya 4),CGB 專用(-yC)
#
# 512KB / 32 banks(2026-07-29 重排;內容實佔 434KB,原本 1MB 有一半是
# 每 bank 的內部碎片)。bank 配置:
#   0       HOME
#   1- 8    tiles          9-10  mapblob      11     player/player_girl
#   12-14   textbank       15    pinyin       16-22  font12(全一级字)
#   23      font12/16 碼表 + guide.c + input_py.c
#   24      gamedata + fight/fight_msgs/panyan
#   25      font16 字模 + cheat + fb
#   26      UI 引擎組(blit/game/menu/ui/walk/npc/textui…)
#   27      規則組(perform/save/serve/baishi/menu_*…)
#   28      任務組(create/task/pyh_quest)
#   29-30   guide 文本(guide_b1 尚餘 ~15.6KB)
#   31      battle_loot/link/nf/goods_impl/uiinv + 成長區
#           (攻略長到第三塊時 guide_b2 進駐)
# bank0 吃緊時的遷出原則(2026-07-29 實作 goods_impl.c / uiinv.c):
#   選單函式指標表(cmenu_t/menu_fn/show_fn)與其處理器本體必須留 HOME
#   ——menu.c 在 bank 26 跨 bank 讀表、經指標呼叫處理器;
#   引用 menutext.c(bank 26)mt_* 字串的程式碼也必須留 HOME。
#   其餘「以名字直接呼叫、只碰 WRAM/自行切 bank」的實作都可遷出。
#   注意反作用力:HOME 函式改 BANKED 會讓「呼叫端」那個 bank 變大。
#   bank 26 只剩 43 字節,ui_invert 就是因此無法 BANKED(見 uiinv.c)。
#   make 每次都跑 check_home.py,它現在也守 bank1-31 的 16384 上限
#   ——ASlink 溢出不報錯,溢出的 ROM 是無聲全壞。
# 改 bank 要同步:各 res_t first_bank(bin2banks 呼叫處)、下面的
# --first-bank/--misc-bank、gen_*_msgs.py 的 #pragma、GAMEDATA_BANK、
# gen_guide.py 的 GUIDE_FIRST_BANK。

GBDK  = tools/gbdk
LCC   = $(GBDK)/bin/lcc
PYTHON ?= python

# -yp 0x14C=2:卡帶頭 Mask ROM Version Number。這欄是單純的十進位整數,
# 檢視工具顯示成「1.<值>」;曾誤填 0x12(當成 BCD)結果報 1.18。
# -Wf--opt-code-size 實測過(2026-08-01):程式 bank 淨省 38 字節,而且讓
# bank24/25/28 反而變大(28 從剩 151 掉到 85),不值得,故不加。
ROMFLAGS = -Wm-yC -Wm-yt0x1B -Wm-ya4 -Wm-yo32 -Wm-yn"GMUD" -Wm-yp0x14C=2
SRC = $(wildcard src/*.c)
# DMG 版使用 MBC1 + 8KB SRAM + 32 ROM banks；不設定 CGB header flag。
ROMFLAGS_DMG = -Wm-yt0x03 -Wm-ya1 -Wm-yo32 -Wm-yn"GMUD" -Wm-yp0x14C=2
SRC_DMG = $(wildcard src_dmg/*.c)

all: build/hero.gbc

dmg: build/hero_dmg.gb

eng: build/hero_dmg_eng.gb

# 英文版文字資料重生(C 陣列、textbank、地圖名、攻略);之後再 make eng
eng-text:
	$(PYTHON) tools/eng/build_eng.py

build/hero.gbc: $(SRC) $(wildcard src/*.h)
	$(PYTHON) tools/check_selfswitch.py src
	$(LCC) $(ROMFLAGS) -Wl-m -Wl-j -o $@ $(SRC)
	$(PYTHON) tools/check_home.py build/hero.noi

build/hero_dmg.gb: $(SRC_DMG) $(wildcard src_dmg/*.h) tools/check_dmg_cart.py
	$(PYTHON) tools/check_selfswitch.py src_dmg
	$(LCC) $(ROMFLAGS_DMG) -Wl-m -Wl-j -o $@ $(SRC_DMG)
	$(PYTHON) tools/check_home.py build/hero_dmg.noi
	$(PYTHON) tools/check_dmg_cart.py build/hero_dmg.gb build/hero_dmg.noi src_dmg

# 英文版 DMG:src_dmg_eng 為 src_dmg 的英譯分支,卡帶規格與 DMG 版相同。
# 文字資料由 tools/eng/build_eng.py 重新產生;check_xbank.py 守跨 bank 引用。
SRC_DMG_ENG = $(wildcard src_dmg_eng/*.c)
build/hero_dmg_eng.gb: $(SRC_DMG_ENG) $(wildcard src_dmg_eng/*.h) tools/check_dmg_cart.py
	$(PYTHON) tools/check_selfswitch.py src_dmg_eng
	$(LCC) $(ROMFLAGS_DMG) -Wl-m -Wl-j -o $@ $(SRC_DMG_ENG)
	$(PYTHON) tools/check_home.py build/hero_dmg_eng.noi
	$(PYTHON) tools/check_dmg_cart.py build/hero_dmg_eng.gb build/hero_dmg_eng.noi src_dmg_eng

# 資料管線(字源:文曲星 TTF,雙字體;碼表已分家 2026-07-18:
# font12=charset12(全一级字,拼音輸入),font16=charset16(16px 實際用字))
font: assets/charset.txt
	$(PYTHON) tools/gen_imecharset.py
	rm -f src/font12_cjk_*.c src/font16_cjk_*.c
	$(PYTHON) tools/build_font.py --charset assets/charset12.txt \
		--ttf assets/wqx-12.ttf --px 12 --cell-h 13 \
		--name font12 --first-bank 16 --misc-bank 23 --out-dir src
	$(PYTHON) tools/build_font.py --charset assets/charset16.txt \
		--ttf assets/wqx-16.ttf --px 16 --cell-h 16 \
		--name font16 --first-bank 25 --misc-bank 23 --out-dir src

charset:
	$(PYTHON) tools/extract_charset.py .. assets/charset.txt

clean:
	rm -f build/hero.gbc build/hero_dmg.gb build/*.ihx build/*.map

.PHONY: all dmg eng eng-text font charset clean
