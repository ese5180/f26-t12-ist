/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Exchange engine and the anchor/tag listen loop.
 *
 * All of this runs in the radio-owning thread (main). Boards do no floating
 * point: responders compute their own range with integer math for the
 * fleet metrics, and everything else (calibration, positions) is left to
 * the PC through the hub.
 */
#include <errno.h>
#include <string.h>
#include <zephyr/app_version.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/util.h>
#include "deca_device_api.h"
#include "deca_regs.h"
#include "fleet_management.h"
#include "motion.h"
#include "uwb_node.h"

#define ANT_DELAY_NOMINAL 16436
#define TRACKING_HOLD_MS 2000
#define TAG_POS_HOLD_MS 5000
#define PLAN_LEN(n) (7 + 2 * (n))
#define REPORT_LEN 22
#define HELLO_LEN UWB_HELLO_LEN

static int64_t last_ok_ms = -TRACKING_HOLD_MS;
static int64_t tag_pos_until; /* 0: none; INT64_MAX: keep */

static inline uint8_t all_mask(uint8_t n)
{
	return (uint8_t)((1u << n) - 1u);
}

uint8_t *exch_put_plan(uint8_t *p, const struct uwb_exch *x)
{
	p = put16(p, x->tm.resp_uus);
	p = put16(p, x->tm.slot_uus);
	p = put16(p, x->tm.final_uus);
	*p++ = x->n;
	for (int k = 0; k < x->n; k++) {
		p = put16(p, x->resp[k]);
	}
	return p;
}

bool exch_get_plan(const uint8_t *p, uint16_t len, struct uwb_exch *x)
{
	if (len < PLAN_LEN(0)) {
		return false;
	}
	x->tm.resp_uus = get16(p);
	x->tm.slot_uus = get16(p + 2);
	x->tm.final_uus = get16(p + 4);
	x->n = p[6];
	if (x->n == 0 || x->n > UWB_MAX_RESP || len < PLAN_LEN(x->n)) {
		return false;
	}
	for (int k = 0; k < x->n; k++) {
		x->resp[k] = get16(p + 7 + 2 * k);
	}
	return true;
}

int exch_slot(const struct uwb_exch *x, uint16_t addr)
{
	for (int k = 0; k < x->n; k++) {
		if (x->resp[k] == addr) {
			return k;
		}
	}
	return -1;
}

/* Window lengths in UUS, relative to POLL (or FINAL, for REPORT). */
static uint32_t resp_window(const struct uwb_exch *x)
{
	return x->tm.resp_uus + (uint32_t)x->n * x->tm.slot_uus;
}

static uint32_t final_offset(const struct uwb_exch *x)
{
	return resp_window(x) + x->tm.final_uus;
}

/* Optional RESP fields: the responder's motion flags, and from R0 (the hub,
 * answering a tracking tag) the schedule, a position and the gating state.
 */
static void parse_resp_extra(struct uwb_exch *x, int k, const struct uwb_rx *rx)
{
	const uint8_t *p = rx->pl;
	uint16_t left = rx->pl_len;

	x->resp_mf[k] = 0;
	if (left < 1) {
		return;
	}
	uint8_t flags = *p++;

	left--;
	if (flags & UWB_RESP_NEXT) {
		if (left < 4) {
			return;
		}
		if (k == 0) {
			x->next_uus = get32(p);
			x->have_next = true;
		}
		p += 4;
		left -= 4;
	}
	if (flags & UWB_RESP_POS) {
		if (left < 12) {
			return;
		}
		if (k == 0) {
			for (int i = 0; i < 3; i++) {
				x->pos[i] = (int32_t)get32(p + 4 * i);
			}
			x->have_pos = true;
		}
		p += 12;
		left -= 12;
	}
	if (flags & UWB_RESP_MOTION) {
		if (left < 1) {
			return;
		}
		x->resp_mf[k] = *p++;
		left--;
	}
	if ((flags & UWB_RESP_GATE) && left >= 6 && k == 0) {
		x->gate = p[0] != 0;
		x->gate_skip = p[1];
		x->gate_period = get32(p + 2);
		x->have_gate = true;
	}
}

