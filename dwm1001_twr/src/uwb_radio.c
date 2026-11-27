/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Radio helpers: DW1000 set-up, frame transmit and receive, timestamps.
 *
 * The receiver is driven by the DW1000 interrupt line (dw_port_wait()), so
 * the radio thread sleeps instead of spinning while it waits for a frame.
 * Software filtering keeps the receiver busy only with frames for this
 * board; a frame for another board or a receive error re-arms it at once.
 */
#include <errno.h>
#include <string.h>
#include <zephyr/drivers/hwinfo.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>
#include "deca_device_api.h"
#include "deca_regs.h"
#include "dw_port.h"
#include "motion.h"
#include "uwb_radio.h"

/* OTP word with the factory antenna delays (both 16-bit halves). */
#define OTP_ANT_DELAY_ADDR 0x1c

#define RX_ERR_EVENTS (SYS_STATUS_ALL_RX_ERR | SYS_STATUS_ALL_RX_TO)
#define DW_INTS (DWT_INT_TFRS | DWT_INT_RFCG | DWT_INT_RPHE | DWT_INT_RFCE | DWT_INT_RFSL | \
		 DWT_INT_RFTO | DWT_INT_RXPTO | DWT_INT_SFDT)

/* DW1000 time units per microsecond, x10: 63.8976 per us. */
#define DTU_PER_US_X10 638976ULL

/* Speed of light in air times one DW1000 time unit, in units of 1e-5 mm
 * (299702547 m/s x 15.65006 ps = 4.69036 mm).
 */
#define MM_PER_DTU_E5 469036ULL

struct uwb_self uwb_self;

static dwt_config_t phy = {
	.chan = 5, .prf = DWT_PRF_64M, .txPreambLength = DWT_PLEN_128,
	.rxPAC = DWT_PAC8, .txCode = 9, .rxCode = 9, .nsSFD = 0,
	.dataRate = DWT_BR_6M8, .phrMode = DWT_PHRMODE_STD, .sfdTO = 129,
};
/* Nominal channel 5 / PRF64 smart-power settings; not per-board calibrated. */
static dwt_txconfig_t txrf = { .PGdly = 0xc0, .power = 0x25456585UL };

/* dwt_spicswakeup() wakes a sleeping DW1000 by holding chip select low for
 * one long read: at least 500 us at the 2 MHz start-up rate (4 us per byte,
 * plus the gaps). Used at boot and, in low-power builds, after every sleep.
 */
static uint8_t wake_buf[160];

static int64_t now_us(void)
{
	return (int64_t)k_ticks_to_us_floor64((uint64_t)k_uptime_ticks());
}

/* Fold the hardware ID into a 16-bit UWB address (FNV-1a), avoiding the
 * broadcast and zero addresses. The host checks the roster for collisions.
 */
static uint16_t fold_addr(const uint8_t *id, size_t n)
{
	uint32_t h = 2166136261u;

	for (size_t i = 0; i < n; i++) {
		h = (h ^ id[i]) * 16777619u;
	}
	uint16_t a = (uint16_t)(h ^ (h >> 16));

	if (a == 0 || a == UWB_BCAST) {
		a = 0x0101;
	}
	return a;
}

static void read_identity(void)
{
	static const char hex[] = "0123456789abcdef";
	uint8_t id[16] = {0};
	ssize_t n = hwinfo_get_device_id(id, sizeof(id));

	if (n <= 0) {
		n = 0;
	}
	memcpy(uwb_self.hwid, id, sizeof(uwb_self.hwid));
	for (size_t i = 0; i < sizeof(uwb_self.hwid); i++) {
		uwb_self.hwid_hex[2 * i] = hex[uwb_self.hwid[i] >> 4];
		uwb_self.hwid_hex[2 * i + 1] = hex[uwb_self.hwid[i] & 0xf];
	}
	uwb_self.hwid_hex[16] = '\0';
	uwb_self.addr = fold_addr(id, n > 0 ? (size_t)n : sizeof(uwb_self.hwid));
}

