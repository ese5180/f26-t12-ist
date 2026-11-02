/*
 * Copyright (c) 2012-2014 Wind River Systems, Inc.
 * Copyright (c) 2020 Prevas A/S
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/kernel.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/stats/stats.h>
#include <zephyr/app_version.h>

#ifdef CONFIG_MCUMGR_GRP_FS
#include <zephyr/device.h>
#include <zephyr/fs/fs.h>
#include <zephyr/fs/littlefs.h>
#endif
#ifdef CONFIG_MCUMGR_GRP_STAT
#include <zephyr/mgmt/mcumgr/grp/stat_mgmt/stat_mgmt.h>
#endif

#define LOG_LEVEL LOG_LEVEL_DBG
#include <zephyr/logging/log.h>
LOG_MODULE_REGISTER(smp_sample);

#include "common.h"

#define STORAGE_PARTITION_LABEL	storage_partition
#define STORAGE_PARTITION_ID	PARTITION_ID(STORAGE_PARTITION_LABEL)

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

/* Define an example stats group; approximates seconds since boot. */
STATS_SECT_START(smp_svr_stats)
STATS_SECT_ENTRY(ticks)
STATS_SECT_END;

/* Assign a name to the `ticks` stat. */
STATS_NAME_START(smp_svr_stats)
STATS_NAME(smp_svr_stats, ticks)
STATS_NAME_END(smp_svr_stats);

/* Define an instance of the stats group. */
STATS_SECT_DECL(smp_svr_stats) smp_svr_stats;

#ifdef CONFIG_MCUMGR_GRP_FS
FS_LITTLEFS_DECLARE_DEFAULT_CONFIG(cstorage);
static struct fs_mount_t littlefs_mnt = {
	.type = FS_LITTLEFS,
	.fs_data = &cstorage,
	.storage_dev = (void *)STORAGE_PARTITION_ID,
	.mnt_point = "/lfs1"
};
#endif

int main(void)
{
	const struct gpio_dt_spec *led = &leds[APP_VERSION_MINOR % ARRAY_SIZE(leds)];
	int rc = STATS_INIT_AND_REG(smp_svr_stats, STATS_SIZE_32,
				    "smp_svr_stats");

	if (rc < 0) {
		LOG_ERR("Error initializing stats system [%d]", rc);
	}

	/* Register the built-in mcumgr command handlers. */
#ifdef CONFIG_MCUMGR_GRP_FS
	rc = fs_mount(&littlefs_mnt);
	if (rc < 0) {
		LOG_ERR("Error mounting littlefs [%d]", rc);
	}
#endif

	if (!gpio_is_ready_dt(led) ||
	    gpio_pin_configure_dt(led, GPIO_OUTPUT_INACTIVE) < 0) {
		LOG_ERR("LED not available");
		led = NULL;
	}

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
		STATS_INC(smp_svr_stats, ticks);
	}
	return 0;
}
