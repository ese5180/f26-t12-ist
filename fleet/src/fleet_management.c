/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Fleet identity and product metrics.
 *
 * Supplies Memfault with the device identity (serial, software type and
 * version), keeps the latest product values in RAM so any thread can set
 * them, and copies them into each heartbeat. Each value is one aligned word
 * or smaller, which the single-core nRF52832 reads and writes in one
 * instruction, so `volatile` is enough for cross-thread use. The position is
 * three words, so it is written and read with interrupts locked, which on a
 * single core keeps a heartbeat from mixing two positions. Also registers
 * the `fleet_*` shell commands used for the in-class checkoff.
 */

#include <errno.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>

#include <zephyr/app_version.h>
#include <zephyr/drivers/hwinfo.h>
#include <zephyr/kernel.h>
#ifdef CONFIG_SHELL
#include <zephyr/shell/shell.h>
#endif

#include "memfault/core/platform/device_info.h"
#include "memfault/metrics/metrics.h"

#include "fleet_management.h"

#define DEVICE_ID_MAX_BYTES 16

/* Latest values, written by the application and read at heartbeat time. */
static volatile uint8_t power_source = FLEET_POWER_UNKNOWN;
static volatile bool tracking_active;
static volatile int32_t last_range_mm;
static volatile bool last_range_valid;
static volatile int32_t pos_mm[3];
static volatile bool pos_valid;
static volatile bool moving;

static char device_serial[(DEVICE_ID_MAX_BYTES * 2) + 1];

/* Return the device serial: the chip's factory hardware ID as lowercase hex.
 * Built once on first use and cached. The UWB firmware prints the same bytes
 * as the board's hardware ID, so cloud records and calibration files match.
 */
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

/* Memfault SDK hook: fill in the identity attached to every upload. The
 * software type comes from the application's CMakeLists.txt, so each role
 * (hub, anchor, tag) gets its own release track in nRF Cloud.
 */
void memfault_platform_get_device_info(sMemfaultDeviceInfo *info)
{
	*info = (sMemfaultDeviceInfo) {
		.device_serial = fleet_device_serial(),
		.software_type = FLEET_SOFTWARE_TYPE,
		.software_version = APP_VERSION_STRING,
		.hardware_version = "dwm1001c-rev1",
	};
}

/* Remember the power status for the next heartbeat. */
void fleet_set_power_source(enum fleet_power_source source)
{
	power_source = (uint8_t)source;
}

/* Remember whether the board is currently ranging/being tracked. */
void fleet_set_tracking_active(bool active)
{
	tracking_active = active;
}

/* Count a valid range and keep it as the last range for the next heartbeat. */
void fleet_record_uwb_range_mm(int32_t range_mm)
{
	last_range_mm = range_mm;
	last_range_valid = true;
	(void)MEMFAULT_METRIC_ADD(uwb_range_samples, 1);
}

/* Count a failed UWB exchange. */
void fleet_record_uwb_failure(void)
{
	(void)MEMFAULT_METRIC_ADD(uwb_range_failures, 1);
}

/* Motion state of a tag (dwm1001_twr motion.c). */
void fleet_set_moving(bool now_moving)
{
	moving = now_moving;
}

/* Count one accelerometer interrupt. */
void fleet_record_motion_event(void)
{
	(void)MEMFAULT_METRIC_ADD(motion_events, 1);
}

/* Remember the board position (hub frame, millimetres) and mark it valid. */
void fleet_set_position_mm(int32_t x_mm, int32_t y_mm, int32_t z_mm)
{
	unsigned int key = irq_lock();

	pos_mm[0] = x_mm;
	pos_mm[1] = y_mm;
	pos_mm[2] = z_mm;
	pos_valid = true;
	irq_unlock(key);
}

/* Mark the position unknown so stale coordinates are not uploaded. */
void fleet_clear_position(void)
{
	pos_valid = false;
}

