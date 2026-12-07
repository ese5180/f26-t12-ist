/*
 * ist ranging firmware for the DWM1001-DEV: one image per
 * role (hub, anchor, tag), with the shared fleet layer for Bluetooth OTA and
 * nRF Cloud (Memfault) reporting.
 *
 * Every board runs one radio-owning thread (this one). The hub runs the
 * exchanges the PC asks for and forwards their raw results (hub.c);
 * anchors and tags answer the hub and each other (uwb_node.c). All
 * calibration and position math runs on the PC (host/: istcal, istgui).
 *
 * The ranging exchange adapts https://github.com/foldedtoad/dwm1001
 * examples 05a and 05b.
 */
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <zephyr/app_version.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>
#ifdef CONFIG_SHELL
#include <zephyr/shell/shell.h>
#endif
#include "fleet_management.h"
#ifdef CONFIG_TWR_GUIDE
#include "leds.h"
#endif
#include "mark_button.h"
#include "motion.h"
#include "uwb_node.h"
#include "uwb_radio.h"
#if defined(CONFIG_TWR_ROLE_HUB)
#include "hub.h"
#endif

#if defined(CONFIG_TWR_ROLE_HUB)
#define ROLE UWB_ROLE_HUB
#elif defined(CONFIG_TWR_ROLE_ANCHOR)
#define ROLE UWB_ROLE_ANCHOR
#else
#define ROLE UWB_ROLE_TAG
#endif

static volatile bool radio_ready;

int main(void)
{
	printk("\n*** ist " CONFIG_TWR_ROLE_NAME " v" APP_VERSION_STRING " ***\n");
	/* Start OTA/diagnostics first so a board whose DW1000 fails to come up
	 * can still be updated and still uploads its reboot reason.
	 */
	fleet_set_power_source(ROLE == UWB_ROLE_TAG ? FLEET_POWER_BATTERY : FLEET_POWER_EXTERNAL);
	fleet_set_tracking_active(false);
	fleet_bt_start();
	/* Tags: LIS2DH12 motion detection (@X ok / @X missing). A missing
	 * sensor does not stop ranging.
	 */
	motion_init();
	mark_init();
#ifdef CONFIG_TWR_GUIDE
	leds_init();
	leds_off(); /* dark at boot, until the hub sends a guidance byte */
#endif

	int rc = uwb_radio_init(ROLE);

	if (rc) {
		printk("UWB unavailable (%d); Bluetooth OTA still works\n", rc);
		return 0;
	}
	radio_ready = true;
#if defined(CONFIG_TWR_ROLE_HUB)
	hub_run();
#else
	node_run();
#endif
	return 0;
}

#if defined(CONFIG_SHELL) && !defined(CONFIG_TWR_ROLE_HUB)
/* Shell `uwb id` on anchors and tags: the boot banner and @I line again, for
 * a terminal opened after boot. (On the hub, `uwb` takes the full command
 * set; see hub.c.)
 */
static int cmd_uwb_id(const struct shell *sh, size_t argc, char **argv)
{
	char line[96];

	ARG_UNUSED(argc);
	ARG_UNUSED(argv);
	shell_print(sh, "*** ist " CONFIG_TWR_ROLE_NAME " v" APP_VERSION_STRING " ***");
	if (!radio_ready) {
		shell_error(sh, "DW1000 not initialised");
		return -ENODEV;
	}
	(void)node_identity(line, sizeof(line));
	shell_print(sh, "%s", line);
	return 0;
}

#if defined(CONFIG_TWR_LP_DW_SLEEP)
/* `uwb lp`: low-power counters. @L lp <sleeps> <wake_fail> <wake_us_last>
 * <wake_us_max> <asleep_ms> <uptime_ms>, and on anchors @L async (below)
 */
static int cmd_uwb_lp(const struct shell *sh, size_t argc, char **argv)
{
	ARG_UNUSED(argc);
	ARG_UNUSED(argv);
	shell_print(sh, "@L lp %u %u %u %u %llu %lld", (unsigned int)uwb_lp.sleeps,
		    (unsigned int)uwb_lp.wake_fail, (unsigned int)uwb_lp.wake_us_last,
		    (unsigned int)uwb_lp.wake_us_max, (unsigned long long)uwb_lp.asleep_ms,
		    (long long)k_uptime_get());
#if defined(CONFIG_TWR_LP_ANCHOR_SYNC)
	/* @L async <windows> <polls> <syncs> <lease_exp> <drift_us_last> <drift_us_max> */
	shell_print(sh, "@L async %u %u %u %u %d %u", (unsigned int)uwb_lp.windows,
		    (unsigned int)uwb_lp.polls, (unsigned int)uwb_lp.syncs,
		    (unsigned int)uwb_lp.lease_exp, (int)uwb_lp.drift_us_last,
		    (unsigned int)uwb_lp.drift_us_max);
#endif
#if defined(CONFIG_TWR_LP_IDLE_SLEEP)
	/* @L idle <listens> <heard> <wakes> <asleep_ms> <awake_ms> */
	shell_print(sh, "@L idle %u %u %u %llu %llu", (unsigned int)uwb_lp.idle_listens,
		    (unsigned int)uwb_lp.idle_heard, (unsigned int)uwb_lp.idle_wakes,
		    (unsigned long long)uwb_lp.asleep_ms, (unsigned long long)uwb_lp.idle_awake_ms);
#endif
	return 0;
}

