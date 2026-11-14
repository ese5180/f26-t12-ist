/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Hub's Bluetooth link to the PC: the Nordic UART service (NUS).
 *
 * The PC writes command lines to the RX characteristic and receives the `@`
 * answer lines as TX notifications, split to the connection's ATT MTU and
 * ended by '\n'. NUS shares the connection with the OTA (SMP) and
 * diagnostics (MDS) services, so the hub serves one central at a time.
 */
#include <string.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/bluetooth/gatt.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>
#include <bluetooth/services/nus.h>
#include "hub.h"

#define NUS_LINE_LEN 96

static volatile bool nus_enabled;
static volatile bool nus_connected;
static volatile uint16_t nus_chunk = 20; /* ATT MTU - 3 */
static char rx_line[NUS_LINE_LEN];
static size_t rx_len;

/* RX characteristic written: one or more command lines. A write without a
 * line end is taken as one complete line.
 */
static void nus_received(struct bt_conn *conn, const uint8_t *const data, uint16_t len)
{
	ARG_UNUSED(conn);
	for (uint16_t i = 0; i < len; i++) {
		char ch = (char)data[i];

		if (ch == '\n' || ch == '\r') {
			if (rx_len > 0) {
				hub_submit(HUB_LINK_BLE, rx_line, rx_len);
				rx_len = 0;
			}
		} else if (rx_len < sizeof(rx_line) - 1) {
			rx_line[rx_len++] = ch;
		}
	}
	if (rx_len > 0) {
		hub_submit(HUB_LINK_BLE, rx_line, rx_len);
		rx_len = 0;
	}
}

static void nus_send_enabled(enum bt_nus_send_status status)
{
	nus_enabled = status == BT_NUS_SEND_STATUS_ENABLED;
	if (!nus_enabled) {
		hub_link_lost(HUB_LINK_BLE);
	}
}

static struct bt_nus_cb nus_cb = {
	.received = nus_received,
	.send_enabled = nus_send_enabled,
};

static void connected(struct bt_conn *conn, uint8_t err)
{
	ARG_UNUSED(conn);
	if (err == 0) {
		nus_connected = true;
		nus_chunk = 20;
	}
}

static void disconnected(struct bt_conn *conn, uint8_t reason)
{
	ARG_UNUSED(conn);
	ARG_UNUSED(reason);
	nus_connected = false;
	nus_enabled = false;
	hub_link_lost(HUB_LINK_BLE);
}

BT_CONN_CB_DEFINE(hub_ble_conn_cb) = {
	.connected = connected,
	.disconnected = disconnected,
};

static void mtu_updated(struct bt_conn *conn, uint16_t tx, uint16_t rx)
{
	ARG_UNUSED(conn);
	nus_chunk = (uint16_t)MAX(MIN(tx, rx), 23) - 3;
}

static struct bt_gatt_cb gatt_cb = {
	.att_mtu_updated = mtu_updated,
};

void hub_ble_init(void)
{
	bt_gatt_cb_register(&gatt_cb);
	(void)bt_nus_init(&nus_cb);
}

bool hub_ble_ready(void)
{
	return nus_connected && nus_enabled;
}

/* Output thread: send one line plus '\n' to the connected central. */
void hub_ble_send(const char *s, size_t len)
{
	char buf[128];

	len = MIN(len, sizeof(buf) - 1);
	memcpy(buf, s, len);
	buf[len++] = '\n';
	for (size_t off = 0; off < len && hub_ble_ready();) {
		uint16_t n = (uint16_t)MIN(len - off, (size_t)nus_chunk);

		if (bt_nus_send(NULL, (const uint8_t *)&buf[off], n) != 0) {
			break;
		}
		off += n;
	}
}