/* Serialize a heartbeat right now (the same action as `fleet_heartbeat`). */
void fleet_capture_heartbeat(void)
{
	memfault_metrics_heartbeat_debug_trigger();
}

/* Memfault SDK hook, called just before every heartbeat is serialized. Copies
 * the latest product values into the heartbeat, so they are present even in
 * intervals with no UWB activity. Coordinates are only written while the
 * position is valid; `uwb_pos_valid` says which case a heartbeat is.
 */
void memfault_metrics_heartbeat_collect_data(void)
{
	struct fleet_uwb_cal cal;
	uint32_t count;
	int32_t pos[3];
	bool have_pos;
	unsigned int key = irq_lock();

	have_pos = pos_valid;
	pos[0] = pos_mm[0];
	pos[1] = pos_mm[1];
	pos[2] = pos_mm[2];
	irq_unlock(key);

	(void)MEMFAULT_METRIC_SET_UNSIGNED(power_source, power_source);
	(void)MEMFAULT_METRIC_SET_UNSIGNED(tracking_active, tracking_active);

	/* Report zero rather than "no data" for intervals without exchanges. */
	if (memfault_metrics_heartbeat_read_unsigned(
		    MEMFAULT_METRICS_KEY(uwb_range_samples), &count) != 0) {
		(void)MEMFAULT_METRIC_SET_UNSIGNED(uwb_range_samples, 0);
	}
	if (memfault_metrics_heartbeat_read_unsigned(
		    MEMFAULT_METRICS_KEY(uwb_range_failures), &count) != 0) {
		(void)MEMFAULT_METRIC_SET_UNSIGNED(uwb_range_failures, 0);
	}
	if (memfault_metrics_heartbeat_read_unsigned(
		    MEMFAULT_METRICS_KEY(motion_events), &count) != 0) {
		(void)MEMFAULT_METRIC_SET_UNSIGNED(motion_events, 0);
	}
	(void)MEMFAULT_METRIC_SET_UNSIGNED(uwb_moving, moving);

	if (last_range_valid) {
		(void)MEMFAULT_METRIC_SET_SIGNED(last_uwb_range_mm, last_range_mm);
	}

	(void)MEMFAULT_METRIC_SET_UNSIGNED(uwb_pos_valid, have_pos);
	if (have_pos) {
		(void)MEMFAULT_METRIC_SET_SIGNED(uwb_pos_x_mm, pos[0]);
		(void)MEMFAULT_METRIC_SET_SIGNED(uwb_pos_y_mm, pos[1]);
		(void)MEMFAULT_METRIC_SET_SIGNED(uwb_pos_z_mm, pos[2]);
	}

	/* 0 means "running on the nominal antenna delay". */
	if (fleet_cal_get(&cal) != 0) {
		cal.ant_delay = 0;
		cal.cal_id = 0;
	}
	(void)MEMFAULT_METRIC_SET_UNSIGNED(uwb_ant_delay, cal.ant_delay);
	(void)MEMFAULT_METRIC_SET_UNSIGNED(uwb_cal_id, cal.cal_id);
}

#ifdef CONFIG_SHELL
/* Shell `fleet_sample <mm>`: record a fake range so the checkoff can show
 * product metrics without a second board.
 */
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

/* Shell `fleet_info`: print the identity this board reports to nRF Cloud. */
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

/* Shell `fleet_heartbeat`: capture a heartbeat now instead of waiting. */
static int cmd_fleet_heartbeat(const struct shell *sh, size_t argc, char **argv)
{
	ARG_UNUSED(argc);
	ARG_UNUSED(argv);
	fleet_capture_heartbeat();
	shell_print(sh, "captured Memfault heartbeat");
	return 0;
}

SHELL_CMD_REGISTER(fleet_heartbeat, NULL,
		   "Capture an immediate Memfault heartbeat",
		   cmd_fleet_heartbeat);

/* Shell `fleet_crash`: fault on purpose to demonstrate coredump collection. */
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
