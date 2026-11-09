/*
 * Copyright (c) 2012-2014 Wind River Systems, Inc.
 * Copyright (c) 2020 Prevas A/S
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/kernel.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/app_version.h>

#define LOG_LEVEL LOG_LEVEL_DBG
#include <zephyr/logging/log.h>
LOG_MODULE_REGISTER(smp_sample);

#include "common.h"
#include "fleet_management.h"

/* The minor version picks which of the four DK LEDs blinks, so a
 * successful update is visible without a serial terminal:
 * 1.0.0 -> LED1, 1.1.0 -> LED2, 1.2.0 -> LED3, 1.3.0 -> LED4.
 */
static const struct gpio_dt_spec leds[] = {
	GPIO_DT_SPEC_GET(DT_ALIAS(led0), gpios),
	GPIO_DT_SPEC_GET(DT_ALIAS(led1), gpios),
	GPIO_DT_SPEC_GET(DT_ALIAS(led2), gpios),
	GPIO_DT_SPEC_GET(DT_ALIAS(led3), gpios),
};

int main(void)
{
	const struct gpio_dt_spec *led = &leds[APP_VERSION_MINOR % ARRAY_SIZE(leds)];

	if (!gpio_is_ready_dt(led) ||
	    gpio_pin_configure_dt(led, GPIO_OUTPUT_INACTIVE) < 0) {
		LOG_ERR("LED not available");
		led = NULL;
	}

	/* The demo board is USB powered. Product firmware can switch this to
	 * battery power when its power-source detector says external power is
	 * absent.
	 */
	fleet_set_power_source(FLEET_POWER_EXTERNAL);
	fleet_set_tracking_active(false);

#ifdef CONFIG_MCUMGR_TRANSPORT_BT
	start_smp_bluetooth_adverts();
#endif

	/* printk is used rather than LOG_INF because the nRF52832 board
	 * config limits logging to warnings to save flash. Using __TIME__
	 * ensures that a new binary is built on every compile, which is
	 * convenient when testing firmware upgrade.
	 */
	printk("*** overAir firmware v" APP_VERSION_STRING " (LED%d), built "
	       __DATE__ " " __TIME__ " ***\n",
	       (int)(APP_VERSION_MINOR % ARRAY_SIZE(leds)) + 1);

	/* The system work queue handles all incoming mcumgr requests.  Let the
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
