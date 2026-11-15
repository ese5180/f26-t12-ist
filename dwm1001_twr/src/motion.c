/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Tag motion detection with the on-module LIS2DH12 (MOT-01..05, MOT-10).
 *
 * Zephyr's LIS2DH driver does the set-up and the interrupt handling: at
 * boot it checks WHO_AM_I and programs CTRL_REG1 (10 Hz, low power) and
 * CTRL_REG4 (+/-2 g) from Kconfig; this file adds the high-pass filter on
 * the interrupt path (CTRL_REG2), the threshold (INT1_THS) and duration
 * (INT1_DURATION) and arms the any-motion trigger on INT1 (INT1_CFG,
 * CTRL_REG3, latched by CTRL_REG5). After that the bus is silent until the
 * sensor interrupts: the driver then reads INT1_SRC once, which clears the
 * latch, and calls on_motion() on the system work queue.
 */
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <zephyr/device.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/i2c.h>
#include <zephyr/drivers/sensor.h>
#include <zephyr/drivers/sensor/lis2dh.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/printk.h>
#include <zephyr/sys/util.h>
#ifdef CONFIG_SHELL
#include <zephyr/shell/shell.h>
#endif
#include "fleet_management.h"
#include "motion.h"
#include "uwb_radio.h"

#define ACCEL_NODE DT_ALIAS(accel0)
#if !DT_NODE_HAS_STATUS(ACCEL_NODE, okay)
#error "CONFIG_TWR_MOTION needs an enabled 'accel0' devicetree alias (LIS2DH12); see boards/decawave_dwm1001_dev.overlay"
#endif

#define LIS2DH_REG_REFERENCE 0x26
#define LIS2DH_CTRL2_HPIS1 0x01 /* high-pass filter on the INT1 (IA1) path, normal mode */
#define ST_DEFAULT_MS 200

static const struct device *const accel = DEVICE_DT_GET(ACCEL_NODE);
static const struct i2c_dt_spec accel_bus = I2C_DT_SPEC_GET(ACCEL_NODE);
static const struct gpio_dt_spec int1 = GPIO_DT_SPEC_GET_BY_IDX(ACCEL_NODE, irq_gpios, 0);

enum { MARK_INT, MARK_MOVING, MARK_DW, MARK_COUNT };

#if defined(CONFIG_TWR_MOTION_MARKERS) && DT_NODE_HAS_PROP(DT_PATH(zephyr_user), twr_mark_gpios)
#define MARK(i) GPIO_DT_SPEC_GET_BY_IDX(DT_PATH(zephyr_user), twr_mark_gpios, i)
static const struct gpio_dt_spec marks[MARK_COUNT] = { MARK(0), MARK(1), MARK(2) };
#define HAVE_MARKS 1
#else
#define HAVE_MARKS 0
#endif

static bool present;
static atomic_t moving;
static atomic_t gated; /* RAM only: 0 at every boot (MOT-06) */
static atomic_t interrupts;
static K_SEM_DEFINE(motion_sem, 0, 1);
static struct gpio_callback int1_cb;

static inline void mark(int i, int v)
{
#if HAVE_MARKS
	(void)gpio_pin_set_dt(&marks[i], v);
#else
	ARG_UNUSED(i);
	ARG_UNUSED(v);
#endif
}

/* GPIO interrupt on INT1: only the CH2 marker. INT1 itself is inside the
 * module, so this pulse is where the Saleae timing chain starts.
 */
static void int1_isr(const struct device *dev, struct gpio_callback *cb, uint32_t pins)
{
	ARG_UNUSED(dev);
	ARG_UNUSED(cb);
	ARG_UNUSED(pins);
	mark(MARK_INT, 1);
	k_busy_wait(5);
	mark(MARK_INT, 0);
}

static void hold_expired(struct k_work *w)
{
	ARG_UNUSED(w);
	if (atomic_cas(&moving, 1, 0)) {
		mark(MARK_MOVING, 0);
		fleet_set_moving(false);
		printk("@X 0\n");
	}
}

static K_WORK_DELAYABLE_DEFINE(hold_work, hold_expired);

/* Any-motion trigger (system work queue, right after the driver read
 * INT1_SRC).
 */
static void on_motion(const struct device *dev, const struct sensor_trigger *trig)
{
	ARG_UNUSED(dev);
	ARG_UNUSED(trig);
	atomic_inc(&interrupts);
	fleet_record_motion_event();
	(void)k_work_reschedule(&hold_work, K_MSEC(CONFIG_TWR_MOTION_HOLD_MS));
	if (atomic_cas(&moving, 0, 1)) {
		mark(MARK_MOVING, 1);
		fleet_set_moving(true);
		printk("@X 1\n");
	}
	k_sem_give(&motion_sem);
}

static int set_attr(enum sensor_attribute attr, int32_t v1, int32_t v2)
{
	struct sensor_value v = { .val1 = v1, .val2 = v2 };

	return sensor_attr_set(accel, SENSOR_CHAN_ACCEL_XYZ, attr, &v);
}

