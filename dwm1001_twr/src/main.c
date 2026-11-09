/*
 * Adapted from https://github.com/foldedtoad/dwm1001/tree/master
 * Examples 05a and 05b
*/
#include <errno.h>
#include <stdint.h>
#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/printk.h>
#include "deca_device_api.h"
#include "deca_regs.h"
#include "dw_port.h"
#include "fleet_management.h"

#define ANT_DELAY 16436
#define REPLY_UUS 6000ULL
#define UUS_TO_DTU 65536ULL
#define RX_EVENTS (SYS_STATUS_RXFCG | SYS_STATUS_ALL_RX_TO | SYS_STATUS_ALL_RX_ERR)
#define CLEAR_EVENTS (RX_EVENTS | SYS_STATUS_TXFRS)
#define POLL_LEN 12
#define RESP_LEN 15
#define FINAL_LEN 24

static dwt_config_t phy = {
    .chan = 5, .prf = DWT_PRF_64M, .txPreambLength = DWT_PLEN_128,
    .rxPAC = DWT_PAC8, .txCode = 9, .rxCode = 9, .nsSFD = 0,
    .dataRate = DWT_BR_6M8, .phrMode = DWT_PHRMODE_STD, .sfdTO = 129,
};
/* Nominal channel 5 / PRF64 smart-power settings; not per-board calibrated. */
static dwt_txconfig_t txrf = { .PGdly = 0xc0, .power = 0x25456585UL };
static uint8_t poll_msg[POLL_LEN] =
    {0x41,0x88,0,0xca,0xde,'W','A','V','E',0x21,0,0};
static uint8_t resp_msg[RESP_LEN] =
    {0x41,0x88,0,0xca,0xde,'V','E','W','A',0x10,0x02,0,0,0,0};
static uint8_t final_msg[FINAL_LEN] =
    {0x41,0x88,0,0xca,0xde,'W','A','V','E',0x23};

static uint64_t timestamp(int tx)
{
    uint8_t b[5];
    uint64_t t = 0;
    if (tx) { dwt_readtxtimestamp(b); } else { dwt_readrxtimestamp(b); }
    for (int i = 4; i >= 0; --i) { t = (t << 8) | b[i]; }
    return t;
}

static void recover(void)
{
    dwt_forcetrxoff();
    dwt_write32bitreg(SYS_STATUS_ID, CLEAR_EVENTS);
    dwt_rxreset();
}

static int wait_event(uint32_t mask, int timeout_ms, uint32_t *status)
{
    int64_t deadline = k_uptime_get() + timeout_ms;
    do {
        *status = (uint32_t)dwt_read32bitreg(SYS_STATUS_ID);
        if (*status & mask) { return 0; }
        /* Sleep rather than spin so the shell and other threads below
         * main's priority still run; hardware timestamps do not depend on
         * when this poll notices the event. */
        k_usleep(100);
    } while (k_uptime_get() < deadline);
    return -ETIMEDOUT;
}

/* Match exact frame length, PAN, addresses, function, and optionally sequence.
 * Exclude FCS: DW1000 already verified it before setting RXFCG. */
static int receive(uint8_t *out, const uint8_t *expected, size_t len,
                   int sequence, int timeout_ms)
{
    uint32_t status;
    int rc = wait_event(RX_EVENTS, timeout_ms, &status);
    if (rc) { return rc; }
    if (!(status & SYS_STATUS_RXFCG)) { return -EIO; }
    uint32_t n = dwt_read32bitreg(RX_FINFO_ID) & RX_FINFO_RXFLEN_MASK;
    if (n != len) { return -EBADMSG; }
    dwt_readrxdata(out, (uint16)len, 0);
    dwt_write32bitreg(SYS_STATUS_ID, SYS_STATUS_RXFCG | SYS_STATUS_TXFRS);
    if (memcmp(out, expected, 2) || memcmp(out + 3, expected + 3, 7)) {
        return -EBADMSG;
    }
    if (sequence >= 0 && out[2] != (uint8_t)sequence) { return -EBADMSG; }
    return 0;
}

static int send(uint8_t *frame, size_t len, uint8_t sequence, uint8_t mode)
{
    frame[2] = sequence;
    dwt_write32bitreg(SYS_STATUS_ID, SYS_STATUS_TXFRS);
    if (dwt_writetxdata((uint16)len, frame, 0) != DWT_SUCCESS) { return -EINVAL; }
    dwt_writetxfctrl((uint16)len, 0, 1);
    return dwt_starttx(mode) == DWT_SUCCESS ? 0 : -ETIME;
}

