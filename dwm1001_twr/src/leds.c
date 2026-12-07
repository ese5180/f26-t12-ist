/* Tag LED renderer; see leds.h.
 *
 * One 20 ms k_timer drives all four LEDs. Its expiry function runs in the
 * system timer's interrupt (RTC1), so the pulsing keeps time whatever the
 * radio thread is doing, and the RTC keeps running in System ON sleep, so
 * there is no high-frequency clock to keep on for it. Every period is a
 * whole number of ticks, so the LEDs cannot drift apart, and the phase
 * restarts whenever the state byte changes.
 *
 * With CONFIG_TWR_GUIDE_PWM the LEDs sit on the PWM0 peripheral (one channel
 * each, 1 kHz) and each tick sets a duty cycle: an axis LED fades up and
 * down (a "breathing" pulse) instead of switching, and its peak is the
 * brightness setting. The PWM only runs while some LED is part-way lit; at
 * 0% on every channel the driver stops it. Without PWM the same envelope is
 * thresholded into a plain 50% blink on the GPIOs.
 */
#include <zephyr/device.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>
#ifdef CONFIG_TWR_GUIDE_PWM
#include <zephyr/drivers/pwm.h>
#endif

#include "leds.h"
#include "uwb_radio.h"

#define TICK_MS 20
/* Axis pulses: full period in ticks. The rate code is the distance band the
 * host chose (1 far, 2 medium, 3 near), and the pulse slows as the tag
 * closes in: a hurried flicker far out, a slow breath when nearly there.
 */
#define PERIOD_FAR 20   /* 400 ms */
#define PERIOD_MED 50   /* 1 s    */
#define PERIOD_NEAR 100 /* 2 s    */
/* UWB_GUIDE_LOST: all four together, a hard 100 ms pip once a second at the
 * peak brightness. No fade and mostly dark, so it is tellable from any axis
 * pattern even through a single visible LED.
 */
#define PERIOD_LOST 50
#define PIP_LOST 5
#define FLASH_TICKS 5 /* UWB_GUIDE_MARKED: 100 ms of green */

#define LEVEL_FULL 1000U /* render() levels are per mille */
#define NLED 4

#ifdef CONFIG_TWR_GUIDE_PWM
static const struct pwm_dt_spec leds[NLED] = {
	PWM_DT_SPEC_GET(DT_ALIAS(pwm_led0)),
	PWM_DT_SPEC_GET(DT_ALIAS(pwm_led1)),
	PWM_DT_SPEC_GET(DT_ALIAS(pwm_led2)),
	PWM_DT_SPEC_GET(DT_ALIAS(pwm_led3)),
};
static uint8_t brightness = CONFIG_TWR_GUIDE_BRIGHTNESS; /* percent at the peak */
#else
static const struct gpio_dt_spec leds[NLED] = {
	GPIO_DT_SPEC_GET(DT_ALIAS(led0), gpios),
	GPIO_DT_SPEC_GET(DT_ALIAS(led1), gpios),
	GPIO_DT_SPEC_GET(DT_ALIAS(led2), gpios),
	GPIO_DT_SPEC_GET(DT_ALIAS(led3), gpios),
};
#endif

/* Everything below is shared between the timer interrupt and the callers'
 * threads; the spinlock (an interrupt lock on this single-core chip) also
 * keeps the PWM driver, which is not re-entrant, to one caller at a time.
 */
static struct k_spinlock lock;
static struct k_timer tick_timer;
static bool ready;
static uint8_t cur;         /* last byte given to leds_set() */
static uint8_t base;        /* what is drawn under (and after) a mark flash */
static uint32_t phase;      /* ticks since the pattern's clean edge */
static uint32_t flash_left; /* ticks of mark flash still to show */
static uint32_t shown[NLED]; /* output last written per LED, to skip repeats */

static uint32_t period_of(uint8_t rate)
{
	return rate == 1 ? PERIOD_FAR : rate == 2 ? PERIOD_MED : PERIOD_NEAR;
}

/* Triangle 0 -> LEVEL_FULL -> 0 over one period, starting dark. */
static uint32_t pulse_level(uint32_t period)
{
	uint32_t x = phase % period;
	uint32_t half = period / 2;

	return x < half ? x * LEVEL_FULL / half : (period - x) * LEVEL_FULL / (period - half);
}