/* Everything after dwt_initialise(); also run after each deep-sleep wake-up. */
static void radio_configure(void)
{
	dwt_configure(&phy);
	dwt_setsmarttxpower(1);
	dwt_configuretxrf(&txrf);
	dwt_setpreambledetecttimeout(0);
	dwt_setrxtimeout(0);
	dwt_setrxaftertxdelay(0);
	dwt_setinterrupt(0xffffffffUL, 0);
	dwt_setinterrupt(DW_INTS, 1);
	uwb_idle();
}

int uwb_radio_init(uint8_t role)
{
	uwb_self.role = role;
	read_identity();

	int rc = dw_port_init();

	if (rc) {
		printk("DW1000 port initialization failed: %d\n", rc);
		return rc;
	}
	uint32_t id = (uint32_t)dwt_readdevid();

	if (id != 0xdeca0130U) {
		/* A reset of the nRF52 alone (watchdog, OTA, J-Link, a crash) can
		 * catch the DW1000 in DEEPSLEEP (low-power tags), where its reset
		 * pin has no effect: wake it through chip select (a long read at
		 * the 2 MHz start-up rate holds it low for over 500 us), then
		 * reset it again. Found by HIL check E (tag rebooted while
		 * tracking came up with "UWB unavailable").
		 */
		(void)dwt_spicswakeup(wake_buf, sizeof(wake_buf));
		rc = dw_port_init();
		if (rc) {
			printk("DW1000 port initialization failed: %d\n", rc);
			return rc;
		}
		id = (uint32_t)dwt_readdevid();
		printk("DW1000 was asleep at boot: woken, ID 0x%08x\n", (unsigned int)id);
	}
	if (id != 0xdeca0130U || dwt_initialise(DWT_LOADUCODE) != DWT_SUCCESS) {
		printk("DW1000 initialization failed (ID 0x%08x)\n", (unsigned int)id);
		return -EIO;
	}
	uint32 otp = 0; /* vendor type: unsigned long */

	dwt_otpread(OTP_ANT_DELAY_ADDR, &otp, 1);
	uwb_self.otp_ant_delay = (uint32_t)otp;

	dw_port_fast();
	radio_configure();
	return 0;
}

#if defined(CONFIG_TWR_LP_DW_SLEEP)
static int64_t slept_at_ms;

struct uwb_lp_stats uwb_lp;

void uwb_sleep(void)
{
	uwb_idle();
	/* On wake: restore the AON-saved configuration (and, as set up by
	 * dwt_initialise, the LDO tune and LDE microcode), keep sleep enabled.
	 */
	dwt_configuresleep(DWT_PRESRV_SLEEP | DWT_CONFIG, DWT_WAKE_CS | DWT_SLP_EN);
	dwt_entersleep();
	motion_mark_dw(false);
	dw_port_slow();
	slept_at_ms = k_uptime_get();
	uwb_lp.sleeps++;
}

int uwb_wake(void)
{
	int64_t t0 = now_us();
	int rc = 0;

	uwb_lp.asleep_ms += (uint64_t)(k_uptime_get() - slept_at_ms);
	motion_mark_dw(true);
	dw_port_slow();
	if (dwt_spicswakeup(wake_buf, sizeof(wake_buf)) != DWT_SUCCESS) {
		/* Chip did not come back: reset it and start over. */
		uwb_lp.wake_fail++;
		rc = dw_port_init();
		if (rc == 0 && (dwt_readdevid() != 0xdeca0130U ||
				dwt_initialise(DWT_LOADUCODE) != DWT_SUCCESS)) {
			rc = -EIO;
		}
		if (rc) {
			printk("DW1000 lost after deep sleep (%d)\n", rc);
			return rc;
		}
	}
	dw_port_fast();
	/* Re-apply everything, not only what the AON array keeps: the RX
	 * antenna delay (LDE), interrupt mask and TX power are not all retained.
	 */
	radio_configure();
	uwb_set_ant_delay(uwb_self.ant_delay);

	uint32_t us = (uint32_t)(now_us() - t0);

	uwb_lp.wake_us_last = us;
	uwb_lp.wake_us_max = MAX(uwb_lp.wake_us_max, us);
	return 0;
}
#endif