static bool parse_final(struct uwb_exch *x, const struct uwb_rx *rx)
{
	const uint8_t *p = rx->pl;

	if (rx->pl_len < 10 || p[9] != x->n || rx->pl_len < 10 + 4 * x->n) {
		return false;
	}
	x->poll_tx = get32(p);
	x->final_tx = get32(p + 4);
	x->rxmask = p[8] & all_mask(x->n);
	for (int k = 0; k < x->n; k++) {
		x->resp_rx[k] = get32(p + 10 + 4 * k);
	}
	x->have_final = true;
	return true;
}

int exch_initiate(struct uwb_exch *x, uint64_t poll_at)
{
	uint8_t f[UWB_MAX_FRAME];
	struct uwb_rx rx;
	uint16_t len = uwb_frame_header(f, UWB_POLL, x->seq, UWB_BCAST);
	uint8_t *p = f + len;
	uint32_t wait_us = 2000;
	int rc = -ETIME;

	*p++ = x->poll_flags;
	p = exch_put_plan(p, x);
	len = (uint16_t)(p - f);
	x->have_poll = false;
	x->have_final = false;
	x->have_next = false;
	x->have_pos = false;
	x->have_gate = false;
	x->rxmask = 0;

	if (poll_at != 0) {
		wait_us += uwb_us_until(poll_at);
		rc = uwb_tx(f, len, poll_at, true);
	}
	if (rc) {
		/* Immediate POLL, or the scheduled time already passed. */
		rc = uwb_tx(f, len, 0, true);
	}
	if (rc) {
		return rc;
	}
	uint64_t ptx;

	rc = uwb_tx_done(&ptx, wait_us);
	if (rc) {
		return rc;
	}
	x->have_poll = true;
	x->poll_tx40 = ptx;
	x->poll_tx = (uint32_t)ptx;

	/* Collect the responses, one per slot, until the last slot ends. */
	uint64_t win_end = uwb_add_uus(ptx, resp_window(x));
	bool arm = false;

	while (x->rxmask != all_mask(x->n)) {
		uint32_t us = uwb_us_until(win_end);

		if (us == 0 || uwb_rx(&rx, us, arm) != 0) {
			break;
		}
		arm = true;
		if (rx.type != UWB_RESP || rx.seq != x->seq) {
			continue;
		}
		int k = exch_slot(x, rx.src);

		if (k < 0 || (x->rxmask & BIT(k))) {
			continue;
		}
		x->resp_rx[k] = (uint32_t)rx.ts;
		x->rxmask |= BIT(k);
		parse_resp_extra(x, k, &rx);
	}
	uwb_idle();

	/* FINAL at a fixed offset, carrying its own (predicted) TX time. */
	uint64_t final_at = uwb_add_uus(ptx, final_offset(x));
	uint64_t ftx = uwb_tx_stamp(final_at);

	len = uwb_frame_header(f, UWB_FINAL, x->seq, UWB_BCAST);
	p = f + len;
	p = put32(p, x->poll_tx);
	p = put32(p, (uint32_t)ftx);
	*p++ = x->rxmask;
	*p++ = x->n;
	for (int k = 0; k < x->n; k++) {
		p = put32(p, (x->rxmask & BIT(k)) ? x->resp_rx[k] : 0);
	}
	rc = uwb_tx(f, (uint16_t)(p - f), final_at, false);
	if (rc) {
		return rc;
	}
	x->final_tx = (uint32_t)ftx;
	x->final_ref = ftx;
	x->have_final = true;
	return uwb_tx_done(NULL, uwb_us_until(final_at) + 1500);
}

int exch_from_poll(struct uwb_exch *x, const struct uwb_rx *poll)
{
	if (poll->pl_len < 1 || !exch_get_plan(poll->pl + 1, poll->pl_len - 1, x)) {
		return -2;
	}
	x->seq = poll->seq;
	x->init = poll->src;
	x->poll_flags = poll->pl[0];
	return exch_slot(x, uwb_self.addr);
}

