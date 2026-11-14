/*
 * ist ranging firmware for the DWM1001-DEV: one image per
 * role (hub, anchor, tag), with the shared fleet layer for Bluetooth OTA and
 * nRF Cloud (Memfault) reporting.
 *
 * Every board runs one radio-owning thread (this one). The hub runs the
 * exchanges the PC asks for and forwards their raw results (hub.c);
 * anchors and tags answer the hub and each other (uwb_node.c). All
 * calibration and position math runs on the PC (host/istcal.py).
 *
 * The ranging exchange adapts https://github.com/foldedtoad/dwm1001
 * examples 05a and 05b.
 */
#include <errno.h>
#include <zephyr/app_version.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>
#ifdef CONFIG_SHELL
#include <zephyr/shell/shell.h>
#endif
#include "fleet_management.h"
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

SHELL_STATIC_SUBCMD_SET_CREATE(uwb_cmds,
	SHELL_CMD_ARG(id, NULL, "Print this board's @I identity line", cmd_uwb_id, 1, 0),
	SHELL_SUBCMD_SET_END);
SHELL_CMD_REGISTER(uwb, &uwb_cmds, "UWB commands", NULL);
#endif