void uwb_set_ant_delay(uint16_t delay)
{
	uwb_self.ant_delay = delay;
	dwt_setrxantennadelay(delay);
	dwt_settxantennadelay(delay);
}

uint16_t uwb_frame_header(uint8_t *f, uint8_t type, uint8_t seq, uint16_t dst)
{
	f[0] = 0x41;
	f[1] = 0x88;
	f[2] = seq;
	(void)put16(f + 3, UWB_PAN);
	(void)put16(f + 5, dst);
	(void)put16(f + 7, uwb_self.addr);
	f[9] = type;
	return UWB_HDR_LEN;
}

void uwb_idle(void)
{
	dwt_forcetrxoff();
	dwt_write32bitreg(SYS_STATUS_ID, SYS_STATUS_ALL_RX_GOOD | RX_ERR_EVENTS | SYS_STATUS_ALL_TX);
}

uint64_t uwb_now(void)
{
	return ((uint64_t)dwt_readsystimestamphi32() << 8) & DTU_MASK;
}

uint64_t uwb_add_us(uint64_t t, uint32_t us)
{
	return (t + ((uint64_t)us * DTU_PER_US_X10) / 10ULL) & DTU_MASK;
}

uint32_t uwb_us_until(uint64_t t)
{
	int64_t d = uwb_diff(t, uwb_now());

	return d <= 0 ? 0 : (uint32_t)(((uint64_t)d * 10ULL) / DTU_PER_US_X10);
}

uint64_t uwb_tx_stamp(uint64_t at_dtu)
{
	return ((at_dtu & ~0x1ffULL) + uwb_self.ant_delay) & DTU_MASK;
}

int uwb_tx(const uint8_t *frame, uint16_t len, uint64_t at_dtu, bool expect_resp)
{
	uint8_t mode = DWT_START_TX_IMMEDIATE;

	dwt_write32bitreg(SYS_STATUS_ID, SYS_STATUS_ALL_TX);
	/* Lengths given to the DW1000 include the 2-byte FCS it appends. */
	if (dwt_writetxdata(len + UWB_FCS_LEN, (uint8_t *)frame, 0) != DWT_SUCCESS) {
		return -EINVAL;
	}
	dwt_writetxfctrl(len + UWB_FCS_LEN, 0, 1);
	if (at_dtu != 0) {
		dwt_setdelayedtrxtime((uint32)(at_dtu >> 8));
		mode = DWT_START_TX_DELAYED;
	}
	if (expect_resp) {
		mode |= DWT_RESPONSE_EXPECTED;
	}
	return dwt_starttx(mode) == DWT_SUCCESS ? 0 : -ETIME;
}

static uint64_t read_ts(bool tx)
{
	uint8_t b[5];
	uint64_t t = 0;

	if (tx) {
		dwt_readtxtimestamp(b);
	} else {
		dwt_readrxtimestamp(b);
	}
	for (int i = 4; i >= 0; --i) {
		t = (t << 8) | b[i];
	}
	return t;
}

int uwb_tx_done(uint64_t *ts, uint32_t timeout_us)
{
	int64_t end = now_us() + timeout_us;

	for (;;) {
		uint32_t st = (uint32_t)dwt_read32bitreg(SYS_STATUS_ID);

		if (st & SYS_STATUS_TXFRS) {
			dwt_write32bitreg(SYS_STATUS_ID, SYS_STATUS_ALL_TX);
			if (ts != NULL) {
				*ts = read_ts(true);
			}
			return 0;
		}
		int64_t rem = end - now_us();

		if (rem <= 0) {
			uwb_idle();
			return -ETIMEDOUT;
		}
		dw_port_wait((uint32_t)rem);
	}
}

/* Parse the header of a received frame; false if it is not ours. */
static bool parse(struct uwb_rx *rx)
{
	if (rx->len < UWB_HDR_LEN || rx->buf[0] != 0x41 || rx->buf[1] != 0x88 ||
	    get16(rx->buf + 3) != UWB_PAN) {
		return false;
	}
	rx->seq = rx->buf[2];
	rx->dst = get16(rx->buf + 5);
	rx->src = get16(rx->buf + 7);
	rx->type = rx->buf[9];
	rx->pl = rx->buf + UWB_HDR_LEN;
	rx->pl_len = rx->len - UWB_HDR_LEN;
	return true;
}

