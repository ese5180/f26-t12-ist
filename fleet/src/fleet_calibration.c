/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Per-board UWB calibration in Zephyr settings (NVS, settings partition).
 *
 * Keys:
 *   cal/ant_dly  uint16 little-endian, per-direction antenna delay
 *   cal/id       uint32 little-endian, calibration session identifier
 *   cal/pos      3 x int32 little-endian, board position x/y/z in millimetres
 *                in the hub anchor's frame (fixed boards only)
 *
 * The values live in RAM and are mirrored to flash. Each RAM value is a
 * single aligned word or smaller, which the single-core nRF52832 reads and
 * writes in one instruction, so `volatile` is enough for cross-thread use.
 *
 * Over BLE the MCUmgr settings group writes a key into RAM ("write"), and
 * "save" persists it through the export handler below; "commit" or the save
 * marks the value as changed so the ranging thread reprograms the radio.
 */
#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/settings/settings.h>
#include <zephyr/storage/flash_map.h>
#include <zephyr/sys/byteorder.h>
#ifdef CONFIG_SHELL
#include <zephyr/shell/shell.h>
#endif
#include <zephyr/logging/log.h>

#include "fleet_management.h"

LOG_MODULE_REGISTER(fleet_cal, LOG_LEVEL_WRN);

#define POS_LEN 12 /* three little-endian int32 */

static volatile uint16_t ant_delay; /* 0 = not calibrated */
static volatile uint32_t cal_id;
static volatile int32_t pos_mm[3];
static volatile bool pos_stored; /* pos_mm holds a stored position */
static volatile bool changed;
static int init_rc = -EAGAIN;

/* Return true if v is a plausible per-direction antenna delay. */
static bool delay_valid(uint32_t v)
{
	return v >= FLEET_CAL_ANT_DELAY_MIN && v <= FLEET_CAL_ANT_DELAY_MAX;
}

/* Settings "set" handler for the cal/ subtree. Called once per stored key
 * while loading at boot, and for every BLE settings write. Validates the
 * length and value, then updates the RAM copy.
 */
static int cal_set(const char *name, size_t len, settings_read_cb read_cb, void *cb_arg)
{
	const char *next;
	uint8_t buf[POS_LEN];

	if (settings_name_steq(name, "ant_dly", &next) && !next) {
		if (len != 2 || read_cb(cb_arg, buf, 2) != 2) {
			return -EINVAL;
		}
		uint16_t v = sys_get_le16(buf);
		if (!delay_valid(v)) {
			LOG_WRN("rejected antenna delay %u", v);
			return -EINVAL;
		}
		ant_delay = v;
		return 0;
	}
	if (settings_name_steq(name, "id", &next) && !next) {
		if (len != 4 || read_cb(cb_arg, buf, 4) != 4) {
			return -EINVAL;
		}
		cal_id = sys_get_le32(buf);
		return 0;
	}
	if (settings_name_steq(name, "pos", &next) && !next) {
		if (len != POS_LEN || read_cb(cb_arg, buf, POS_LEN) != POS_LEN) {
			return -EINVAL;
		}
		for (int i = 0; i < 3; i++) {
			pos_mm[i] = (int32_t)sys_get_le32(buf + 4 * i);
		}
		pos_stored = true;
		return 0;
	}
	return -ENOENT;
}

/* Settings "commit" handler: values written over BLE are complete, so flag
 * the change for the radio thread.
 */
static int cal_commit(void)
{
	changed = true;
	return 0;
}

/* Settings "export" handler: write the RAM copy to flash. Runs for a BLE
 * "save"; keys without a valid value are skipped.
 */
static int cal_export(int (*export_func)(const char *name, const void *val, size_t len))
{
	uint32_t v = ant_delay;
	uint8_t buf[POS_LEN];
	int rc = 0;

	if (delay_valid(v)) {
		sys_put_le16((uint16_t)v, buf);
		rc = export_func("cal/ant_dly", buf, 2);
		if (rc == 0) {
			sys_put_le32(cal_id, buf);
			rc = export_func("cal/id", buf, 4);
		}
	}
	if (rc == 0 && pos_stored) {
		for (int i = 0; i < 3; i++) {
			sys_put_le32(pos_mm[i], buf + 4 * i);
		}
		rc = export_func("cal/pos", buf, POS_LEN);
	}
	/* A BLE "save" goes through here; let the radio thread pick it up. */
	changed = true;
	return rc;
}

SETTINGS_STATIC_HANDLER_DEFINE(fleet_cal, "cal", NULL, cal_set, cal_commit, cal_export);

/* Boot hook (SYS_INIT, before main): mount the settings partition and load
 * the stored calibration. A settings area that was never formatted (e.g. old
 * MCUboot scratch contents) is erased once and mounted again.
 */
static int fleet_cal_init(void)
{
	init_rc = settings_subsys_init();
	if (init_rc) {
		const struct flash_area *fa;
		LOG_WRN("settings mount failed (%d); erasing settings partition", init_rc);
		if (flash_area_open(PARTITION_ID(settings_partition), &fa) == 0) {
			(void)flash_area_erase(fa, 0, fa->fa_size);
			flash_area_close(fa);
			init_rc = settings_subsys_init();
		}
	}
	if (init_rc == 0) {
		init_rc = settings_load_subtree("cal");
	}
	if (init_rc) {
		LOG_ERR("calibration storage unavailable: %d", init_rc);
	}
	changed = false;
	return 0;
}

SYS_INIT(fleet_cal_init, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);

/* Copy the stored antenna-delay calibration to *cal; -ENOENT without one. */
int fleet_cal_get(struct fleet_uwb_cal *cal)
{
	uint32_t v = ant_delay;

	if (!delay_valid(v)) {
		return -ENOENT;
	}
	cal->ant_delay = (uint16_t)v;
	cal->cal_id = cal_id;
	return 0;
}

