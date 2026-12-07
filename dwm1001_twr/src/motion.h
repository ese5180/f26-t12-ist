/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Tag motion detection (CONFIG_TWR_MOTION): the LIS2DH12 interrupts on
 * motion, the CPU never polls it. `moving` is set on every interrupt and
 * cleared CONFIG_TWR_MOTION_HOLD_MS after the last one.
 *
 * Motion gating (a still tag polls less often while tracking) is off at
 * every boot, is kept in RAM only, and is changed only by the hub
 * (UWB_MOTION frame, or the GATE field of the hub's RESP while tracking).
 *
 * Console lines (machine-readable):
 *   @X ok | @X missing          at boot: LIS2DH12 found (WHO_AM_I 0x33) or not
 *   @X 1 | @X 0                 moving changed
 *   @X <addr> gating <0|1>      gating changed, or the hub set it
 *   @X selftest <ms> | @X selftest end
 *   @X state <moving> <gating> <triggers> <int1_isrs>   (shell `motion`)
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <zephyr/kernel.h>

#if defined(CONFIG_TWR_MOTION) && defined(CONFIG_TWR_ROLE_TAG)

/* Configure the sensor and markers and print @X ok / @X missing. */
void motion_init(void);

/* UWB_MF_* flags for POLL, RESP and HELLO (UWB_MF_STILL is the caller's). */
uint8_t motion_flags(void);

bool motion_moving(void);
bool motion_gated(void);

/* Gating on/off. Only for hub commands and for the end of a tracking
 * session (off). Refused (stays off) without a sensor. announce prints the
 * @X gating line even if nothing changed (the tag's acknowledgement).
 */
void motion_set_gating(bool on, bool announce);

/* Forget interrupts so far; motion_wait() then returns on the next one. */
void motion_wait_reset(void);

/* Wait up to timeout for an accelerometer interrupt; true if one came. */
bool motion_wait(k_timeout_t timeout);

/* CH4 marker: the DW1000 is awake. */
void motion_mark_dw(bool awake);

#else

static inline void motion_init(void) {}
static inline uint8_t motion_flags(void) { return 0; }
static inline bool motion_moving(void) { return false; }
static inline bool motion_gated(void) { return false; }
static inline void motion_set_gating(bool on, bool announce) { (void)on; (void)announce; }
static inline void motion_wait_reset(void) {}
static inline bool motion_wait(k_timeout_t timeout) { k_sleep(timeout); return false; }
static inline void motion_mark_dw(bool awake) { (void)awake; }

#endif
