/* link.c - Game Boy 對戰線(SB/SC)塊傳輸,取代原版 netengine.s
 * (NC2000 UART+IrDA)。硬體替代(用戶決定 2026-07-17):線上位元組
 * 協議為新設計;上層 nf.c 的封包內容/回合語義/錯誤路徑保持原版。
 *
 * 時鐘使用標準串列檔；主機每位元組後留約 2ms，供從機重裝 SB/SC。
 * DIV 間隔及逾時次數按 CPU 倍速調整；傳輸期間保留顯示中斷。
 * 創建遊戲=master(內部時鐘),加入遊戲=slave。
 * 全雙工逐位元組交換;塊 = 同步(HELLO↔READY)→ 250B 資料 → 校驗和
 * → ACK/NAK,NAK/超時整塊最多嘗試 8 次。同步靠交換原子性:一次交換雙方
 * 同時看到對方同步字,同拍進入資料段;中途入場的錯位由校驗和攔下,
 * 重試回同步段自愈。
 *
 * 超時:slave 等時鐘、雙方等同步字都有輪詢預算 → 失敗碼,上層顯示
 * 原版「数据传送失败/数据接收失败」。 */
#pragma bank 31
#include <gb/gb.h>
#include <string.h>
#include "link.h"
#include "sram_layout.h"
#include "fb.h"                 /* fb_stream_drain:進資料段前收乾畫面串流 */

#define LK_HELLO 0xA5           /* 發送方同步字 */
#define LK_READY 0x5A           /* 接收方同步字 */
#define LK_ACK   0x06
#define LK_NAK   0x15
#define LK_IDLE  0x00
#define LK_RETRY 8              /* 資料段重試(2026-08-02 由 3 提高:一個位元組
                                 * 掉拍就整塊作廢,3 次太薄) */
#define LK_CPU_DIV 1            /* DMG ROM 在所有機型均使用普速。 */
#define LK_GAP_DIV_TICKS 32     /* 普速 DIV32／倍速 DIV64，名義約 1.95ms。 */
#define LK_SYNC_TRIES 512

/* 塊校驗:Fletcher(mod 256),兩個位元組。2026-08-02 由單一 8 位元和換掉。
 * 舊的純和有兩個要命的性質:
 *   · 誤收機率 1/256——連線對戰每回合傳一塊,玩久了必然撞上一次,撞上就是
 *     對方的角色資料被靜默寫錯;
 *   · 對「位元組錯位」完全免疫不了也完全查不出——而錯位正是本連線最常見
 *     的故障模式(從機漏掉一拍,之後整塊平移),純和換個順序結果不變。
 * s2 帶位置權重,錯位一格就變號;誤收降到約 1/65536。
 *
 * 注意這改變了線上協議(校驗和從 1 位元組變 2 位元組):**雙方都要換新
 * ROM**。舊版對新版會在校驗段對不上 → NAK → 重試耗盡 → 「数据传送失败」,
 * 不會靜默吃壞資料,但也連不起來。 */
#define LK_SUM(b)   do { s1 += (b); s2 += s1; } while (0)
#define LK_SYNC_TOUTS 200       /* 普速 200 次／倍速 400 次超時。 */

static uint8_t lk_master;
uint8_t link_mock;
uint8_t link_patience;  /* 0=握手期(視窗盡即失敗) 1=對局期(等對方出招,
                         * 可等任意久,B 鍵取消)。link_init 清 0,
                         * nf.c 初始互換成功後置 1 */

__at(SRAM_LINK_MOCK) static uint8_t mock_buf[LINK_PKT_SIZE];
#if SRAM_LINK_MOCK + LINK_PKT_SIZE > 0xC000 || (SRAM_LINK_MOCK + LINK_PKT_SIZE > SRAM_NET_PKT && SRAM_NET_PKT + LINK_PKT_SIZE > SRAM_LINK_MOCK)
#error Link buffers overlap or exceed SRAM
#endif

/* 交換 1 位元組(全雙工)。master 供時鐘,交換後留 LK_GAP 步調間隙讓
 * slave 重裝 SB/SC;slave 以輪詢計數防死等。
 * 回 <0x100 = 對方位元組;0x100 = slave 等時鐘超時。
 *
 * 這裡沒有逐位元組的重同步:master 只要在 slave 還沒把 SC 重新武裝好之前
 * 就送出下一個時鐘,那個位元組對 slave 就是整個消失,之後全部錯位一格。
 * 所以資料段的正確性依賴從機在下一次位元組交換前重裝完成;
 * 校驗和及整塊重試會攔下偶發掉拍。 */
static uint16_t xfer(uint8_t out)
{
    uint16_t guard;
    uint8_t in, gap_start, gap_ticks;

    SB_REG = out;
    if (lk_master) {
        SC_REG = SIOF_XFER_START | SIOF_CLOCK_INT;
        guard = 0;
        while (SC_REG & SIOF_XFER_START) {
            if (++guard == 4096) {      /* 硬體約 1ms 必完成;此保險防
                                         * 無串列實作的模擬器死等 */
                SC_REG = 0;
                return 0x100;
            }
        }
        in = SB_REG;
        gap_ticks = LK_GAP_DIV_TICKS * LK_CPU_DIV;
        gap_start = DIV_REG;
        while ((uint8_t)(DIV_REG - gap_start) < gap_ticks)
            ;                           /* 中斷仍可執行;按硬體時基留重裝間隙 */
        return in;
    }
    SC_REG = SIOF_XFER_START;           /* 外部時鐘:等 master */
    guard = 0;
    while (SC_REG & SIOF_XFER_START) {
        if (++guard == 4096) {          /* 普速約 59ms；等待視窗
                                         * 由同步層的 LK_SYNC_TOUTS 累計 */
            SC_REG = 0;                 /* 撤銷本次待傳 */
            return 0x100;
        }
    }
    return SB_REG;
}