int exch_respond(struct uwb_exch *x, const struct uwb_rx *poll, int slot,
		 const uint8_t *resp_pl, uint8_t resp_len, bool report)
{
	uint8_t f[UWB_MAX_FRAME];
	struct uwb_rx rx;
	uint64_t prx = poll->ts;
	uint64_t at = uwb_add_uus(prx, x->tm.resp_uus + (uint32_t)slot * x->tm.slot_uus);
	uint16_t len = uwb_frame_header(f, UWB_RESP, x->seq, x->init);
	uint8_t *p = f + len;

	if (resp_pl != NULL && resp_len > 0 && resp_len <= UWB_MAX_PAYLOAD) {
		memcpy(p, resp_pl, resp_len);
		p += resp_len;
	} else {
		*p++ = 0; /* flags */
	}
	int rc = uwb_tx(f, (uint16_t)(p - f), at, true);

	if (rc) {
		return rc; /* too late for this slot */
	}
	uint64_t rtx;

	rc = uwb_tx_done(&rtx, uwb_us_until(at) + 1500);
	if (rc) {
		return rc;
	}
	x->poll_rx[slot] = (uint32_t)prx;
	x->resp_tx[slot] = (uint32_t)rtx;

	/* Wait for the FINAL; other responders' RESP frames are skipped. */
	uint64_t fin_end = uwb_add_uus(prx, final_offset(x) + x->tm.slot_uus);
	bool arm = false;

	for (;;) {
		uint32_t us = uwb_us_until(fin_end);

		if (us == 0 || uwb_rx(&rx, us, arm) != 0) {
			uwb_idle();
			return -ENOMSG;
		}
		arm = true;
		if (rx.type == UWB_FINAL && rx.src == x->init && rx.seq == x->seq &&
		    parse_final(x, &rx)) {
			break;
		}
	}
	x->final_rx[slot] = (uint32_t)rx.ts;
	x->final_ref = rx.ts;
	uwb_read_diag(&x->diag[slot]);
	x->repmask |= BIT(slot);
	if (!report) {
		return 0;
	}

	uint64_t rep_at = uwb_add_uus(rx.ts, x->tm.resp_uus + (uint32_t)slot * x->tm.slot_uus);
	const struct uwb_diag *d = &x->diag[slot];

	len = uwb_frame_header(f, UWB_REPORT, x->seq, UWB_BCAST);
	p = f + len;
	p = put16(p, x->init);
	p = put32(p, x->poll_rx[slot]);
	p = put32(p, x->resp_tx[slot]);
	p = put32(p, x->final_rx[slot]);
	p = put16(p, d->fp_amp1);
	p = put16(p, d->fp_amp2);
	p = put16(p, d->fp_amp3);
	p = put16(p, d->cir_pwr);
	p = put16(p, d->pacc);
	if (uwb_tx(f, (uint16_t)(p - f), rep_at, false) == 0) {
		(void)uwb_tx_done(NULL, uwb_us_until(rep_at) + 1500);
	}
	return 0;
}

void exch_collect(struct uwb_exch *x, uint8_t skip_mask)
{
	struct uwb_rx rx;
	uint8_t want = all_mask(x->n) & (uint8_t)~skip_mask;
	uint64_t end = uwb_add_uus(x->final_ref, resp_window(x));

	while ((x->repmask & want) != want) {
		uint32_t us = uwb_us_until(end);

		if (us == 0 || uwb_rx_any(&rx, us, true) != 0) {
			break;
		}
		if (rx.type != UWB_REPORT || rx.seq != x->seq || rx.pl_len < REPORT_LEN ||
		    get16(rx.pl) != x->init) {
			continue;
		}
		int k = exch_slot(x, rx.src);

		if (k < 0) {
			continue;
		}
		const uint8_t *p = rx.pl + 2;

		x->poll_rx[k] = get32(p);
		x->resp_tx[k] = get32(p + 4);
		x->final_rx[k] = get32(p + 8);
		x->diag[k].fp_amp1 = get16(p + 12);
		x->diag[k].fp_amp2 = get16(p + 14);
		x->diag[k].fp_amp3 = get16(p + 16);
		x->diag[k].cir_pwr = get16(p + 18);
		x->diag[k].pacc = get16(p + 20);
		x->repmask |= BIT(k);
	}
	uwb_idle();
}

