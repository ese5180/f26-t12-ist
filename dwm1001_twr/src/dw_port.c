/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Platform port for the vendored DW1000 driver.
 *
 * The radio is found through the `uwb0` devicetree alias, so the code names
 * no board: a new board only needs boards/<board>.overlay with that alias.
 * Only the radio-owning thread talks to the DW1000. The interrupt handler
 * never touches the chip; it only wakes that thread, so the driver's
 * critical-section hooks can stay empty on this single-core SoC.
 */
#include <errno.h>
#include <zephyr/kernel.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/spi.h>
#include <zephyr/sys/printk.h>
#include <zephyr/sys/util.h>
#include "deca_device_api.h"
#include "dw_port.h"

#define DW_NODE DT_ALIAS(uwb0)
#if !DT_NODE_EXISTS(DW_NODE)
#error "No uwb0 devicetree alias. Add boards/<board>.overlay with an alias uwb0 = <DW1000 SPI node> (see boards/decawave_dwm1001_dev.overlay)."
#endif

/* The DW1000 accepts at most 3 MHz until its PLL has locked. */
#define DW_SPI_SLOW_HZ 2000000U
#define DW_SPI_OP (SPI_OP_MODE_MASTER | SPI_WORD_SET(8) | SPI_TRANSFER_MSB)

static const struct spi_dt_spec fast = SPI_DT_SPEC_GET(DW_NODE, DW_SPI_OP);
static struct spi_dt_spec slow;
static const struct spi_dt_spec *active = &slow;
static const struct gpio_dt_spec rst = GPIO_DT_SPEC_GET(DW_NODE, reset_gpios);
static const struct gpio_dt_spec irq = GPIO_DT_SPEC_GET_OR(DW_NODE, int_gpios, {0});
static struct gpio_callback irq_cb;
static K_SEM_DEFINE(irq_sem, 0, 1);
static bool irq_ok;

/* GPIO interrupt: the DW1000 has an event. Wake the radio thread. */
static void dw_irq(const struct device *dev, struct gpio_callback *cb, uint32_t pins)
{
	ARG_UNUSED(dev);
	ARG_UNUSED(cb);
	ARG_UNUSED(pins);
	k_sem_give(&irq_sem);
}

int dw_port_init(void)
{
	slow = fast;
	slow.config.frequency = MIN(fast.config.frequency, DW_SPI_SLOW_HZ);
	active = &slow;
	if (!spi_is_ready_dt(&fast) || !gpio_is_ready_dt(&rst)) {
		return -ENODEV;
	}
	int rc = gpio_pin_configure_dt(&rst, GPIO_OUTPUT_ACTIVE);
	if (rc) {
		return rc;
	}
	k_msleep(2);
	/* Release reset by letting the pin float; never drive it high. */
	rc = gpio_pin_configure_dt(&rst, GPIO_INPUT);
	k_msleep(10);
	if (rc) {
		return rc;
	}

	irq_ok = false;
	if (irq.port != NULL && gpio_is_ready_dt(&irq) &&
	    gpio_pin_configure_dt(&irq, GPIO_INPUT) == 0) {
		gpio_init_callback(&irq_cb, dw_irq, BIT(irq.pin));
		if (gpio_add_callback(irq.port, &irq_cb) == 0 &&
		    gpio_pin_interrupt_configure_dt(&irq, GPIO_INT_EDGE_TO_ACTIVE) == 0) {
			irq_ok = true;
		}
	}
	if (!irq_ok) {
		printk("DW1000 IRQ line not available; polling the radio\n");
	}
	return 0;
}

void dw_port_fast(void)
{
	active = &fast;
}

void dw_port_slow(void)
{
	active = &slow;
}

void dw_port_wait(uint32_t timeout_us)
{
	if (irq_ok) {
		/* The line is level-high while an enabled event is pending, so a
		 * missed edge costs at most one 2 ms wait; callers re-read the status.
		 */
		(void)k_sem_take(&irq_sem, K_USEC(CLAMP(timeout_us, 1U, 2000U)));
	} else {
		k_usleep((int32_t)MIN(timeout_us, 50U));
	}
}

/* The vendor API discards transport return codes. Fail visibly instead of
 * continuing with invalid timestamps after a bus failure.
 */
static int checked(int rc)
{
	if (rc) {
		printk("FATAL: DW1000 SPI error %d; reset the board\n", rc);
		k_panic();
	}
	return rc;
}

int writetospi(uint16 hn, const uint8 *h, uint32 n, const uint8 *p)
{
	struct spi_buf b[] = {
		{ .buf = (void *)h, .len = hn },
		{ .buf = (void *)p, .len = n },
	};
	struct spi_buf_set tx = { .buffers = b, .count = 2 };

	return checked(spi_write_dt(active, &tx));
}

int readfromspi(uint16 hn, const uint8 *h, uint32 n, uint8 *p)
{
	struct spi_buf tb[] = {
		{ .buf = (void *)h, .len = hn },
		{ .buf = NULL, .len = n },
	};
	struct spi_buf rb[] = {
		{ .buf = NULL, .len = hn },
		{ .buf = p, .len = n },
	};
	struct spi_buf_set tx = { .buffers = tb, .count = 2 };
	struct spi_buf_set rx = { .buffers = rb, .count = 2 };

	return checked(spi_transceive_dt(active, &tx, &rx));
}

void deca_sleep(unsigned int ms)
{
	k_msleep((int32_t)ms);
}

/* One radio-owning thread, and the IRQ handler never touches the DW1000:
 * nothing to lock. Do NOT disable CPU interrupts around synchronous SPI.
 */
decaIrqStatus_t decamutexon(void)
{
	return 0;
}

void decamutexoff(decaIrqStatus_t state)
{
	(void)state;
}