void link_init(uint8_t master)
{
    lk_master = master;
    link_patience = 0;
    SC_REG = 0;
    SB_REG = 0xFF;
}

void link_exit(void)
{
    SC_REG = 0;
    SB_REG = 0xFF;
}

/* 同步:反覆送 my_word 直到收到 peer_word。
 * 回 0=同步成功 1=整體失敗(視窗盡/B 取消) 2=本輪預算盡(重試一輪)。
 * 對局期(link_patience)無視窗上限,只認 B 取消;B 需先見過釋放才受理,
 * 免得選單殘留的按壓誤觸退出。 */
static uint8_t sync_word(uint8_t my_word, uint8_t peer_word)
{
    uint16_t tries, touts = 0;
    uint16_t r;
    uint16_t timeout_limit = LK_SYNC_TOUTS * LK_CPU_DIV;
    uint8_t b_armed = (joypad() & J_B) ? 0 : 1;

    for (tries = 0; ; tries++) {
        if (tries == LK_SYNC_TRIES) {
            if (!link_patience)
                return 2;
            tries = 0;
        }
        r = xfer(my_word);
        if (r == peer_word)
            return 0;
        if (joypad() & J_B) {
            if (b_armed)
                return 1;
        } else {
            b_armed = 1;
        }
        if (r > 0xFF && !link_patience && ++touts == timeout_limit)
            return 1;
    }
}

/* 資料段也保持中斷啟用:DMG 顯示要靠 STAT ISR 切換 tile 地址模式。
 * 每個位元組後由 master 按 DIV 留重裝間隙;若中斷仍造成掉拍,
 * Fletcher 校驗和會使整塊重試。 */

/* 發送 250B 塊。0=成功 1=失敗(超時/重試耗盡) */
uint8_t link_send_block(const uint8_t *buf)
{
    uint8_t try_n, s1, s2, ok;
    uint16_t r;
    uint8_t i;

    if (link_mock) {                    /* 環回:寫入 mock 緩衝 */
        memcpy(mock_buf, buf, LINK_PKT_SIZE);
        return 0;
    }
    for (try_n = 0; try_n < LK_RETRY; try_n++) {
        fb_stream_drain();
        r = sync_word(LK_HELLO, LK_READY);
        if (r == 1)
            return 1;                   /* 視窗盡/B 取消:不燒重試 */
        if (r == 2)
            continue;

        s1 = s2 = 0;
        ok = 1;
        for (i = 0; i < LINK_PKT_SIZE; i++) {
            r = xfer(buf[i]);
            if (r > 0xFF) {
                ok = 0;
                break;
            }
            LK_SUM(buf[i]);
        }
        if (ok) {
            r = xfer(s1);               /* 校驗和低位 */
            if (r > 0xFF)
                ok = 0;
        }
        if (ok) {
            r = xfer(s2);               /* 校驗和高位 */
            if (r > 0xFF)
                ok = 0;
        }
        if (ok) {
            r = xfer(LK_IDLE);          /* 讀 ACK/NAK */
            ok = (r == LK_ACK);
        }
        if (ok)
            return 0;
    }
    return 1;
}

/* 接收 250B 塊。0=成功 1=失敗 */
uint8_t link_recv_block(uint8_t *buf)
{
    uint8_t try_n, s1, s2, ok, got1;
    uint16_t r;
    uint8_t i;

    if (link_mock) {                    /* 環回:讀 mock 緩衝 */
        memcpy(buf, mock_buf, LINK_PKT_SIZE);
        return 0;
    }
    for (try_n = 0; try_n < LK_RETRY; try_n++) {
        fb_stream_drain();
        r = sync_word(LK_READY, LK_HELLO);
        if (r == 1)
            return 1;                   /* 視窗盡/B 取消:不燒重試 */
        if (r == 2)
            continue;

        s1 = s2 = 0;
        got1 = 0;                       /* 只在低位收到後才被讀,先給值免警告 */
        ok = 1;
        for (i = 0; i < LINK_PKT_SIZE; i++) {
            r = xfer(LK_IDLE);
            if (r > 0xFF) {
                ok = 0;
                break;
            }
            buf[i] = (uint8_t)r;
            LK_SUM((uint8_t)r);
        }
        if (ok) {
            r = xfer(LK_IDLE);          /* 收校驗和低位 */
            if (r > 0xFF)
                ok = 0;
            else
                got1 = (uint8_t)r;
        }
        if (ok) {
            r = xfer(LK_IDLE);          /* 收校驗和高位 */
            if (r <= 0xFF && got1 == s1 && (uint8_t)r == s2) {
                if (xfer(LK_ACK) == LK_IDLE)
                    return 0;
                continue;
            }
            xfer(LK_NAK);
        }
    }
    return 1;
}