int exch_observe(struct uwb_exch *x, const struct uwb_rx *poll)
{
	struct uwb_rx rx;
	uint64_t fin_end = uwb_add_uus(poll->ts, final_offset(x) + x->tm.slot_uus);

	for (;;) {
		uint32_t us = uwb_us_until(fin_end);

		if (us == 0 || uwb_rx_any(&rx, us, true) != 0) {
			uwb_idle();
			return -ENOMSG;
		}
		if (rx.type == UWB_FINAL && rx.src == x->init && rx.seq == x->seq &&
		    parse_final(x, &rx)) {
			break;
		}
	}
	x->final_ref = rx.ts;
	exch_collect(x, 0);
	return 0;
}

bool exch_range(const struct uwb_exch *x, int k, uint32_t iv[4], int32_t *mm)
{
	if (!x->have_final || !(x->rxmask & BIT(k)) || !(x->repmask & BIT(k))) {
		return false;
	}
	iv[0] = x->resp_rx[k] - x->poll_tx;     /* Ra: initiator round trip */
	iv[1] = x->final_rx[k] - x->resp_tx[k]; /* Rb: responder round trip */
	iv[2] = x->final_tx - x->resp_rx[k];    /* Da: initiator reply delay */
	iv[3] = x->resp_tx[k] - x->poll_rx[k];  /* Db: responder reply delay */
	return uwb_dstwr_mm(iv[0], iv[1], iv[2], iv[3], mm);
}

/* ---- Calibration, identity, metrics ---- */

void node_apply_calibration(void)
{
	struct fleet_uwb_cal cal;

	if (fleet_cal_get(&cal) == 0) {
		uwb_set_ant_delay(cal.ant_delay);
		uwb_self.cal_id = cal.cal_id;
	} else {
		uwb_set_ant_delay(ANT_DELAY_NOMINAL);
		uwb_self.cal_id = 0;
	}
	if (uwb_self.role != UWB_ROLE_TAG) {
		int32_t pos[3];

		if (fleet_cal_get_position(pos) == 0) {
			fleet_set_position_mm(pos[0], pos[1], pos[2]);
		} else {
			fleet_clear_position();
		}
	}
}

int node_identity(char *buf, size_t len)
{
	return snprintk(buf, len, "@I %04x %s %08x %u %u %u %s %d", uwb_self.addr,
			uwb_self.hwid_hex, (unsigned int)uwb_self.otp_ant_delay,
			(unsigned int)uwb_self.ant_delay, (unsigned int)CONFIG_TWR_RESP_UUS,
			(unsigned int)uwb_self.cal_id, CONFIG_TWR_ROLE_NAME, UWB_PROTO_VERSION);
}

uint16_t node_hello_payload(uint8_t *p)
{
	uint8_t *s = p;
	int32_t pos[3] = {0, 0, 0};
	bool has_pos = uwb_self.role != UWB_ROLE_TAG && fleet_cal_get_position(pos) == 0;

	*p++ = uwb_self.role;
	memcpy(p, uwb_self.hwid, sizeof(uwb_self.hwid));
	p += sizeof(uwb_self.hwid);
	p = put32(p, uwb_self.otp_ant_delay);
	p = put16(p, uwb_self.ant_delay);
	p = put32(p, uwb_self.cal_id);
	*p++ = has_pos ? 1 : 0;
	for (int i = 0; i < 3; i++) {
		p = put32(p, (uint32_t)pos[i]);
	}
	*p++ = UWB_PROTO_VERSION;
	*p++ = APP_VERSION_MAJOR;
	*p++ = APP_VERSION_MINOR;
	*p++ = APP_PATCHLEVEL;
	*p++ = motion_flags();
	return (uint16_t)(p - s);
}

