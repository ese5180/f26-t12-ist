/* SPDX-License-Identifier: Apache-2.0 */

#include <errno.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>

#include <zephyr/app_version.h>
#include <zephyr/drivers/hwinfo.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/atomic.h>
#ifdef CONFIG_SHELL
#include <zephyr/shell/shell.h>
#endif

#include "memfault/core/platform/device_info.h"
#include "memfault/metrics/metrics.h"

#include "fleet_management.h"

#define DEVICE_ID_MAX_BYTES 16

static atomic_t power_source = ATOMIC_INIT(FLEET_POWER_UNKNOWN);
static atomic_t tracking_active;
static atomic_t last_range_mm;
static atomic_t last_range_valid;

static char device_serial[(DEVICE_ID_MAX_BYTES * 2) + 1];

static const char *fleet_device_serial(void)
{
	static bool initialized;
	uint8_t id[DEVICE_ID_MAX_BYTES];
	int id_len;

	if (initialized) {
		return device_serial;
	}

	id_len = hwinfo_get_device_id(id, sizeof(id));
	if (id_len <= 0) {
		(void)snprintf(device_serial, sizeof(device_serial), "unknown-device");
	} else {
		size_t offset = 0;

		for (int i = 0; i < id_len && offset + 2 < sizeof(device_serial); i++) {
			offset += (size_t)snprintf(&device_serial[offset],
						  sizeof(device_serial) - offset,
						  "%02x", id[i]);
		}
	}

	initialized = true;
	return device_serial;
}

void memfault_platform_get_device_info(sMemfaultDeviceInfo *info)
{
	*info = (sMemfaultDeviceInfo) {
		.device_serial = fleet_device_serial(),
		.software_type = FLEET_SOFTWARE_TYPE,
		.software_version = APP_VERSION_STRING,
		.hardware_version = "dwm1001c-rev1",
	};
}

void fleet_set_power_source(enum fleet_power_source source)
{
	atomic_set(&power_source, (atomic_val_t)source);
}

void fleet_set_tracking_active(bool active)
{
	atomic_set(&tracking_active, active ? 1 : 0);
}

void fleet_record_uwb_range_mm(int32_t range_mm)
{
	atomic_set(&last_range_mm, (atomic_val_t)range_mm);
	atomic_set(&last_range_valid, 1);
	(void)MEMFAULT_METRIC_ADD(uwb_range_samples, 1);
}

void fleet_record_uwb_failure(void)
{
	(void)MEMFAULT_METRIC_ADD(uwb_range_failures, 1);
}

/* Memfault calls this just before serializing every heartbeat. Values set here
 * are therefore present even in intervals with no UWB measurements.
 */
void memfault_metrics_heartbeat_collect_data(void)
{
	uint32_t count;

	(void)MEMFAULT_METRIC_SET_UNSIGNED(power_source,
		(uint32_t)atomic_get(&power_source));
	(void)MEMFAULT_METRIC_SET_UNSIGNED(tracking_active,
		(uint32_t)atomic_get(&tracking_active));

	/* Report zero rather than "no data" for intervals without exchanges. */
	if (memfault_metrics_heartbeat_read_unsigned(
		    MEMFAULT_METRICS_KEY(uwb_range_samples), &count) != 0) {
		(void)MEMFAULT_METRIC_SET_UNSIGNED(uwb_range_samples, 0);
	}
	if (memfault_metrics_heartbeat_read_unsigned(
		    MEMFAULT_METRICS_KEY(uwb_range_failures), &count) != 0) {
		(void)MEMFAULT_METRIC_SET_UNSIGNED(uwb_range_failures, 0);
	}

	if (atomic_get(&last_range_valid) != 0) {
		(void)MEMFAULT_METRIC_SET_SIGNED(last_uwb_range_mm,
			(int32_t)atomic_get(&last_range_mm));
	}
}

#ifdef CONFIG_SHELL
static int cmd_fleet_sample(const struct shell *sh, size_t argc, char **argv)
{
	char *end;
	long range_mm;

	if (argc != 2) {
		shell_error(sh, "usage: fleet_sample <range-mm>");
		return -EINVAL;
	}

	range_mm = strtol(argv[1], &end, 10);
	if (*end != '\0' || range_mm < INT32_MIN || range_mm > INT32_MAX) {
		shell_error(sh, "range must be a signed 32-bit millimeter value");
		return -EINVAL;
	}

	fleet_set_tracking_active(true);
	fleet_record_uwb_range_mm((int32_t)range_mm);
	shell_print(sh, "recorded UWB range sample: %ld mm", range_mm);
	return 0;
}

SHELL_CMD_REGISTER(fleet_sample, NULL,
		   "Record a checkoff UWB range sample for the next heartbeat",
		   cmd_fleet_sample);

static int cmd_fleet_info(const struct shell *sh, size_t argc, char **argv)
{
	sMemfaultDeviceInfo info;

	ARG_UNUSED(argc);
	ARG_UNUSED(argv);
	memfault_platform_get_device_info(&info);
	shell_print(sh, "device: %s", info.device_serial);
	shell_print(sh, "software: %s %s", info.software_type, info.software_version);
	shell_print(sh, "hardware: %s", info.hardware_version);
	return 0;
}

SHELL_CMD_REGISTER(fleet_info, NULL, "Print Memfault fleet identity", cmd_fleet_info);

static int cmd_fleet_heartbeat(const struct shell *sh, size_t argc, char **argv)
{
	ARG_UNUSED(argc);
	ARG_UNUSED(argv);
	memfault_metrics_heartbeat_debug_trigger();
	shell_print(sh, "captured Memfault heartbeat");
	return 0;
}

SHELL_CMD_REGISTER(fleet_heartbeat, NULL,
		   "Capture an immediate Memfault heartbeat",
		   cmd_fleet_heartbeat);

static int cmd_fleet_crash(const struct shell *sh, size_t argc, char **argv)
{
	ARG_UNUSED(argc);
	ARG_UNUSED(argv);
	shell_warn(sh, "triggering an intentional fatal error for coredump checkoff");
	k_msleep(100);
	k_oops();
	return 0;
}

SHELL_CMD_REGISTER(fleet_crash, NULL,
		   "Trigger an intentional Memfault coredump",
		   cmd_fleet_crash);
#endif