/* Drive one LED at a level (0..LEVEL_FULL). Caller holds the lock. */
static void led_write(int i, uint32_t level)
{
#ifdef CONFIG_TWR_GUIDE_PWM
	/* Squared, because the eye is far more sensitive at the dark end: a
	 * linear duty ramp looks like it jumps on and then sits bright.
	 */
	uint64_t duty = (uint64_t)level * level * brightness; /* of 1e6 * 100 */
	uint32_t out = (uint32_t)((uint64_t)leds[i].period * duty / (100ULL * LEVEL_FULL * LEVEL_FULL));

	if (out != shown[i]) {
		shown[i] = out;
		/* The spec carries PWM_POLARITY_INVERTED for the active-low LEDs,
		 * so the pulse width here is the time lit.
		 */
		(void)pwm_set_pulse_dt(&leds[i], out);
	}
#else
	uint32_t out = level >= LEVEL_FULL / 2; /* a 50% blink from the same envelope */

	if (out != shown[i]) {
		shown[i] = out;
		/* The spec carries GPIO_ACTIVE_LOW, so 1 is lit. */
		(void)gpio_pin_set_dt(&leds[i], (int)out);
	}
#endif
}

/* Drive every LED for the current phase. Caller holds the lock. */
static void render(void)
{
	for (int i = 0; i < NLED; i++) {
		uint32_t level;

		if (flash_left) {
			level = (i == 1) ? LEVEL_FULL : 0;
		} else if (base == UWB_GUIDE_LOST) {
			level = (phase % PERIOD_LOST) < PIP_LOST ? LEVEL_FULL : 0;
		} else {
			uint8_t rate = (base >> (2 * i)) & 3;

			level = rate ? pulse_level(period_of(rate)) : 0;
		}
		led_write(i, level);
	}
}

/* The timer interrupt: one tick of every pattern. */
static void tick(struct k_timer *t)
{
	k_spinlock_key_t key = k_spin_lock(&lock);

	phase++;
	if (flash_left && --flash_left == 0) {
		phase = 0; /* the previous state resumes on a clean edge */
	}
	render();
	if (!flash_left && base == 0) {
		k_timer_stop(t);
	}
	k_spin_unlock(&lock, key);
}

void leds_init(void)
{
	k_timer_init(&tick_timer, tick, NULL);
	for (int i = 0; i < NLED; i++) {
#ifdef CONFIG_TWR_GUIDE_PWM
		if (!pwm_is_ready_dt(&leds[i]) || pwm_set_pulse_dt(&leds[i], 0) != 0) {
#else
		if (!gpio_is_ready_dt(&leds[i]) ||
		    gpio_pin_configure_dt(&leds[i], GPIO_OUTPUT_INACTIVE) != 0) {
#endif
			printk("leds: LED %d unavailable; guidance LEDs disabled\n", i);
			return;
		}
		shown[i] = 0;
	}
	ready = true;
}

void leds_set(uint8_t state)
{
	if (!ready) {
		return;
	}
	k_spinlock_key_t key = k_spin_lock(&lock);

	if (state != cur) {
		cur = state;
		phase = 0;
		if (state == UWB_GUIDE_MARKED) {
			flash_left = FLASH_TICKS; /* base keeps its previous value */
		} else {
			base = state;
			flash_left = 0;
		}
		render();
		if (flash_left || base != 0) {
			k_timer_start(&tick_timer, K_MSEC(TICK_MS), K_MSEC(TICK_MS));
		} else {
			k_timer_stop(&tick_timer);
		}
	}
	k_spin_unlock(&lock, key);
}

void leds_off(void)
{
	if (!ready) {
		return;
	}
	k_spinlock_key_t key = k_spin_lock(&lock);

	k_timer_stop(&tick_timer);
	cur = 0;
	base = 0;
	phase = 0;
	flash_left = 0;
	render();
	k_spin_unlock(&lock, key);
}

#ifdef CONFIG_TWR_GUIDE_PWM
void leds_set_brightness(uint8_t percent)
{
	if (percent < 1 || percent > 100) {
		return;
	}
	k_spinlock_key_t key = k_spin_lock(&lock);

	brightness = percent;
	if (ready) {
		render(); /* a steady pattern shows it now, not at the next change */
	}
	k_spin_unlock(&lock, key);
}

uint8_t leds_brightness(void)
{
	return brightness;
}
#endif
