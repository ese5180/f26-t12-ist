/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Hub: identifies the boards, runs every exchange for the PC in the mode the
 * PC selects (tracking, bench calibration, field calibration) and forwards
 * the raw results.
 *
 * Commands arrive as text lines from the USB shell (`uwb <command>`) or the
 * Bluetooth Nordic UART service (hub_ble.c) and are queued for the radio
 * thread. Answers are `@` lines, queued by the radio thread and written out
 * by a low-priority thread, so a slow UART never delays a UWB slot. Each
 * answer goes back on the link its command came from.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum hub_link {
	HUB_LINK_USB = 0,
	HUB_LINK_BLE = 1,
};

/* Queue a command line (any thread). */
void hub_submit(uint8_t link, const char *line, size_t len);

/* A link went away (any thread): stop the command it started. */
void hub_link_lost(uint8_t link);

/* Hub main loop (radio thread); never returns. */
void hub_run(void);

#if defined(CONFIG_TWR_HUB_BLE)
void hub_ble_init(void);
bool hub_ble_ready(void);
void hub_ble_send(const char *s, size_t len, bool more);
#else
static inline void hub_ble_init(void) {}
static inline bool hub_ble_ready(void) { return false; }
static inline void hub_ble_send(const char *s, size_t len, bool more)
{
	(void)s; (void)len; (void)more;
}
#endif
