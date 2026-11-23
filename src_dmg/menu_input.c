/* Per-frame menu input and a small VBlank edge queue.  Slow description
 * callbacks may finish later, but direction taps made during them are kept. */
#pragma bank 27
#include <gb/gb.h>
#include <stdint.h>
#include "menu_input.h"
#include "ui.h"
#include "fb.h"

#define DIR_KEYS (J_UP | J_DOWN | J_LEFT | J_RIGHT)
#define SHOW_IDLE_FRAMES 8

volatile uint8_t menu_joy_active;
volatile uint8_t menu_joy_prev;
volatile uint8_t menu_joy_now;
volatile uint8_t menu_joy_head;
volatile uint8_t menu_joy_tail;
volatile uint8_t menu_joy_queue[MENU_JOY_QUEUE_SIZE];

static uint8_t repeat_key;
static uint8_t repeat_ticks;
static uint8_t show_idle;
static uint16_t repeat_frame, show_frame, input_frame;
static uint8_t input_raw;

static uint8_t take_pressed(void)
{
    uint8_t pressed = 0;

    disable_interrupts();
    input_frame = sys_time;
    input_raw = menu_joy_now;
    if (menu_joy_tail != menu_joy_head) {
        pressed = menu_joy_queue[menu_joy_tail];
        menu_joy_tail = (menu_joy_tail + 1) & (MENU_JOY_QUEUE_SIZE - 1);
    }
    enable_interrupts();
    return pressed;
}

static uint8_t direction_key(uint8_t raw)
{
    if (raw & J_UP)    return K_UP;
    if (raw & J_DOWN)  return K_DOWN;
    if (raw & J_LEFT)  return K_LEFT;
    if (raw & J_RIGHT) return K_RIGHT;
    return K_NONE;
}

void menu_input_begin(void) BANKED
{
    waitpadup();
    disable_interrupts();
    menu_joy_prev = 0;
    menu_joy_now = 0;
    menu_joy_head = 0;
    menu_joy_tail = 0;
    menu_joy_active = 1;
    enable_interrupts();
    repeat_key = 0;
    repeat_ticks = 0;
    show_idle = 0;
}

/* Suspend input capture while initializing; raster interrupts stay enabled.
 * Arm before menu drawing. Opening controls already held are not new
 * edges; a direction already held contributes one initial queued move.
 * Process callers keep menu_input_begin's release wait because they also
 * poll held A/B/START as cancellation outside this edge queue. */
void menu_input_begin_early(void) BANKED
{
    uint8_t raw;

    menu_joy_active = 0;
    raw = joypad();
    menu_joy_prev = raw;
    menu_joy_now = raw;
    menu_joy_head = 0;
    menu_joy_tail = 0;
    if (raw & DIR_KEYS) {
        menu_joy_queue[0] = raw & DIR_KEYS;
        menu_joy_head = 1;
    }
    repeat_key = 0;
    repeat_ticks = 0;
    show_idle = 0;
    menu_joy_active = 1;
}

void menu_input_end(void) BANKED
{
    disable_interrupts();
    menu_joy_active = 0;
    menu_joy_head = 0;
    menu_joy_tail = 0;
    enable_interrupts();
}

/* Consume already-queued taps before waiting for another VBlank. Repeats
 * use elapsed VBlank time, including cursor drawing and slow callbacks,
 * rather than counting how often the input routine itself was sampled.
 * At most one held move is emitted per call; missed repeats do not burst. */
uint8_t menu_input_wait(uint8_t show_pending, uint8_t row_pending) BANKED
{
    for (;;) {
        uint8_t pressed, held, move = 0;

        if (ui_pushed_key) {
            uint8_t key = ui_pushed_key;
            ui_pushed_key = 0;
            return key;
        }
        heart_beat();
        pressed = take_pressed();
        held = input_raw & DIR_KEYS;

        if (pressed & J_A) {
            show_idle = 0;
            return K_CR;
        }
        if (pressed & J_B) {
            show_idle = 0;
            return K_ESC;
        }
        if (pressed & J_START) {
            show_idle = 0;
            return K_F1;
        }

        if (held) {
            if (held != repeat_key || (pressed & DIR_KEYS)) {
                repeat_key = held;
                repeat_ticks = 12;
                repeat_frame = input_frame;
            } else if ((uint16_t)(input_frame - repeat_frame) >= repeat_ticks) {
                move = held;
                repeat_frame = input_frame;
                repeat_ticks = 4;
            }
            if (pressed & DIR_KEYS)
                move = pressed & DIR_KEYS;
            show_idle = 0;
        } else {
            repeat_key = 0;
            if (pressed & DIR_KEYS)
                move = pressed & DIR_KEYS;
        }
        if (move) {
            show_idle = 0;
            return direction_key(move);
        }

        if (row_pending)
            return MENU_EVENT_ROW;

        if (show_pending && !input_raw) {
            if (!show_idle) {
                show_idle = 1;
                show_frame = input_frame;
            } else if ((uint16_t)(input_frame - show_frame) >= SHOW_IDLE_FRAMES) {
                show_idle = 0;
                return MENU_EVENT_SHOW;
            }
        } else {
            show_idle = 0;
        }
        if (fb_ui_idle_sync())
            continue;
        vsync();
    }
}
