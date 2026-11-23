/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Tag mark button: raw GPIO interrupt on the sw0 node plus a delayable
 * debounce work item (see mark_button.h). The interrupt only masks itself
 * and schedules the work; the system work queue does the rest, so nothing
 * here touches the radio thread.
 */
#include <zephyr/device.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/printk.h>
#include "mark_button.h"

#if !DT_NODE_HAS_STATUS(DT_ALIAS(sw0), okay)
#error "CONFIG_TWR_GUIDE_MARK_BUTTON needs an enabled 'sw0' devicetree alias"
#endif

#define DEBOUNCE_MS 30

static const struct gpio_dt_spec btn = GPIO_DT_SPEC_GET(DT_ALIAS(sw0), gpios);
static struct gpio_callback btn_cb;
static struct k_work_delayable btn_work;
static bool held; /* work item only: a press was latched, waiting for release */

/* Uptime in ms of the latched press; 0 = none. Set by the work item, read
 * and cleared by the radio thread.
 */
static atomic_t press_ms;

static uint32_t now_token(void)
{
	uint32_t t = k_uptime_get_32();

	return t ? t : 1;
}

static void btn_isr(const struct device *port, struct gpio_callback *cb, uint32_t pins)
{
	/* Mask until the debounce is over; bounces must not re-enter. */
	(void)gpio_pin_interrupt_configure_dt(&btn, GPIO_INT_DISABLE);
	k_work_schedule(&btn_work, K_MSEC(DEBOUNCE_MS));
}

static void btn_work_fn(struct k_work *work)
{
	int v = gpio_pin_get_dt(&btn); /* 1 = pressed (active low handled by the flag) */

	if (!held) {
		if (v > 0) {
			atomic_set(&press_ms, (atomic_val_t)now_token());
			held = true;
			k_work_schedule(&btn_work, K_MSEC(DEBOUNCE_MS));
			return;
		}
	} else if (v > 0) {
		/* Still down: a long press is one press. */
		k_work_schedule(&btn_work, K_MSEC(DEBOUNCE_MS));
		return;
	} else {
		held = false;
	}
	(void)gpio_pin_interrupt_configure_dt(&btn, GPIO_INT_EDGE_TO_ACTIVE);
}

void mark_init(void)
{
	if (!gpio_is_ready_dt(&btn) || gpio_pin_configure_dt(&btn, GPIO_INPUT) != 0) {
		printk("@X mark button missing\n");
		return;
	}
	k_work_init_delayable(&btn_work, btn_work_fn);
	gpio_init_callback(&btn_cb, btn_isr, BIT(btn.pin));
	if (gpio_add_callback(btn.port, &btn_cb) != 0 ||
	    gpio_pin_interrupt_configure_dt(&btn, GPIO_INT_EDGE_TO_ACTIVE) != 0) {
		printk("@X mark button missing\n");
	}
}

uint32_t mark_peek(void)
{
	uint32_t t = (uint32_t)atomic_get(&press_ms);

	if (t != 0 && (uint32_t)(k_uptime_get_32() - t) >= MARK_LATCH_MS) {
		(void)atomic_cas(&press_ms, (atomic_val_t)t, 0);
		return 0;
	}
	return t;
}

void mark_consume(uint32_t token)
{
	if (token != 0) {
		(void)atomic_cas(&press_ms, (atomic_val_t)token, 0);
	}
}

void mark_clear(void)
{
	atomic_set(&press_ms, 0);
}

bool mark_take(void)
{
	uint32_t t = mark_peek();

	if (t == 0) {
		return false;
	}
	return atomic_cas(&press_ms, (atomic_val_t)t, 0);
}
