/* SPDX-License-Identifier: Apache-2.0 */

#pragma once

/* The DWM1001C has no fuel gauge in the current prototype. The application
 * reports the accepted alternative, power status, as a custom heartbeat
 * metric. Built-in uptime remains a useful fleet signal.
 */
#define MEMFAULT_METRICS_UPTIME_ENABLE 1