void node_note_result(bool ok)
{
	int64_t now = k_uptime_get();

	if (ok) {
		last_ok_ms = now;
	}
	fleet_set_tracking_active(now - last_ok_ms < TRACKING_HOLD_MS);
}

/* ---- Anchor / tag behaviour ---- */

static void print_identity(void)
{
	char line[96];

	(void)node_identity(line, sizeof(line));
	printk("%s\n", line);
}

/* A tag holds the position the PC computed for it in RAM only, for
 * TAG_POS_HOLD_MS unless told to keep it.
 */
static void tag_set_position(const int32_t pos[3], bool keep)
{
	fleet_set_position_mm(pos[0], pos[1], pos[2]);
	tag_pos_until = keep ? INT64_MAX : k_uptime_get() + TAG_POS_HOLD_MS;
}

static void housekeeping(void)
{
	if (fleet_cal_take_change()) {
		node_apply_calibration();
		print_identity();
	}
	if (tag_pos_until != 0 && tag_pos_until != INT64_MAX && k_uptime_get() > tag_pos_until) {
		fleet_clear_position();
		tag_pos_until = 0;
	}
}

static void send_ack(const struct uwb_rx *rx, uint8_t what, int rc, uint16_t value)
{
	uint8_t f[UWB_HDR_LEN + 4];
	uint16_t len = uwb_frame_header(f, UWB_ACK, rx->seq, rx->src);
	uint8_t *p = f + len;

	*p++ = what;
	*p++ = (uint8_t)(int8_t)CLAMP(rc, -128, 127);
	p = put16(p, value);
	if (uwb_tx(f, (uint16_t)(p - f), 0, false) == 0) {
		(void)uwb_tx_done(NULL, 2000);
	}
}

/* DISCOVER: answer with HELLO in a pseudo-random slot (changes per round, so
 * two boards that collide once are unlikely to collide again).
 */
static void send_hello(const struct uwb_rx *rx)
{
	uint8_t f[UWB_HDR_LEN + HELLO_LEN];

	if (rx->pl_len < 6 || rx->pl[1] == 0) {
		return;
	}
	uint8_t round = rx->pl[0];
	uint8_t nslots = rx->pl[1];
	uint16_t slot_uus = get16(rx->pl + 2);
	uint16_t resp_uus = get16(rx->pl + 4);
	uint32_t h = ((uint32_t)uwb_self.addr * 2654435761u) ^ ((uint32_t)round * 40503u);
	uint32_t s = ((h >> 16) ^ h) % nslots;
	uint64_t at = uwb_add_uus(rx->ts, resp_uus + s * slot_uus);
	uint16_t len = uwb_frame_header(f, UWB_HELLO, rx->seq, rx->src);

	len += node_hello_payload(f + len);
	if (uwb_tx(f, len, at, false) == 0) {
		(void)uwb_tx_done(NULL, uwb_us_until(at) + 1500);
	}
}

static void handle_setcal(const struct uwb_rx *rx)
{
	if (rx->pl_len < 6) {
		return;
	}
	uint16_t delay = get16(rx->pl);
	uint32_t id = get32(rx->pl + 2);
	int rc = delay ? fleet_cal_set(delay, id) : fleet_cal_clear();

	if (delay == 0 && rc == -ENOENT) {
		rc = 0;
	}
	node_apply_calibration();
	send_ack(rx, UWB_SETCAL, rc, uwb_self.ant_delay);
}

