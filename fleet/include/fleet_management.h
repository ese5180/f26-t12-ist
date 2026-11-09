/* SPDX-License-Identifier: Apache-2.0 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

enum fleet_power_source {
	FLEET_POWER_UNKNOWN = 0,
	FLEET_POWER_EXTERNAL = 1,
	FLEET_POWER_BATTERY = 2,
};

#ifdef FLEET_ENABLED

/* Enable Bluetooth and advertise the SMP (OTA) and MDS (diagnostics) services
 * under CONFIG_BT_DEVICE_NAME.
 */
void fleet_bt_start(void);

/* Update the power status reported in each Memfault heartbeat. */
void fleet_set_power_source(enum fleet_power_source source);

/* Report whether this tag is currently participating in stage tracking. */
void fleet_set_tracking_active(bool active);

/* Call after each valid UWB range measurement. The count and last range are
 * uploaded in the next heartbeat as product-critical device information.
 */
void fleet_record_uwb_range_mm(int32_t range_mm);

/* Call after each failed UWB exchange (late TX, missing or invalid frame). */
void fleet_record_uwb_failure(void);

#else

/* Development builds without fleet management (-DFLEET=OFF) compile the
 * reporting calls away, so apps do not need their own #ifdefs.
 */
static inline void fleet_bt_start(void) {}
static inline void fleet_set_power_source(enum fleet_power_source source) { (void)source; }
static inline void fleet_set_tracking_active(bool active) { (void)active; }
static inline void fleet_record_uwb_range_mm(int32_t range_mm) { (void)range_mm; }
static inline void fleet_record_uwb_failure(void) {}

#endif
