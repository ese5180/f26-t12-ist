/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Platform port for the vendored DW1000 driver: SPI, reset and the
 * interrupt line, all taken from the devicetree node behind the `uwb0`
 * alias (boards/<board>.overlay).
 */
#pragma once

#include <stdint.h>

/* Reset the DW1000 and set up SPI (slow, for start-up) and the IRQ line.
 * Returns 0 or a negative errno.
 */
int dw_port_init(void);

/* Switch SPI to the node's spi-max-frequency (after the DW1000's PLL locks). */
void dw_port_fast(void);

/* Switch SPI back to the start-up speed (at most 3 MHz). Needed while the
 * DW1000 sleeps and wakes: its PLL is off until wake-up completes.
 */
void dw_port_slow(void);

/* Sleep until the DW1000 raises its interrupt line or timeout_us passes.
 * Without an interrupt line in the devicetree this sleeps a short, fixed
 * time instead, so callers simply re-read the status register.
 */
void dw_port_wait(uint32_t timeout_us);