static void handle_setpos(const struct uwb_rx *rx)
{
	if (rx->pl_len < 13) {
		return;
	}
	int32_t xyz[3];
	uint8_t fl = rx->pl[12];
	int rc = 0;

	for (int i = 0; i < 3; i++) {
		xyz[i] = (int32_t)get32(rx->pl + 4 * i);
	}
	if (fl & UWB_POS_CLEAR) {
		if (uwb_self.role != UWB_ROLE_TAG) {
			rc = fleet_cal_clear_position();
			if (rc == -ENOENT) {
				rc = 0;
			}
		}
		fleet_clear_position();
		tag_pos_until = 0;
	} else if (uwb_self.role == UWB_ROLE_TAG) {
		if (fl & UWB_POS_STORE) {
			rc = -EPERM; /* a tag's position is never stored */
		}
		tag_set_position(xyz, (fl & UWB_POS_KEEP) != 0);
	} else {
		if (fl & UWB_POS_STORE) {
			rc = fleet_cal_set_position(xyz);
		}
		fleet_set_position_mm(xyz[0], xyz[1], xyz[2]);
	}
	if (fl & UWB_POS_HEARTBEAT) {
		fleet_capture_heartbeat();
	}
	if (fl & (UWB_POS_STORE | UWB_POS_CLEAR)) {
		send_ack(rx, UWB_SETPOS, rc, 0);
	}
}

#if defined(CONFIG_TWR_LP_DW_SLEEP)
/* Shortest gap worth a deep sleep: the wake-up, plus margin for the CPU's
 * own wake-up and the delayed-TX set-up.
 */
#define LP_MIN_SLEEP_US (UWB_WAKE_US + 5000)
#define LP_TX_LEAD_US 800

/* `uwb sleeptest`: run by the radio thread, requested from the shell. */
static atomic_t sleeptest_req;
static atomic_t sleeptest_ms;

void node_request_sleeptest(uint32_t cycles, uint32_t sleep_ms)
{
	atomic_set(&sleeptest_ms, (atomic_val_t)sleep_ms);
	atomic_set(&sleeptest_req, (atomic_val_t)cycles);
}

/* Each cycle: sleep, wake, then check the chip ID and that the PHY
 * configuration and antenna delay came back. @L lines are machine-readable
 * for the HIL scripts (tools/ppk2_profile.py, Saleae checks).
 */
static void run_sleeptest(void)
{
	uint32_t n = (uint32_t)atomic_set(&sleeptest_req, 0);
	uint32_t ms = (uint32_t)atomic_get(&sleeptest_ms);
	uint32_t bad = 0;
	uint32_t ref_chan = (uint32_t)dwt_read32bitreg(CHAN_CTRL_ID);
	uint16_t ref_ant = (uint16_t)dwt_read16bitoffsetreg(TX_ANTD_ID, 0);
	uint32_t fail0 = uwb_lp.wake_fail;

	printk("@L start %u %u\n", (unsigned int)n, (unsigned int)ms);
	for (uint32_t i = 0; i < n; i++) {
		uwb_sleep();
		k_msleep((int32_t)ms);
		if (uwb_wake() != 0) {
			bad = n - i;
			break;
		}
		if (dwt_readdevid() != 0xdeca0130U ||
		    (uint32_t)dwt_read32bitreg(CHAN_CTRL_ID) != ref_chan ||
		    (uint16_t)dwt_read16bitoffsetreg(TX_ANTD_ID, 0) != ref_ant) {
			bad++;
		}
	}
	printk("@L done %u %u %u %u %u\n", (unsigned int)n, (unsigned int)bad,
	       (unsigned int)(uwb_lp.wake_fail - fail0), (unsigned int)uwb_lp.wake_us_last,
	       (unsigned int)uwb_lp.wake_us_max);
}
#endif

static inline int64_t cpu_us(void)
{
	return (int64_t)k_ticks_to_us_floor64((uint64_t)k_uptime_ticks());
}

/* Tag, gating on and still: wait for motion until the last allowed slot.
 * Slot j starts at t0 + us + j * slot_us; lead is how long before a slot the
 * tag must decide (the DW1000 wake-up). Returns the slot to poll in: skip,
 * or the first one still reachable after an accelerometer interrupt.
 */
