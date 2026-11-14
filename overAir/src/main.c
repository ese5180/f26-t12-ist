/*
 * Copyright (c) 2012-2014 Wind River Systems, Inc.
 * Copyright (c) 2020 Prevas A/S
 *
 * SPDX-License-Identifier: Apache-2.0
 */
/*
 * overAir: the small app flashed by cable together with MCUboot. It starts
 * the fleet layer (Bluetooth SMP for OTA, Memfault, MDS diagnostics relay)
 * and blinks the LED chosen by its version, so the next image can arrive
 * over the air and a successful update is visible without a serial port.
 */

#include <zephyr/kernel.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/app_version.h>

#include <zephyr/logging/log.h>
LOG_MODULE_REGISTER(overair);

#include "fleet_management.h"

/* The minor version picks which DWM1001-DEV LED blinks:
 * 1.0.0 -> LED1 red (P0.14), 1.1.0 -> LED2 green (P0.30),
 * 1.2.0 -> LED3 red (P0.22), 1.3.0 -> LED4 blue (P0.31).
 */
static const struct gpio_dt_spec leds[] = {
	GPIO_DT_SPEC_GET(DT_ALIAS(led0), gpios),
	GPIO_DT_SPEC_GET(DT_ALIAS(led1), gpios),
	GPIO_DT_SPEC_GET(DT_ALIAS(led2), gpios),
	GPIO_DT_SPEC_GET(DT_ALIAS(led3), gpios),
};

#ifdef FLEET_ENABLED
#define OVERAIR_SOFTWARE_TYPE FLEET_SOFTWARE_TYPE
#else
#define OVERAIR_SOFTWARE_TYPE "none (built with -DFLEET=OFF)"
#endif

int main(void)
{
	const struct gpio_dt_spec *led = &leds[APP_VERSION_MINOR % ARRAY_SIZE(leds)];

	/* Bring up OTA first, before anything that might fail, so the board
	 * always stays updatable over Bluetooth.
	 */
	fleet_set_power_source(FLEET_POWER_EXTERNAL);
	fleet_set_tracking_active(false);
	fleet_bt_start();

	if (!gpio_is_ready_dt(led) ||
	    gpio_pin_configure_dt(led, GPIO_OUTPUT_INACTIVE) < 0) {
		LOG_ERR("LED not available");
		led = NULL;
	}

	/* printk is used rather than LOG_INF because the fleet layer limits
	 * logging to warnings to save flash. __TIME__ makes every compile a
	 * new binary, which is convenient when testing firmware upgrade.
	 */
	printk("*** overAir firmware v" APP_VERSION_STRING " (LED%d), built "
	       __DATE__ " " __TIME__ " ***\n",
	       (int)(APP_VERSION_MINOR % ARRAY_SIZE(leds)) + 1);
	printk("software type: " OVERAIR_SOFTWARE_TYPE "\n");

	/* The system work queue handles all incoming mcumgr requests. Let the
	 * main thread blink the version LED while the mcumgr server runs.
	 */
	while (1) {
		if (led != NULL) {
			gpio_pin_toggle_dt(led);
		}
		k_sleep(K_MSEC(500));
		if (led != NULL) {
			gpio_pin_toggle_dt(led);
		}
		k_sleep(K_MSEC(500));
	}
	return 0;
}
