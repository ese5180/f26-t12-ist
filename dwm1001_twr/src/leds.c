/* Tag LED renderer; see leds.h. One 50 ms k_timer drives all four LEDs, and
 * every rate is a whole multiple of it, so the pairs cannot drift and the
 * all-together UWB_GUIDE_LOST pattern stays in step. The phase restarts
 * whenever the state byte changes.
 */
#include <zephyr/device.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>

#include "leds.h"
#include "uwb_radio.h"

#define TICK_MS 50
/* Axis patterns: full period in ticks, 50% duty. */
#define PERIOD_SLOW 40  /* 2 s    */
#define PERIOD_MED 12   /* 600 ms */
#define PERIOD_FAST 6   /* 300 ms */
/* UWB_GUIDE_LOST: all four together, about 1 Hz but a short pip (100 ms on,
 * 900 ms off) rather than an even blink, and off the axis rates, so it is
 * tellable from any axis pattern even through a single visible LED.
 */
#define PERIOD_LOST 20
#define PIP_LOST 2
#define FLASH_TICKS 2   /* 100 ms */

#define NLED 4
static const struct gpio_dt_spec leds[NLED] = {
	GPIO_DT_SPEC_GET(DT_ALIAS(led0), gpios),
	GPIO_DT_SPEC_GET(DT_ALIAS(led1), gpios),
	GPIO_DT_SPEC_GET(DT_ALIAS(led2), gpios),
	GPIO_DT_SPEC_GET(DT_ALIAS(led3), gpios),
};

static struct k_spinlock lock;
static struct k_timer tick_timer;
static bool ready;
static uint8_t cur;         /* last byte given to leds_set() */
static uint8_t base;        /* what is drawn under (and after) a mark flash */
static uint32_t phase;      /* ticks since the pattern's clean edge */
static uint32_t flash_left; /* ticks of mark flash still to show */

static uint32_t period_of(uint8_t rate)
{
	return rate == 1 ? PERIOD_SLOW : rate == 2 ? PERIOD_MED : PERIOD_FAST;
}

/* Drive the pins for the current phase. Caller holds the lock. The gpio spec
 * carries GPIO_ACTIVE_LOW, so "1" here is lit and 0 is dark.
 */
static void render(void)
{
	for (int i = 0; i < NLED; i++) {
		int on;

		if (flash_left) {
			on = (i == 1);
		} else if (base == UWB_GUIDE_LOST) {
			on = (phase % PERIOD_LOST) < PIP_LOST;
		} else {
			uint8_t rate = (base >> (2 * i)) & 3;

			on = rate && (phase % period_of(rate)) < period_of(rate) / 2;
		}
		(void)gpio_pin_set_dt(&leds[i], on);
	}
}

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
		if (!gpio_is_ready_dt(&leds[i]) ||
		    gpio_pin_configure_dt(&leds[i], GPIO_OUTPUT_INACTIVE) != 0) {
			printk("leds: LED %d unavailable; guidance LEDs disabled\n", i);
			return;
		}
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