static uint32_t still_wait(int64_t t0, uint32_t us, uint32_t slot_us, uint32_t skip,
			   uint32_t lead)
{
	int64_t last = t0 + us + (int64_t)skip * slot_us - lead;
	int64_t now = cpu_us();

	if (now >= last || !motion_wait(K_USEC(last - now))) {
		return skip;
	}
	now = cpu_us();
	for (uint32_t j = 0; j < skip; j++) {
		if (t0 + us + (int64_t)j * slot_us - lead > now) {
			return j;
		}
	}
	return skip;
}

/* Tag: wait for the POLL slot at DW1000 time `at`, or, with skip > 0, for
 * the slot skip periods later unless motion comes first. With low power the
 * DW1000 sleeps through the wait; its clock restarts from zero at wake-up,
 * so the CPU's 32 kHz clock carries the schedule (over one second the two
 * crystals drift apart by a few tens of microseconds at most). Returns the
 * POLL time, 0 for "send at once" if the wake-up ran late, or UINT64_MAX if
 * the DW1000 did not come back.
 */
static uint64_t tag_wait(uint64_t at, uint32_t skip, uint32_t period_uus)
{
	uint32_t us = uwb_us_until(at);
	uint32_t slot_us = uwb_uus_to_us(period_uus);
	int64_t t0 = cpu_us();
	uint32_t j = 0;

#if defined(CONFIG_TWR_LP_DW_SLEEP)
	if ((uint64_t)us + (uint64_t)skip * slot_us > LP_MIN_SLEEP_US) {
		uwb_sleep();
		if (skip) {
			j = still_wait(t0, us, slot_us, skip, LP_MIN_SLEEP_US);
		}
		int64_t target = t0 + us + (int64_t)j * slot_us;
		int64_t w = target - UWB_WAKE_US - cpu_us();

		if (w > 0) {
			k_usleep((int32_t)w);
		}
		if (uwb_wake() != 0) {
			return UINT64_MAX;
		}
		int64_t left = target - cpu_us();

		if (left < LP_TX_LEAD_US) {
			return 0;
		}
		return uwb_add_us(uwb_now(), (uint32_t)left);
	}
#endif
	if (skip) {
		j = still_wait(t0, us, slot_us, skip, 3000);
		at = uwb_add_uus(at, j * period_uus);
		us = uwb_us_until(at);
	}
	if (us > 1500) {
		k_usleep((int32_t)(us - 1500));
	}
	return at;
}

/* Tag: tracking scheduled by the hub. Each of the hub's responses says when
 * to poll next; between polls the DW1000 is idle (about 13 mA instead of
 * 134 mA receiving) or asleep, and the CPU sleeps. Two polls in a row
 * without the hub's answer, or a "next = 0", end tracking and the tag
 * listens again.
 *
 * Motion gating (MOT-09): with the hub's gating on and the tag still, the
 * POLL says "still" and the tag leaves out the next `skip` slots the hub
 * allowed (about CONFIG_TWR_MOTION_STILL_PERIOD_MS between polls), coming
 * back in the first reachable slot after an accelerometer interrupt. The
 * end of the session turns gating off (MOT-08).
 */
static void tag_track(const struct uwb_exch *plan)
{
	struct uwb_exch x;
	uint32_t period = 0;
	uint8_t miss = 0;
	uint8_t seq = plan->seq;
	uint64_t at = 0;
	uint8_t skip = 0;
	uint32_t grid = 0;

	for (;;) {
		x = *plan;
		x.seq = seq++;
		/* Decide at POLL time; an interrupt from here on ends the wait. */
		motion_wait_reset();
		bool still = skip != 0 && miss == 0 && motion_gated() && !motion_moving();

		x.poll_flags = motion_flags() | (still ? UWB_MF_STILL : 0);
		int rc = exch_initiate(&x, at);
		bool ok = rc == 0 && x.rxmask != 0;

		if (!ok || x.rxmask != all_mask(x.n)) {
			fleet_record_uwb_failure();
		}
		node_note_result(ok);
		if (x.have_next) {
			miss = 0;
			if (x.next_uus == 0) {
				break;
			}
			period = x.next_uus;
		} else if (++miss >= 2 || period == 0) {
			break;
		}
		if (x.have_gate) {
			motion_set_gating(x.gate, false);
			skip = x.gate ? x.gate_skip : 0;
			grid = x.gate_period;
		}
		if (x.have_pos) {
			tag_set_position(x.pos, false);
		}
		housekeeping();
		uwb_idle();
		if (!x.have_poll) {
			break;
		}
		/* Without the hub's answer it may not have seen "still": no skip. */
		bool skipping = still && x.have_next && grid != 0;

		at = tag_wait(uwb_add_uus(x.poll_tx40, period), skipping ? skip : 0, grid);
		if (at == UINT64_MAX) {
			break; /* DW1000 lost */
		}
	}
	uwb_idle();
	motion_set_gating(false, false);
}

