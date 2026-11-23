/* 在 full framebuffer 繪製期間，主迴圈可能數幀不能 joypad()。
 * fb_vbl_isr 已替選單逐幀鎖存按鍵；process 共用同一佇列，避免一幀
 * A/B/START 短按落在 fb_flush 裡而完全遺失。 */
#include <gb/gb.h>
#include "process_input.h"
#include "menu_input.h"

uint8_t process_take_cancel(void) NONBANKED
{
    uint8_t pressed = 0;
    uint8_t tail = menu_joy_tail;
    uint8_t head;

    /* 只在快照並清空佇列時關中斷;逐項 OR 不可擋住顯示分界的 STAT ISR。
     * 新按鍵從舊 head 後面入列,不會覆蓋這次要讀的舊項目。 */
    disable_interrupts();
    head = menu_joy_head;
    menu_joy_tail = head;
    enable_interrupts();

    while (tail != head) {
        pressed |= menu_joy_queue[tail];
        tail = (tail + 1) & (MENU_JOY_QUEUE_SIZE - 1);
    }
    return pressed & (J_A | J_B | J_START);
}