static int rx_common(struct uwb_rx *rx, uint32_t timeout_us, bool arm, bool any)
{
	int64_t end = now_us() + timeout_us;

	if (arm) {
		(void)dwt_rxenable(DWT_START_RX_IMMEDIATE);
	}
	for (;;) {
		uint32_t st = (uint32_t)dwt_read32bitreg(SYS_STATUS_ID);

		if (st & SYS_STATUS_ALL_TX) {
			/* A finished transmission left its event set; clear it
			 * so the level-triggered IRQ line can signal RX again.
			 */
			dwt_write32bitreg(SYS_STATUS_ID, SYS_STATUS_ALL_TX);
		}
		if (st & SYS_STATUS_RXFCG) {
			uint16_t n = (uint16_t)(dwt_read32bitreg(RX_FINFO_ID) & RX_FINFO_RXFLEN_MASK);

			dwt_write32bitreg(SYS_STATUS_ID, SYS_STATUS_ALL_RX_GOOD);
			if (n >= UWB_HDR_LEN + UWB_FCS_LEN) {
				rx->len = n - UWB_FCS_LEN;
				dwt_readrxdata(rx->buf, rx->len, 0);
				if (parse(rx) &&
				    (any || rx->dst == uwb_self.addr || rx->dst == UWB_BCAST) &&
				    rx->src != uwb_self.addr) {
					rx->ts = read_ts(false);
					return 0;
				}
			}
			(void)dwt_rxenable(DWT_START_RX_IMMEDIATE);
			continue;
		}
		if (st & RX_ERR_EVENTS) {
			dwt_write32bitreg(SYS_STATUS_ID, RX_ERR_EVENTS);
			dwt_rxreset();
			(void)dwt_rxenable(DWT_START_RX_IMMEDIATE);
			continue;
		}
		int64_t rem = end - now_us();

		if (rem <= 0) {
			uwb_idle();
			return -ETIMEDOUT;
		}
		dw_port_wait((uint32_t)rem);
	}
}

int uwb_rx(struct uwb_rx *rx, uint32_t timeout_us, bool arm)
{
	return rx_common(rx, timeout_us, arm, false);
}

int uwb_rx_any(struct uwb_rx *rx, uint32_t timeout_us, bool arm)
{
	return rx_common(rx, timeout_us, arm, true);
}

void uwb_read_diag(struct uwb_diag *d)
{
	dwt_rxdiag_t r;

	dwt_readdiagnostics(&r);
	d->fp_amp1 = r.firstPathAmp1;
	d->fp_amp2 = r.firstPathAmp2;
	d->fp_amp3 = r.firstPathAmp3;
	d->cir_pwr = r.maxGrowthCIR;
	d->pacc = r.rxPreamCount;
}

bool uwb_dstwr_mm(uint32_t ra, uint32_t rb, uint32_t da, uint32_t db, int32_t *mm)
{
	/* Every interval of a valid exchange is far below 2^31 units (33 ms),
	 * so the products fit in 63 bits.
	 */
	if ((ra | rb | da | db) & 0x80000000u) {
		return false;
	}
	int64_t num = (int64_t)((uint64_t)ra * rb) - (int64_t)((uint64_t)da * db);
	uint64_t den = (uint64_t)ra + rb + da + db;

	if (den == 0) {
		return false;
	}
	bool neg = num < 0;
	uint64_t mag = neg ? (uint64_t)-num : (uint64_t)num;
	uint64_t q = mag / den;
	uint64_t r = mag % den;
	/* q < 2^31 and r < den < 2^33 keep both products below 2^53. */
	uint64_t mm_e5 = q * MM_PER_DTU_E5 + (r * MM_PER_DTU_E5) / den;
	uint64_t v = (mm_e5 + 50000ULL) / 100000ULL;

	if (v > 1000000ULL) { /* more than 1 km: not a real exchange */
		return false;
	}
	*mm = neg ? -(int32_t)v : (int32_t)v;
	return true;
}