static void handle_cmd(const struct uwb_rx *rx)
{
	struct uwb_exch x;

	memset(&x, 0, sizeof(x));
	if (rx->pl_len < 1 || !exch_get_plan(rx->pl + 1, rx->pl_len - 1, &x)) {
		return;
	}
	x.seq = rx->seq;
	x.init = uwb_self.addr;
	x.poll_flags = motion_flags();
	if (rx->pl[0] == UWB_CMD_TRACK && uwb_self.role == UWB_ROLE_TAG) {
		tag_track(&x);
		return;
	}
	int rc = exch_initiate(&x, 0);

	node_note_result(rc == 0 && x.rxmask != 0);
}

static void handle_poll(const struct uwb_rx *rx)
{
	struct uwb_exch x;

	memset(&x, 0, sizeof(x));
	int slot = exch_from_poll(&x, rx);

	if (slot < 0) {
		return; /* not named in this exchange */
	}
	uint32_t iv[4];
	int32_t mm;
	uint8_t pl[2] = { UWB_RESP_MOTION, motion_flags() };
	bool ok = exch_respond(&x, rx, slot, pl, pl[1] ? 2 : 0, true) == 0 &&
		  exch_range(&x, slot, iv, &mm);

	if (ok) {
		fleet_record_uwb_range_mm(mm);
	} else {
		fleet_record_uwb_failure();
	}
	node_note_result(ok);
}

#if defined(CONFIG_TWR_MOTION)
/* MOTION from the hub: gating on or off (MOT-07); acknowledged if unicast,
 * with -ENODEV if there is no sensor (gating then stays off).
 */
static void handle_motion(const struct uwb_rx *rx)
{
	if (rx->pl_len < 1) {
		return;
	}
	bool unicast = rx->dst == uwb_self.addr;

	motion_set_gating(rx->pl[0] != 0, unicast);
	if (unicast) {
		uint8_t mf = motion_flags();

		send_ack(rx, UWB_MOTION, mf ? 0 : -ENODEV, mf);
	}
}
#endif

void node_run(void)
{
	struct uwb_rx rx;

	node_apply_calibration();
	print_identity();
	for (;;) {
		housekeeping();
#if defined(CONFIG_TWR_LP_DW_SLEEP)
		if (atomic_get(&sleeptest_req) != 0) {
			run_sleeptest();
		}
#endif
		if (uwb_rx(&rx, 100000, true) != 0) {
			node_note_result(false);
			continue;
		}
		switch (rx.type) {
		case UWB_POLL:
			handle_poll(&rx);
			break;
		case UWB_CMD:
			if (rx.dst == uwb_self.addr) {
				handle_cmd(&rx);
			}
			break;
		case UWB_DISCOVER:
			send_hello(&rx);
			break;
		case UWB_SETCAL:
			if (rx.dst == uwb_self.addr) {
				handle_setcal(&rx);
			}
			break;
		case UWB_SETPOS:
			if (rx.dst == uwb_self.addr) {
				handle_setpos(&rx);
			}
			break;
#if defined(CONFIG_TWR_MOTION)
		case UWB_MOTION:
			handle_motion(&rx); /* to this board or broadcast */
			break;
#endif
		default:
			break;
		}
	}
}
