/*
 * Copyright (c) 2012-2014 Wind River Systems, Inc.
 * Copyright (c) 2020 Prevas A/S
 *
 * SPDX-License-Identifier: Apache-2.0
 */
/*
 * Bluetooth start-up shared by every fleet image: connectable advertising
 * with the SMP (firmware update) service UUID and the device name. The MDS
 * diagnostics service and, on the hub, the Nordic UART service register
 * themselves statically and ride on the same connection.
 */

#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/bluetooth/gatt.h>
#include <zephyr/bluetooth/hci.h>
#include <zephyr/mgmt/mcumgr/transport/smp_bt.h>

#include "fleet_management.h"

#define LOG_LEVEL LOG_LEVEL_DBG
#include <zephyr/logging/log.h>
LOG_MODULE_REGISTER(fleet_bt);

static struct k_work advertise_work;

/* Advertising data: flags plus the SMP service UUID that OTA clients filter on. */
static const struct bt_data ad[] = {
	BT_DATA_BYTES(BT_DATA_FLAGS, (BT_LE_AD_GENERAL | BT_LE_AD_NO_BREDR)),
	BT_DATA_BYTES(BT_DATA_UUID128_ALL, SMP_BT_SVC_UUID_VAL),
};

/* Scan response: the device name (ist-hub, ist-anchor, ist-tag, overAir). */
static const struct bt_data sd[] = {
	BT_DATA(BT_DATA_NAME_COMPLETE, CONFIG_BT_DEVICE_NAME, sizeof(CONFIG_BT_DEVICE_NAME) - 1),
};

/* Work item: start connectable advertising. Runs on the system work queue
 * because advertising cannot be restarted from inside a connection callback.
 */
static void advertise(struct k_work *work)
{
	int rc;

	/* CONFIG_FLEET_BT_SLOW_ADV comes from the app's Kconfig (dwm1001_twr
	 * low-power mode); apps without it advertise fast.
	 */
	const struct bt_le_adv_param *param =
		IS_ENABLED(CONFIG_FLEET_BT_SLOW_ADV)
			? BT_LE_ADV_PARAM(BT_LE_ADV_OPT_CONN, BT_GAP_ADV_SLOW_INT_MIN,
					  BT_GAP_ADV_SLOW_INT_MAX, NULL)
			: BT_LE_ADV_CONN_FAST_1;

	rc = bt_le_adv_start(param, ad, ARRAY_SIZE(ad), sd, ARRAY_SIZE(sd));
	if (rc) {
		LOG_ERR("Advertising failed to start (rc %d)", rc);
		return;
	}

	LOG_INF("Advertising successfully started");
}

/* Connection callback: a central connected, or the attempt failed. On
 * failure advertising is restarted so the board stays reachable.
 */
static void connected(struct bt_conn *conn, uint8_t err)
{
	if (err) {
		LOG_ERR("Connection failed, err 0x%02x %s", err, bt_hci_err_to_str(err));
		k_work_submit(&advertise_work);
	} else {
		LOG_INF("Connected");
	}
}

/* Connection callback: the central disconnected. Advertising restarts from
 * on_conn_recycled(), once the connection object is free again.
 */
static void disconnected(struct bt_conn *conn, uint8_t reason)
{
	LOG_INF("Disconnected, reason 0x%02x %s", reason, bt_hci_err_to_str(reason));
}

/* Connection callback: a connection object was released, so a new central
 * can connect. Restart advertising.
 */
static void on_conn_recycled(void)
{
	k_work_submit(&advertise_work);
}

BT_CONN_CB_DEFINE(conn_callbacks) = {
	.connected = connected,
	.disconnected = disconnected,
	.recycled = on_conn_recycled,
};

/* bt_enable() completion callback: start advertising once the stack is up. */
static void bt_ready(int err)
{
	if (err != 0) {
		LOG_ERR("Bluetooth failed to initialise: %d", err);
	} else {
		k_work_submit(&advertise_work);
	}
}

/* Enable Bluetooth and begin advertising. Returns immediately; advertising
 * starts from bt_ready() when the controller has initialised.
 */
void fleet_bt_start(void)
{
	int rc;

	k_work_init(&advertise_work, advertise);
	rc = bt_enable(bt_ready);

	if (rc != 0) {
		LOG_ERR("Bluetooth enable failed: %d", rc);
	}
}
