/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Tag mark button (see mark_button.h): the board's gpio-keys node (sw0)
 * through Zephyr's input subsystem. The gpio-keys driver debounces
 * (debounce-interval-ms, 30 ms by default) and reports one event per press
 * with value 1, however long the button is held. The callback runs in the
 * input thread, never in the radio thread, and only stores a timestamp.
 */
#include <zephyr/device.h>
#include <zephyr/input/input.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/atomic.h>
#include "mark_button.h"

#if !DT_NODE_HAS_STATUS(DT_ALIAS(sw0), okay)
#error "CONFIG_TWR_GUIDE_MARK_BUTTON needs an enabled 'sw0' devicetree alias"
#endif

#define BTN_KEYS DT_PARENT(DT_ALIAS(sw0))

/* Uptime in ms of the latched press; 0 = none. Set by the input callback,
 * read and cleared by the radio thread.
 */
static atomic_t press_ms;

static void btn_event(struct input_event *evt, void *user_data)
{
	if (evt->code == DT_PROP(DT_ALIAS(sw0), zephyr_code) && evt->value != 0) {
		uint32_t t = k_uptime_get_32();

		atomic_set(&press_ms, (atomic_val_t)(t ? t : 1));
	}
}
INPUT_CALLBACK_DEFINE(DEVICE_DT_GET(BTN_KEYS), btn_event, NULL);

void mark_init(void)
{
	/* gpio-keys configures the pin and interrupt itself at boot. */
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

	return t != 0 && atomic_cas(&press_ms, (atomic_val_t)t, 0);
}