static int configure(void)
{
	static const struct sensor_trigger trig = {
		.type = SENSOR_TRIG_DELTA,
		.chan = SENSOR_CHAN_ACCEL_XYZ,
	};
	/* INT1_THS: 16 mg per step at +/-2 g. The driver converts m/s^2 with
	 * reg = 64 * (ums2 - 1) / g, rounding down; ask for just above the
	 * step so it lands on `ths`.
	 */
	uint32_t ths = CLAMP(DIV_ROUND_CLOSEST(CONFIG_TWR_MOTION_THS_MG, 16), 1, 127);
	uint32_t ums2 = ths * (uint32_t)SENSOR_G / 64U + 2U;
	uint8_t ref;
	int rc;

	rc = set_attr(SENSOR_ATTR_CONFIGURATION, LIS2DH_CTRL2_HPIS1, 0);
	if (rc == 0) {
		rc = set_attr(SENSOR_ATTR_SLOPE_TH, (int32_t)(ums2 / 1000000U),
			      (int32_t)(ums2 % 1000000U));
	}
	if (rc == 0) {
		rc = set_attr(SENSOR_ATTR_SLOPE_DUR, 0, 0); /* one sample above threshold */
	}
	if (rc) {
		return rc;
	}
	/* Reading REFERENCE resets the high-pass filter to the present
	 * acceleration, so gravity does not trip the first samples.
	 */
	k_msleep(150);
	(void)i2c_reg_read_byte_dt(&accel_bus, LIS2DH_REG_REFERENCE, &ref);

	gpio_init_callback(&int1_cb, int1_isr, BIT(int1.pin));
	rc = gpio_add_callback(int1.port, &int1_cb);
	if (rc) {
		return rc;
	}
	return sensor_trigger_set(accel, &trig, on_motion);
}

void motion_init(void)
{
#if HAVE_MARKS
	for (int i = 0; i < MARK_COUNT; i++) {
		(void)gpio_pin_configure_dt(&marks[i], GPIO_OUTPUT_INACTIVE);
	}
#endif
	mark(MARK_DW, 1); /* the DW1000 is on from reset */
	fleet_set_moving(false);
	if (!device_is_ready(accel)) {
		/* The driver checks WHO_AM_I (0x33) at boot. Ranging goes on. */
		printk("@X missing\n");
		return;
	}
	int rc = configure();

	if (rc) {
		printk("@X missing (%d)\n", rc);
		return;
	}
	present = true;
	printk("@X ok\n");
}

uint8_t motion_flags(void)
{
	if (!present) {
		return 0;
	}
	return UWB_MF_SENSOR | (atomic_get(&moving) ? UWB_MF_MOVING : 0) |
	       (atomic_get(&gated) ? UWB_MF_GATED : 0);
}

bool motion_moving(void)
{
	return atomic_get(&moving) != 0;
}

bool motion_gated(void)
{
	return atomic_get(&gated) != 0;
}

void motion_set_gating(bool on, bool announce)
{
	on = on && present;
	if (atomic_set(&gated, on) != (atomic_val_t)on || announce) {
		printk("@X %04x gating %d\n", uwb_self.addr, on ? 1 : 0);
	}
}

void motion_wait_reset(void)
{
	k_sem_reset(&motion_sem);
}

bool motion_wait(k_timeout_t timeout)
{
	return k_sem_take(&motion_sem, timeout) == 0;
}

void motion_mark_dw(bool awake)
{
	mark(MARK_DW, awake ? 1 : 0);
}

/* ---- Shell ---- */

#if defined(CONFIG_SHELL)
#if defined(CONFIG_TWR_MOTION_SELFTEST)
static void selftest_end(struct k_work *w)
{
	ARG_UNUSED(w);
	(void)set_attr(SENSOR_ATTR_LIS2DH_SELF_TEST, LIS2DH_SELF_TEST_DISABLE, 0);
	printk("@X selftest end\n");
}

static K_WORK_DELAYABLE_DEFINE(selftest_work, selftest_end);
#endif

/* `motion`: @X state <moving> <gating> <interrupts>
 * `motion selftest [ms]`: LIS2DH12 self-test (positive direction) for ms,
 * so the interrupt chain runs without anyone moving the board (MOT-10).
 */
static int cmd_motion(const struct shell *sh, size_t argc, char **argv)
{
	if (!present) {
		shell_print(sh, "@X missing");
		return -ENODEV;
	}
	if (argc == 1) {
		shell_print(sh, "@X state %d %d %u", motion_moving(), motion_gated(),
			    (unsigned int)atomic_get(&interrupts));
		return 0;
	}
#if defined(CONFIG_TWR_MOTION_SELFTEST)
	if (strcmp(argv[1], "selftest") == 0) {
		long ms = argc > 2 ? strtol(argv[2], NULL, 0) : ST_DEFAULT_MS;

		if (ms < 1 || ms > 10000) {
			shell_error(sh, "usage: motion selftest [ms 1..10000]");
			return -EINVAL;
		}
		int rc = set_attr(SENSOR_ATTR_LIS2DH_SELF_TEST, LIS2DH_SELF_TEST_POSITIVE, 0);

		if (rc) {
			shell_error(sh, "self-test failed (%d)", rc);
			return rc;
		}
		shell_print(sh, "@X selftest %ld", ms);
		(void)k_work_reschedule(&selftest_work, K_MSEC(ms));
		return 0;
	}
#endif
	shell_error(sh, "usage: motion [selftest [ms]]");
	return -EINVAL;
}

SHELL_CMD_ARG_REGISTER(motion, NULL, "", cmd_motion, 1, 2);
#endif
