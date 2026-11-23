/* Tag LED renderer for the axis pad (CONFIG_TWR_GUIDE).
 *
 * The state byte is the one the hub sends (UWB_RESP_GUIDE, see uwb_radio.h):
 * 2 bits per LED, 0 off / 1 slow / 2 medium / 3 fast, bits 0-1 led0 (red,
 * downstage), 2-3 led1 (green, upstage), 4-5 led2 (red, stage right), 6-7
 * led3 (blue, stage left). Axis rates are 2 s / 600 ms / 300 ms even blinks.
 * UWB_GUIDE_LOST pulses all four together as a short pip (100 ms on, once a
 * second), unlike any axis pattern even through one LED;
 * UWB_GUIDE_MARKED gives one 100 ms green flash on entry.
 *
 * Everything runs off one k_timer; none of it touches the radio thread.
 */
#ifndef LEDS_H
#define LEDS_H

#include <stdint.h>

/* Claim the four LEDs, all dark. Call once at boot. */
void leds_init(void);

/* Render a state byte. A changed byte restarts the pattern on a clean edge;
 * the same byte again changes nothing (so a repeated UWB_GUIDE_MARKED does
 * not flash twice). Safe from any thread.
 */
void leds_set(uint8_t state);

/* All four LEDs dark and the timer stopped; the next leds_set() of any byte,
 * even the one shown before, starts afresh.
 */
void leds_off(void);

#endif
