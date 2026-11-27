/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Public API of the shared fleet layer: Bluetooth OTA/diagnostics start-up,
 * the product metrics uploaded in every Memfault heartbeat, and the per-board
 * UWB calibration kept in the settings partition.
 *
 * Every function is safe to call from any thread. Built without the fleet
 * layer (-DFLEET=OFF) the same names exist as empty inline stubs at the end
 * of this file, so applications never need their own #ifdefs.
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

/* How the board is powered; uploaded as the `power_source` metric. */
enum fleet_power_source {
	FLEET_POWER_UNKNOWN = 0,
	FLEET_POWER_EXTERNAL = 1,
	FLEET_POWER_BATTERY = 2,
};

/* Per-board UWB calibration, kept in the settings partition so it survives
 * OTA updates. ant_delay is the per-direction DW1000 antenna delay to program
 * for both TX and RX (computed by the host program, istcal bench). cal_id identifies the
 * calibration session, e.g. its date as 20261109.
 */
struct fleet_uwb_cal {
	uint16_t ant_delay;
	uint32_t cal_id;
};

/* Antenna delays outside this range are rejected as corrupt or mistyped. */
#define FLEET_CAL_ANT_DELAY_MIN 15000
#define FLEET_CAL_ANT_DELAY_MAX 18000

#ifdef FLEET_ENABLED

#include <zephyr/toolchain.h>

/* Values shared between threads are plain `volatile` words, with no atomics;
 * the one multi-word value (the position) is read and written with interrupts
 * locked for a few instructions. That is only safe on a single-core SoC such as
 * the nRF52832.
 */
BUILD_ASSERT(CONFIG_MP_MAX_NUM_CPUS == 1, "the fleet layer assumes a single-core SoC");

/* ---- Calibration storage (fleet_calibration.c) ---- */

/* Read the stored antenna-delay calibration into *cal.
 * Returns 0, or -ENOENT if this board has none.
 */
int fleet_cal_get(struct fleet_uwb_cal *cal);

/* Validate an antenna delay, store it persistently with its session ID and
 * flag the change for fleet_cal_take_change(). Returns 0 or a negative errno.
 */
int fleet_cal_set(uint16_t ant_delay, uint32_t cal_id);

/* Erase the stored antenna-delay calibration (the board falls back to its
 * nominal delay). Returns 0 or a negative errno.
 */
int fleet_cal_clear(void);

/* Read the stored board position (millimetres, x/y/z in the hub's frame)
 * into xyz_mm. Returns 0, or -ENOENT if none is stored.
 */
int fleet_cal_get_position(int32_t xyz_mm[3]);

/* Store the board position persistently. Used by fixed boards (hub, anchors)
 * after the anchor-layout step. Returns 0 or a negative errno.
 */
int fleet_cal_set_position(const int32_t xyz_mm[3]);

/* Erase the stored board position. Returns 0 or a negative errno. */
int fleet_cal_clear_position(void);

/* Return true once after the stored calibration or position changed from any
 * source (BLE settings write, `cal` shell command, the functions above). The
 * radio-owning thread polls this and reprograms the DW1000.
 */
bool fleet_cal_take_change(void);

/* ---- Bluetooth (fleet_bluetooth.c) ---- */

/* Enable Bluetooth and advertise the SMP (OTA) and MDS (diagnostics) services
 * under CONFIG_BT_DEVICE_NAME. Call once, early in main().
 */
void fleet_bt_start(void);

/* ---- Heartbeat metrics (fleet_management.c) ---- */

/* Set the power status reported in each Memfault heartbeat. */
void fleet_set_power_source(enum fleet_power_source source);

/* Set whether this board is currently taking part in UWB ranging/tracking;
 * reported as the `tracking_active` metric.
 */
void fleet_set_tracking_active(bool active);

/* Record one valid UWB range. Increments `uwb_range_samples` and keeps the
 * value as `last_uwb_range_mm` for the next heartbeat.
 */
void fleet_record_uwb_range_mm(int32_t range_mm);

/* Record one failed UWB exchange (late TX, missing or invalid frame);
 * increments `uwb_range_failures`.
 */
void fleet_record_uwb_failure(void);

/* Tags with motion detection: whether the board is moving (`uwb_moving` at
 * heartbeat time), and one accelerometer interrupt (`motion_events`).
 */
void fleet_set_moving(bool moving);
void fleet_record_motion_event(void);

/* Set the board's current position in the hub's frame (origin = hub anchor,
 * millimetres). Reported as `uwb_pos_x_mm`, `uwb_pos_y_mm`, `uwb_pos_z_mm`
 * with `uwb_pos_valid` = 1; this is what the nRF Cloud dashboard charts.
 */
void fleet_set_position_mm(int32_t x_mm, int32_t y_mm, int32_t z_mm);

/* Mark the position as unknown: `uwb_pos_valid` = 0 and no coordinates are
 * reported until fleet_set_position_mm() is called again.
 */
void fleet_clear_position(void);

/* Capture a Memfault heartbeat immediately instead of waiting for the hourly
 * timer, so fresh positions reach the dashboard on the next BLE upload.
 */
void fleet_capture_heartbeat(void);

#else

/* Development builds without fleet management (-DFLEET=OFF) compile the
 * reporting calls away. Storage calls fail cleanly: nothing is stored, and
 * storing returns -ENOTSUP.
 */
#include <errno.h>
static inline int fleet_cal_get(struct fleet_uwb_cal *cal) { (void)cal; return -ENOENT; }
static inline int fleet_cal_set(uint16_t ant_delay, uint32_t cal_id)
{
	(void)ant_delay; (void)cal_id; return -ENOTSUP;
}
static inline int fleet_cal_clear(void) { return -ENOTSUP; }
static inline int fleet_cal_get_position(int32_t xyz_mm[3]) { (void)xyz_mm; return -ENOENT; }
static inline int fleet_cal_set_position(const int32_t xyz_mm[3])
{
	(void)xyz_mm; return -ENOTSUP;
}
static inline int fleet_cal_clear_position(void) { return -ENOTSUP; }
static inline bool fleet_cal_take_change(void) { return false; }
static inline void fleet_bt_start(void) {}
static inline void fleet_set_power_source(enum fleet_power_source source) { (void)source; }
static inline void fleet_set_tracking_active(bool active) { (void)active; }
static inline void fleet_record_uwb_range_mm(int32_t range_mm) { (void)range_mm; }
static inline void fleet_record_uwb_failure(void) {}
static inline void fleet_set_moving(bool moving) { (void)moving; }
static inline void fleet_record_motion_event(void) {}
static inline void fleet_set_position_mm(int32_t x_mm, int32_t y_mm, int32_t z_mm)
{
	(void)x_mm; (void)y_mm; (void)z_mm;
}
static inline void fleet_clear_position(void) {}
static inline void fleet_capture_heartbeat(void) {}

#endif