#if defined(CONFIG_TWR_LP_IDLE_SLEEP)
/* `uwb idle off`: leave idle sleep at the next listen. */
static int cmd_uwb_idle(const struct shell *sh, size_t argc, char **argv)
{
	if (argc != 2 || strcmp(argv[1], "off") != 0) {
		shell_error(sh, "usage: uwb idle off");
		return -EINVAL;
	}
	node_request_idle_exit();
	shell_print(sh, "@L idle exit requested");
	return 0;
}
#endif

/* `uwb sleeptest [cycles] [sleep_ms]`: DW1000 deep-sleep/wake self-test. */
static int cmd_uwb_sleeptest(const struct shell *sh, size_t argc, char **argv)
{
	uint32_t n = argc > 1 ? (uint32_t)strtoul(argv[1], NULL, 0) : 20U;
	uint32_t ms = argc > 2 ? (uint32_t)strtoul(argv[2], NULL, 0) : 90U;

	if (!radio_ready) {
		shell_error(sh, "DW1000 not initialised");
		return -ENODEV;
	}
	if (n == 0 || n > 100000 || ms == 0 || ms > 60000) {
		shell_error(sh, "usage: uwb sleeptest [cycles 1..100000] [sleep_ms 1..60000]");
		return -EINVAL;
	}
	node_request_sleeptest(n, ms);
	return 0;
}
#endif

#if defined(CONFIG_TWR_GUIDE)
/* `uwb guide <byte>`: render a guidance state on the LEDs by hand. Debug only:
 * it has no timeout of its own, so the pattern stays lit until the next
 * guidance byte or the end of a tracking session.
 */
static int cmd_uwb_guide(const struct shell *sh, size_t argc, char **argv)
{
	char *end;
	unsigned long v = strtoul(argv[1], &end, 0);

	if (*argv[1] == '\0' || *end != '\0' || v > 0xFF) {
		shell_error(sh, "usage: uwb guide <0..255>");
		return -EINVAL;
	}
	leds_set((uint8_t)v);
	shell_print(sh, "@L guide %u", (unsigned int)v);
	return 0;
}
#endif

#if defined(CONFIG_TWR_GUIDE_PWM)
/* `uwb bright [1..100]`: the guidance LEDs' peak brightness in percent, until
 * the next reboot (CONFIG_TWR_GUIDE_BRIGHTNESS at boot). No argument: show it.
 */
static int cmd_uwb_bright(const struct shell *sh, size_t argc, char **argv)
{
	if (argc > 1) {
		char *end;
		unsigned long v = strtoul(argv[1], &end, 10);

		if (*argv[1] == '\0' || *end != '\0' || v < 1 || v > 100) {
			shell_error(sh, "usage: uwb bright [1..100]");
			return -EINVAL;
		}
		leds_set_brightness((uint8_t)v);
	}
	shell_print(sh, "@L bright %u", (unsigned int)leds_brightness());
	return 0;
}
#endif

SHELL_STATIC_SUBCMD_SET_CREATE(uwb_cmds,
	SHELL_CMD_ARG(id, NULL, "Print this board's @I identity line", cmd_uwb_id, 1, 0),
#if defined(CONFIG_TWR_GUIDE)
	SHELL_CMD_ARG(guide, NULL, "<byte>: debug only, show an LED state (no dark timeout)", cmd_uwb_guide, 2, 0),
#endif
#if defined(CONFIG_TWR_GUIDE_PWM)
	SHELL_CMD_ARG(bright, NULL, "[1..100]: guidance LED peak brightness in percent", cmd_uwb_bright, 1, 1),
#endif
#if defined(CONFIG_TWR_LP_DW_SLEEP)
	SHELL_CMD_ARG(lp, NULL, "Low-power counters (@L lp ...)", cmd_uwb_lp, 1, 0),
	SHELL_CMD_ARG(sleeptest, NULL, "[cycles] [sleep_ms]: DW1000 deep-sleep self-test",
		      cmd_uwb_sleeptest, 1, 2),
#endif
#if defined(CONFIG_TWR_LP_IDLE_SLEEP)
	SHELL_CMD_ARG(idle, NULL, "off: leave idle sleep at the next listen", cmd_uwb_idle, 2, 0),
#endif
	SHELL_SUBCMD_SET_END);
SHELL_CMD_REGISTER(uwb, &uwb_cmds, "UWB commands", NULL);
#endif
