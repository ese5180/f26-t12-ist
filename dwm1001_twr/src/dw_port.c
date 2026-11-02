/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <errno.h>
#include <zephyr/kernel.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/spi.h>
#include <zephyr/sys/printk.h>
#include "deca_device_api.h"
#include "dw_port.h"

#define DW_NODE DT_NODELABEL(ieee802154)
static const struct spi_dt_spec slow = SPI_DT_SPEC_GET(
    DW_NODE, SPI_OP_MODE_MASTER | SPI_WORD_SET(8) | SPI_TRANSFER_MSB, 0);
static struct spi_dt_spec fast;
static const struct spi_dt_spec *active = &slow;
static const struct gpio_dt_spec rst = GPIO_DT_SPEC_GET(DW_NODE, reset_gpios);

int dw_port_init(void)
{
    active = &slow;
    if (!spi_is_ready_dt(&slow) || !gpio_is_ready_dt(&rst)) {
        return -ENODEV;
    }
    fast = slow;
    fast.config.frequency = 8000000;
    int rc = gpio_pin_configure_dt(&rst, GPIO_OUTPUT_ACTIVE);
    if (rc) { return rc; }
    k_msleep(2);
    rc = gpio_pin_configure_dt(&rst, GPIO_INPUT);
    k_msleep(10);
    return rc;
}
void dw_port_fast(void) { active = &fast; }

/* The vendor API discards transport return codes. Fail visibly instead of
 * continuing with invalid timestamps after a bus failure. */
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
void deca_sleep(unsigned int ms) { k_msleep(ms); }
/* Single radio-owning thread, polling only, no DW1000 IRQ handler. Do NOT
 * disable CPU interrupts around synchronous Zephyr SPI calls. */
decaIrqStatus_t decamutexon(void) { return 0; }
void decamutexoff(decaIrqStatus_t state) { (void)state; }