/* Validate and persist an antenna delay with its session ID, update the RAM
 * copy and flag the change.
 */
int fleet_cal_set(uint16_t delay, uint32_t id)
{
	uint8_t buf[4];

	if (!delay_valid(delay)) {
		return -EINVAL;
	}
	if (init_rc) {
		return init_rc;
	}
	sys_put_le16(delay, buf);
	int rc = settings_save_one("cal/ant_dly", buf, 2);
	if (rc) {
		return rc;
	}
	sys_put_le32(id, buf);
	rc = settings_save_one("cal/id", buf, 4);
	if (rc) {
		return rc;
	}
	ant_delay = delay;
	cal_id = id;
	changed = true;
	return 0;
}

/* Delete the stored antenna delay and session ID and flag the change. */
int fleet_cal_clear(void)
{
	if (init_rc) {
		return init_rc;
	}
	int rc = settings_delete("cal/ant_dly");
	if (rc == 0) {
		rc = settings_delete("cal/id");
	}
	ant_delay = 0;
	cal_id = 0;
	changed = true;
	return rc;
}

/* Copy the stored position to xyz_mm; -ENOENT without one. */
int fleet_cal_get_position(int32_t xyz_mm[3])
{
	if (!pos_stored) {
		return -ENOENT;
	}
	for (int i = 0; i < 3; i++) {
		xyz_mm[i] = pos_mm[i];
	}
	return 0;
}

/* Persist a board position, update the RAM copy and flag the change. */
int fleet_cal_set_position(const int32_t xyz_mm[3])
{
	uint8_t buf[POS_LEN];

	if (init_rc) {
		return init_rc;
	}
	for (int i = 0; i < 3; i++) {
		sys_put_le32((uint32_t)xyz_mm[i], buf + 4 * i);
	}
	int rc = settings_save_one("cal/pos", buf, POS_LEN);
	if (rc) {
		return rc;
	}
	for (int i = 0; i < 3; i++) {
		pos_mm[i] = xyz_mm[i];
	}
	pos_stored = true;
	changed = true;
	return 0;
}

/* Delete the stored position and flag the change. */
int fleet_cal_clear_position(void)
{
	if (init_rc) {
		return init_rc;
	}
	int rc = settings_delete("cal/pos");
	pos_stored = false;
	changed = true;
	return rc;
}

/* Return true once per change; clears the flag. A change flagged between the
 * test and the clear is folded into this one: the caller re-reads every value
 * afterwards, and setters store the values before raising the flag.
 */
bool fleet_cal_take_change(void)
{
	if (!changed) {
		return false;
	}
	changed = false;
	return true;
}

#ifdef CONFIG_SHELL
/* Shell `cal show`: print the stored antenna delay and position. */
static int cmd_cal_show(const struct shell *sh, size_t argc, char **argv)
{
	struct fleet_uwb_cal cal;
	int32_t xyz[3];

	ARG_UNUSED(argc);
	ARG_UNUSED(argv);
	if (init_rc) {
		shell_error(sh, "calibration storage unavailable: %d", init_rc);
		return init_rc;
	}
	if (fleet_cal_get(&cal)) {
		shell_print(sh, "ant_delay: uncalibrated");
	} else {
		shell_print(sh, "ant_delay %u cal_id %u", cal.ant_delay, cal.cal_id);
	}
	if (fleet_cal_get_position(xyz)) {
		shell_print(sh, "position: none");
	} else {
		shell_print(sh, "position %d %d %d mm", xyz[0], xyz[1], xyz[2]);
	}
	return 0;
}

/* Shell `cal set <ant_delay> [cal_id]`: store an antenna delay by hand. */
static int cmd_cal_set(const struct shell *sh, size_t argc, char **argv)
{
	unsigned long delay = strtoul(argv[1], NULL, 10);
	unsigned long id = argc > 2 ? strtoul(argv[2], NULL, 10) : 0;

	if (!delay_valid(delay)) {
		shell_error(sh, "antenna delay must be %d-%d", FLEET_CAL_ANT_DELAY_MIN,
			    FLEET_CAL_ANT_DELAY_MAX);
		return -EINVAL;
	}
	int rc = fleet_cal_set((uint16_t)delay, (uint32_t)id);
	if (rc) {
		shell_error(sh, "store failed: %d", rc);
		return rc;
	}
	shell_print(sh, "stored ant_delay %lu cal_id %lu", delay, id);
	return 0;
}

/* Shell `cal clear`: erase the stored antenna delay and position. */
static int cmd_cal_clear(const struct shell *sh, size_t argc, char **argv)
{
	ARG_UNUSED(argc);
	ARG_UNUSED(argv);
	int rc = fleet_cal_clear();
	int rc_pos = fleet_cal_clear_position();

	if (rc == 0 || rc == -ENOENT) {
		rc = rc_pos;
	}
	if (rc && rc != -ENOENT) {
		shell_error(sh, "clear failed: %d", rc);
		return rc;
	}
	shell_print(sh, "calibration cleared");
	return 0;
}

SHELL_STATIC_SUBCMD_SET_CREATE(cal_cmds,
	SHELL_CMD_ARG(show, NULL, "Print the stored UWB calibration", cmd_cal_show, 1, 0),
	SHELL_CMD_ARG(set, NULL, "set <ant_delay> [cal_id]: store calibration", cmd_cal_set, 2, 1),
	SHELL_CMD_ARG(clear, NULL, "Erase the stored calibration", cmd_cal_clear, 1, 0),
	SHELL_SUBCMD_SET_END);
SHELL_CMD_REGISTER(cal, &cal_cmds, "Per-board UWB calibration", NULL);
#endif
