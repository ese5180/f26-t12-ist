/* Tag LED renderer for the axis pad (CONFIG_TWR_GUIDE).
 *
 * The state byte is the one the hub sends (UWB_RESP_GUIDE, see uwb_radio.h):
 * 2 bits per LED, 0 off / 1 far / 2 medium / 3 near, bits 0-1 led0 (red,
 * downstage), 2-3 led1 (green, upstage), 4-5 led2 (red, stage right), 6-7
 * led3 (blue, stage left). A lit LED pulses slower the closer the tag is:
 * 400 ms far, 1 s medium, 2 s near. With CONFIG_TWR_GUIDE_PWM each pulse
 * fades up and down on the PWM peripheral, up to the brightness setting;
 * without it, it is an even on/off blink at the same periods.
 * UWB_GUIDE_LOST pulses all four together as a short hard pip (100 ms on,
 * once a second), unlike any axis pattern even through one LED;
 * UWB_GUIDE_MARKED gives one 100 ms green flash on entry.
 *
 * Everything runs off one k_timer (the system timer interrupt); none of it
 * touches the radio thread.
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

#ifdef CONFIG_TWR_GUIDE_PWM
/* Peak brightness in percent (1..100; anything else is ignored), for every
 * pattern. Starts at CONFIG_TWR_GUIDE_BRIGHTNESS; not kept across a reboot.
 */
void leds_set_brightness(uint8_t percent);
uint8_t leds_brightness(void);
#endif

#endif