#if TWR_INITIATOR
static int exchange(uint8_t seq)
{
    uint8_t received[RESP_LEN];
    uint32_t status;
    recover();
    dwt_setrxaftertxdelay(300);
    dwt_setrxtimeout(15000);
    int rc = send(poll_msg, POLL_LEN, seq,
                  DWT_START_TX_IMMEDIATE | DWT_RESPONSE_EXPECTED);
    if (rc) { return rc; }
    rc = receive(received, resp_msg, RESP_LEN, seq, 40);
    if (rc) { return rc; }

    uint64_t poll_tx = timestamp(1);
    uint64_t resp_rx = timestamp(0);
    uint32_t scheduled = (uint32_t)((resp_rx + REPLY_UUS * UUS_TO_DTU) >> 8);
    dwt_setdelayedtrxtime(scheduled);
    uint64_t final_tx = ((uint64_t)(scheduled & 0xfffffffeUL) << 8) + ANT_DELAY;
    sys_put_le32((uint32_t)poll_tx, final_msg + 10);
    sys_put_le32((uint32_t)resp_rx, final_msg + 14);
    sys_put_le32((uint32_t)final_tx, final_msg + 18);
    rc = send(final_msg, FINAL_LEN, seq, DWT_START_TX_DELAYED);
    if (rc) { return rc; }
    return wait_event(SYS_STATUS_TXFRS, 30, &status);
}
#else
static int exchange(void)
{
    uint8_t received[FINAL_LEN];
    recover();
    dwt_setrxtimeout(0);
    int rc = dwt_rxenable(DWT_START_RX_IMMEDIATE);
    if (rc != DWT_SUCCESS) { return -EIO; }
    rc = receive(received, poll_msg, POLL_LEN, -1, 1000);
    if (rc) { return rc; }
    uint8_t seq = received[2];
    uint64_t poll_rx = timestamp(0);
    uint32_t scheduled = (uint32_t)((poll_rx + REPLY_UUS * UUS_TO_DTU) >> 8);
    dwt_setdelayedtrxtime(scheduled);
    dwt_setrxaftertxdelay(300);
    dwt_setrxtimeout(15000);
    rc = send(resp_msg, RESP_LEN, seq,
              DWT_START_TX_DELAYED | DWT_RESPONSE_EXPECTED);
    if (rc) { printk("Late response TX\n"); return rc; }
    rc = receive(received, final_msg, FINAL_LEN, seq, 40);
    /* A missing final after a valid poll is a failed exchange, unlike the
     * idle poll timeout above, so do not report it as -ETIMEDOUT. */
    if (rc) { printk("Final missing/invalid: %d\n", rc); return rc == -ETIMEDOUT ? -ENOMSG : rc; }

    uint32_t resp_tx = (uint32_t)timestamp(1);
    uint32_t final_rx = (uint32_t)timestamp(0);
    uint32_t poll_tx = sys_get_le32(received + 10);
    uint32_t resp_rx = sys_get_le32(received + 14);
    uint32_t final_tx = sys_get_le32(received + 18);
    /* Cast each subtraction BEFORE conversion to double: modulo-2^32
     * arithmetic handles timestamp wrap (intervals must be <67 ms). */
    double ra = (uint32_t)(resp_rx - poll_tx);
    double rb = (uint32_t)(final_rx - resp_tx);
    double da = (uint32_t)(final_tx - resp_rx);
    double db = (uint32_t)(resp_tx - (uint32_t)poll_rx);
    double denominator = ra + rb + da + db;
    if (denominator <= 0) { return -ERANGE; }
    double tof = (ra * rb - da * db) / denominator;
    double meters = tof * DWT_TIME_UNITS * 299702547.0;
    /* Guard conversion and reject impossible bench-test results. */
    if (!(meters > -100.0 && meters < 1000.0)) { return -ERANGE; }
    int32_t mm = (int32_t)(meters * 1000.0 + (meters >= 0 ? 0.5 : -0.5));
    uint32_t magnitude = mm < 0 ? (uint32_t)-mm : (uint32_t)mm;
    printk("seq=%u distance=%s%u.%03u m\n", seq, mm < 0 ? "-" : "",
           (unsigned int)(magnitude / 1000), (unsigned int)(magnitude % 1000));
    fleet_record_uwb_range_mm(mm);
    return 0;
}
#endif

int main(void) {
    printk("\nDWM1001 DS-TWR / %s\n", TWR_INITIATOR ? "INITIATOR" : "RESPONDER");
    /* Start OTA/diagnostics first so a board whose DW1000 fails to come up
     * can still be updated and still uploads its reboot reason. */
    fleet_set_power_source(FLEET_POWER_EXTERNAL);
    fleet_set_tracking_active(false);
    fleet_bt_start();
    int rc = dw_port_init();
    if (rc) { printk("Port initialization failed: %d\n", rc); return 0; }
    uint32_t id = (uint32_t)dwt_readdevid();
    printk("DW1000 ID: 0x%08x\n", (unsigned int)id);
    if (id != 0xdeca0130U || dwt_initialise(DWT_LOADUCODE) != DWT_SUCCESS) {
        printk("DW1000 initialization failed\n"); return 0;
    }
    dw_port_fast();
    dwt_configure(&phy);
    dwt_setsmarttxpower(1);
    dwt_configuretxrf(&txrf);
    dwt_setrxantennadelay(ANT_DELAY);
    dwt_settxantennadelay(ANT_DELAY);
    dwt_setpreambledetecttimeout(0);
    dwt_setinterrupt(0xffffffffUL, 0);
    printk("Ready: channel 5, PRF64, 6.8 Mbps; antenna delay uncalibrated\n");
#if TWR_INITIATOR
    uint8_t seq = 0;
    while (1) {
        rc = exchange(seq);
        if (rc) {
            printk("seq=%u exchange failed: %d\n", seq, rc);
            fleet_record_uwb_failure();
        } else {
            printk("seq=%u final sent; distance is on responder\n", seq);
        }
        fleet_set_tracking_active(rc == 0);
        recover();
        seq++;
        k_msleep(500);
    }
#else
    while (1) {
        rc = exchange();
        if (rc && rc != -ETIMEDOUT) {
            printk("Exchange reset: %d\n", rc);
            fleet_record_uwb_failure();
        }
        /* An idle timeout means no initiator in range: not a failure, but
         * the tag is not tracking. */
        fleet_set_tracking_active(rc == 0);
        recover();
        k_msleep(1);
    }
#endif
    return 0;
}
