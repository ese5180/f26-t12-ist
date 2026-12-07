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
#include <zephyr/sys/util.h>
#include "deca_device_api.h"
#include "deca_regs.h"
#include "fleet_management.h"
#ifdef CONFIG_TWR_GUIDE
#include "leds.h"
#endif
#include "mark_button.h"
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
	if (flags & UWB_RESP_GATE) {
		if (left < 6) {
			return;
		}
		if (k == 0) {
			x->gate = p[0] != 0;
			x->gate_skip = p[1];
			x->gate_period = get32(p + 2);
			x->have_gate = true;
		}
		p += 6;
		left -= 6;
	}
	if (flags & UWB_RESP_LP) {
		if (left < 1) {
			return;
		}
		if (k == 0) {
			x->lp_sleep = p[0] != 0;
			x->have_lp = true;
		}
		p += 1;
		left -= 1;
	}
	if (flags & UWB_RESP_GUIDE) {
		if (left < 1) {
			return;
		}
		if (k == 0) {
			x->guide = p[0];
			x->have_guide = true;
		}
		/* Last field, nothing follows: do not advance p/left. A field
		 * added after this one must advance them here first (see LP).
		 */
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
	x->have_lp = false;
	x->have_guide = false;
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

/* ---- Anchor low power schedule (UWB_SCHED), shared with the hub ---- */

uint8_t *sched_put(uint8_t *p, const struct uwb_sched *s)
{
	*p++ = s->op;
	*p++ = s->epoch;
	p = put32(p, s->period_uus);
	p = put16(p, s->win_pre_uus);
	p = put16(p, s->win_post_uus);
	p = put16(p, s->sync_every);
	p = put32(p, s->sync_off_uus);
	p = put32(p, s->lease_ms);
	p = put16(p, s->resp_uus);
	p = put16(p, s->slot_uus);
	p = put32(p, (uint32_t)s->ref_uus);
	*p++ = s->n;
	for (int i = 0; i < s->n; i++) {
		p = put32(p, s->off_uus[i]);
	}
	*p++ = s->na;
	for (int i = 0; i < s->na; i++) {
		p = put16(p, s->anchor[i]);
	}
	return p;
}

bool sched_parse(const uint8_t *p, uint16_t len, struct uwb_sched *s)
{
	const uint8_t *end = p + len;

	if (len < 29) {
		return false;
	}
	s->op = p[0];
	s->epoch = p[1];
	s->period_uus = get32(p + 2);
	s->win_pre_uus = get16(p + 6);
	s->win_post_uus = get16(p + 8);
	s->sync_every = get16(p + 10);
	s->sync_off_uus = get32(p + 12);
	s->lease_ms = get32(p + 16);
	s->resp_uus = get16(p + 20);
	s->slot_uus = get16(p + 22);
	s->ref_uus = (int32_t)get32(p + 24);
	s->n = p[28];
	p += 29;
	if (s->n > UWB_SCHED_MAX_SLOTS || end - p < 4 * s->n + 1) {
		return false;
	}
	for (int i = 0; i < s->n; i++, p += 4) {
		s->off_uus[i] = get32(p);
	}
	s->na = *p++;
	if (s->na > UWB_SCHED_MAX_ANCHORS || end - p < 2 * s->na) {
		return false;
	}
	for (int i = 0; i < s->na; i++, p += 2) {
		s->anchor[i] = get16(p);
	}
	if (s->op == UWB_SCHED_RUN &&
	    (s->n == 0 || s->period_uus == 0 || s->sync_every == 0 || s->lease_ms == 0)) {
		return false;
	}
	return true;
}

/* ---- Idle sleep (UWB_SLEEP / UWB_WAKE), shared with the hub ---- */

uint8_t *sleep_put(uint8_t *p, const struct uwb_sleep_req *s)
{
	p = put16(p, s->interval_ms);
	p = put16(p, s->listen_us);
	p = put16(p, s->resp_uus);
	p = put16(p, s->slot_uus);
	*p++ = s->na;
	for (int i = 0; i < s->na; i++) {
		p = put16(p, s->addr[i]);
	}
	return p;
}

bool sleep_parse(const uint8_t *p, uint16_t len, struct uwb_sleep_req *s)
{
	if (len < 9) {
		return false;
	}
	s->interval_ms = get16(p);
	s->listen_us = get16(p + 2);
	s->resp_uus = get16(p + 4);
	s->slot_uus = get16(p + 6);
	s->na = p[8];
	if (s->interval_ms < UWB_SLEEP_MIN_MS || s->interval_ms > UWB_SLEEP_MAX_MS || s->na == 0 ||
	    s->na > UWB_SLEEP_MAX_BOARDS || len < 9 + 2 * s->na) {
		return false;
	}
	for (int i = 0; i < s->na; i++) {
		s->addr[i] = get16(p + 9 + 2 * i);
	}
	return true;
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

/* ACK at DW1000 time at (0: at once). */
static void send_ack_at(const struct uwb_rx *rx, uint8_t what, int rc, uint16_t value,
			uint64_t at)
{
	uint8_t f[UWB_HDR_LEN + 4];
	uint16_t len = uwb_frame_header(f, UWB_ACK, rx->seq, rx->src);
	uint8_t *p = f + len;

	*p++ = what;
	*p++ = (uint8_t)(int8_t)CLAMP(rc, -128, 127);
	p = put16(p, value);
	if (uwb_tx(f, (uint16_t)(p - f), at, false) == 0) {
		(void)uwb_tx_done(NULL, (at ? uwb_us_until(at) : 0) + 2000);
	}
}

static void send_ack(const struct uwb_rx *rx, uint8_t what, int rc, uint16_t value)
{
	send_ack_at(rx, what, rc, value, 0);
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

/* `uwb sleeptest`: requested from the shell, run by the radio thread. One
 * writer each (single-core: a volatile word is enough); the cycle count is
 * written last, so the radio thread never sees it before the sleep time.
 */
static volatile uint32_t sleeptest_req;
static volatile uint32_t sleeptest_ms;

void node_request_sleeptest(uint32_t cycles, uint32_t sleep_ms)
{
	sleeptest_ms = sleep_ms;
	compiler_barrier();
	sleeptest_req = cycles;
}

/* Each cycle: sleep, wake, then check the chip ID and that the PHY
 * configuration and antenna delay came back. @L lines are machine-readable
 * for the HIL scripts (tools/ppk2_profile.py, Saleae checks).
 */
static void run_sleeptest(void)
{
	uint32_t n = sleeptest_req;
	uint32_t ms = sleeptest_ms;

	sleeptest_req = 0;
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
static uint64_t tag_wait(uint64_t at, uint32_t skip, uint32_t period_uus, bool sleep)
{
	uint32_t us = uwb_us_until(at);
	uint32_t slot_us = uwb_uus_to_us(period_uus);
	int64_t t0 = cpu_us();
	uint32_t j = 0;

	ARG_UNUSED(sleep);
#if defined(CONFIG_TWR_LP_DW_SLEEP)
	if (sleep && (uint64_t)us + (uint64_t)skip * slot_us > LP_MIN_SLEEP_US) {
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
/* Tag low power as the hub last set it (TRACK CMD, UWB_RESP_LP): on unless
 * the hub turned it off. Only builds with CONFIG_TWR_LP_DW_SLEEP can sleep.
 */
static bool tag_lp = true;

#ifdef CONFIG_TWR_GUIDE
/* Guidance dark timeout. Dark means "on the mark", so it must never also mean
 * "nobody is telling me anything": no guidance byte for GUIDE_DARK_MS turns
 * every LED off. 2.5 s is deliberate. A gated, still tag polls once a second
 * and guidance only rides in the hub's answer to a poll, so the interval is
 * about 1 s just when the crew stop to read the LEDs; SRS-03 already allows
 * such a tag 1.5 s before its position is stale, and 2.5 s clears that. Do not
 * shorten it.
 *
 * The check is a delayable work item on the system workqueue, so the radio
 * thread only pays for a timestamp and k_work_reschedule() per byte, and it
 * fires while the DW1000 sleeps or the tag is idle between polls. The handler
 * re-checks the timestamp so a byte that lands as the work runs is not lost.
 */
#define GUIDE_DARK_MS 2500

/* guide_lock makes "stamp + leds_set" (radio thread) and "age check + leds_off"
 * (workqueue) each atomic against the other, so a stale check can never
 * darken the LEDs after a fresh byte was shown: dark must not be wrong.
 */
static struct k_spinlock guide_lock;
static uint32_t guide_last_ms;
static void guide_dark_fn(struct k_work *w);
static K_WORK_DELAYABLE_DEFINE(guide_dark_work, guide_dark_fn);

static void guide_dark_fn(struct k_work *w)
{
	k_spinlock_key_t key = k_spin_lock(&guide_lock);
	uint32_t age = k_uptime_get_32() - guide_last_ms;

	if (age >= GUIDE_DARK_MS) {
		leds_off();
	} else {
		k_work_reschedule(&guide_dark_work, K_MSEC(GUIDE_DARK_MS - age));
	}
	k_spin_unlock(&guide_lock, key);
}

static void guide_apply(uint8_t state)
{
	k_spinlock_key_t key = k_spin_lock(&guide_lock);

	guide_last_ms = k_uptime_get_32();
	leds_set(state);
	k_spin_unlock(&guide_lock, key);
	k_work_reschedule(&guide_dark_work, K_MSEC(GUIDE_DARK_MS));
}

/* End of the tracking session: dark now, and no timeout left pending. */
static void guide_end(void)
{
	k_work_cancel_delayable(&guide_dark_work);
	leds_off();
}
#endif

static void tag_track(const struct uwb_exch *plan)
{
	struct uwb_exch x;
	uint32_t period = 0;
	uint8_t miss = 0;
	uint8_t seq = plan->seq;
	uint64_t at = 0;
	uint8_t skip = 0;
	uint32_t grid = 0;

	/* A press made before this session is stale: the prop may have moved. */
	mark_clear();
	for (;;) {
		x = *plan;
		x.seq = seq++;
		/* Decide at POLL time; an interrupt from here on ends the wait. */
		motion_wait_reset();
		bool still = skip != 0 && miss == 0 && motion_gated() && !motion_moving();

		uint32_t mark = mark_peek();

		x.poll_flags = motion_flags() | (mark ? UWB_MF_MARK : 0) | (still ? UWB_MF_STILL : 0) |
			       ((IS_ENABLED(CONFIG_TWR_LP_DW_SLEEP) && tag_lp) ? UWB_MF_LP : 0);
		int rc = exch_initiate(&x, at);

		/* One press, one report: clear it only once the POLL went out. */
		if (x.have_poll) {
			mark_consume(mark);
		}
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
		if (x.have_lp) {
			tag_lp = x.lp_sleep;
		}
		if (x.have_pos) {
			tag_set_position(x.pos, false);
		}
#ifdef CONFIG_TWR_GUIDE
		if (x.have_guide) {
			guide_apply(x.guide);
		}
#endif
		housekeeping();
		uwb_idle();
		if (!x.have_poll) {
			break;
		}
		/* Without the hub's answer it may not have seen "still": no skip. */
		bool skipping = still && x.have_next && grid != 0;

		at = tag_wait(uwb_add_uus(x.poll_tx40, period), skipping ? skip : 0, grid, tag_lp);
		if (at == UINT64_MAX) {
			break; /* DW1000 lost */
		}
	}
	uwb_idle();
	motion_set_gating(false, false);
#ifdef CONFIG_TWR_GUIDE
	guide_end();
#endif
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
		if (rx->pl_len > 1 + PLAN_LEN(x.n)) {
			tag_lp = (rx->pl[1 + PLAN_LEN(x.n)] & UWB_TRACK_LP) != 0;
		}
		tag_track(&x);
		return;
	}
	int rc = exch_initiate(&x, 0);

	node_note_result(rc == 0 && x.rxmask != 0);
}

/* Answer a POLL that names this board; false if it does not. */
static bool handle_poll(const struct uwb_rx *rx)
{
	struct uwb_exch x;

	memset(&x, 0, sizeof(x));
	int slot = exch_from_poll(&x, rx);

	if (slot < 0) {
		return false; /* not named in this exchange */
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
	return true;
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

#if defined(CONFIG_TWR_LP_ANCHOR_SYNC)
/* ---- Anchor low power: receive only in the hub's windows ----
 *
 * The DW1000's clock stops in deep sleep, so, as for the tag, the schedule
 * lives on the CPU's 32 kHz clock. Each SCHED maps the hub's period start
 * onto it. Between re-syncs the mapping is kept by a rate estimate (from
 * the drift between consecutive re-syncs) and nudged by every POLL that
 * arrives close to its slot. The guard around each window grows with the
 * time since the last fix: 100 ppm before a rate estimate, 10 ppm after.
 */
#define ASY_POLL_FIX_US 400   /* POLLs this close to their slot correct the mapping */
#define ASY_SYNC_WIN_US 300   /* extra half-width of the re-sync window */
#define ASY_GUARD_MAX_US 20000
#define ASY_RATE_MAX_PPB 200000

struct asy {
	struct uwb_sched s;
	uint16_t hub;
	int me;            /* ACK slot */
	int64_t start;     /* CPU us of the hub's period start */
	int64_t ref_at;    /* CPU us the last SCHED arrived */
	int64_t last_fix;  /* last SCHED or corrected POLL */
	int64_t lease_end;
	int64_t corr;      /* POLL corrections since the last SCHED */
	int32_t rate_ppb;  /* CPU clock minus hub clock */
	bool have_rate;
	uint32_t k;        /* next tag slot: period k, slot i */
	uint8_t i;
	uint32_t sync_m;   /* next re-sync: sync_m sync intervals after start */
};

static uint64_t uus_to_us64(uint64_t uus)
{
	return uus * 655360ULL / 638976ULL;
}

/* CPU time of the DW1000 timestamp ts (same wake-up). */
static int64_t rx_cpu_us(uint64_t ts)
{
	int64_t c = cpu_us();
	int64_t d = uwb_diff(uwb_now(), ts);

	return c - d * 10 / 638976;
}

/* CPU time of hub_us after the period start. */
static int64_t asy_at(const struct asy *a, uint64_t hub_us)
{
	return a->start + (int64_t)hub_us + (int64_t)hub_us * a->rate_ppb / 1000000000LL;
}

static uint64_t asy_slot(const struct asy *a)
{
	return uus_to_us64((uint64_t)a->k * a->s.period_uus + a->s.off_uus[a->i]);
}

static uint64_t asy_sync(const struct asy *a, uint32_t m)
{
	return uus_to_us64((uint64_t)m * a->s.sync_every * a->s.period_uus + a->s.sync_off_uus);
}

static int64_t asy_guard(const struct asy *a, int64_t now)
{
	int64_t g = 200 + (now - a->last_fix) * (a->have_rate ? 10 : 100) / 1000000;

	return MIN(g, ASY_GUARD_MAX_US);
}

static void asy_next_slot(struct asy *a)
{
	if (++a->i >= a->s.n) {
		a->i = 0;
		a->k++;
	}
}

/* SCHED (op RUN) addressed to this anchor? Returns its ACK slot or -1. */
static int sched_slot(const struct uwb_sched *s)
{
	for (int j = 0; j < s->na; j++) {
		if (s->anchor[j] == uwb_self.addr) {
			return j;
		}
	}
	return -1;
}

/* Take a SCHED received at CPU time rx_cpu. A re-sync of the same session
 * (an expected re-sync time within reach) updates the rate estimate and
 * returns the drift; anything else starts the mapping afresh.
 */
static int32_t asy_adopt(struct asy *a, const struct uwb_sched *s, int me, int64_t rx_cpu,
			 bool resync)
{
	int32_t drift = 0;

	if (resync && s->epoch == a->s.epoch && s->ref_uus >= 0) {
		/* Which re-sync is this? (one or more may have been missed) */
		int64_t iv = (int64_t)uus_to_us64((uint64_t)a->s.sync_every * a->s.period_uus);
		int64_t base = asy_at(a, (uint64_t)s->ref_uus);
		int64_t m = iv > 0 ? (rx_cpu - base + iv / 2) / iv : 0;

		if (m >= 1) {
			int64_t expect = asy_at(a, uus_to_us64((uint64_t)m * a->s.sync_every *
							       a->s.period_uus) +
							  uus_to_us64((uint64_t)s->ref_uus));
			int64_t d = rx_cpu - expect;
			int64_t span = rx_cpu - a->ref_at;

			drift = (int32_t)CLAMP(d, -32768, 32767);
			if (span > 100000 && d > -ASY_GUARD_MAX_US && d < ASY_GUARD_MAX_US) {
				int64_t r = a->rate_ppb + (d + a->corr) * 1000000000LL / span;

				a->rate_ppb = (int32_t)CLAMP(r, -ASY_RATE_MAX_PPB, ASY_RATE_MAX_PPB);
				a->have_rate = true;
			}
			uwb_lp.drift_us_last = drift;
			uwb_lp.drift_us_max = MAX(uwb_lp.drift_us_max, (uint32_t)(drift < 0 ? -drift : drift));
		}
	}
	int64_t ref_us = s->ref_uus >= 0 ? (int64_t)uus_to_us64((uint64_t)s->ref_uus)
					 : -(int64_t)uus_to_us64((uint64_t)-(int64_t)s->ref_uus);

	a->s = *s;
	a->me = me;
	a->start = rx_cpu - ref_us;
	a->ref_at = rx_cpu;
	a->last_fix = rx_cpu;
	a->lease_end = rx_cpu + (int64_t)s->lease_ms * 1000;
	a->corr = 0;
	a->k = 0;
	a->i = 0;
	a->sync_m = 1;
	uwb_lp.syncs++;
	return drift;
}

static void asy_ack(const struct uwb_rx *rx, const struct asy *a, int32_t drift)
{
	uint8_t f[UWB_HDR_LEN + UWB_SCHED_ACK_LEN];
	uint16_t len = uwb_frame_header(f, UWB_ACK, rx->seq, rx->src);
	uint8_t *p = f + len;
	uint64_t at = uwb_add_uus(rx->ts, a->s.resp_uus + (uint32_t)a->me * a->s.slot_uus);

	*p++ = UWB_SCHED;
	*p++ = 0;
	p = put16(p, (uint16_t)(int16_t)drift);
	p = put32(p, uwb_lp.windows);
	p = put32(p, uwb_lp.polls);
	p = put16(p, (uint16_t)MIN(uwb_lp.wake_fail, 0xffffU));
	p = put16(p, (uint16_t)MIN(uwb_lp.lease_exp, 0xffffU));
	if (uwb_tx(f, (uint16_t)(p - f), at, false) == 0) {
		(void)uwb_tx_done(NULL, uwb_us_until(at) + 1500);
	}
}

/* Wait until CPU time t with the DW1000 asleep if the gap allows, idle
 * otherwise. False if the DW1000 did not come back.
 */
static bool asy_wait(int64_t t)
{
	int64_t gap = t - cpu_us();

	if (gap > LP_MIN_SLEEP_US) {
		uwb_sleep();
		k_usleep((int32_t)(gap - UWB_WAKE_US));
		return uwb_wake() == 0;
	}
	if (gap > 0) {
		k_usleep((int32_t)gap);
	}
	return true;
}

/* Synced to the hub: from the SCHED in rx until the hub ends the session,
 * its re-syncs stop (lease), or the DW1000 is lost. Then the anchor
 * receives all the time again (node_run).
 */
static void anchor_synced(const struct uwb_rx *first, const struct uwb_sched *s0, int me)
{
	struct asy a;
	struct uwb_rx rx;
	struct uwb_sched s;

	memset(&a, 0, sizeof(a));
	a.hub = first->src;
	(void)asy_adopt(&a, s0, me, rx_cpu_us(first->ts), false);
	asy_ack(first, &a, 0);
	uwb_idle();
	printk("@L sync 1 %04x %u\n", a.hub, (unsigned int)a.s.epoch);

	const char *why = "end";

	for (;;) {
		housekeeping();
		int64_t now = cpu_us();

		if (now > a.lease_end) {
			uwb_lp.lease_exp++;
			why = "lease";
			break;
		}
		int64_t g = asy_guard(&a, now);
		int64_t pre = (int64_t)uwb_uus_to_us(a.s.win_pre_uus) + g;
		int64_t post = (int64_t)uwb_uus_to_us(a.s.win_post_uus) + g;
		int64_t slot = asy_at(&a, asy_slot(&a));

		while (slot + post < now) { /* windows already over */
			asy_next_slot(&a);
			slot = asy_at(&a, asy_slot(&a));
		}
		int64_t sy = asy_at(&a, asy_sync(&a, a.sync_m));

		while (sy + g + ASY_SYNC_WIN_US < now) {
			a.sync_m++; /* missed a re-sync */
			sy = asy_at(&a, asy_sync(&a, a.sync_m));
		}
		/* The earlier window, merged with the other one if they overlap. */
		int64_t t_ws = slot - pre;
		int64_t t_we = slot + post;
		int64_t s_ws = sy - g - ASY_SYNC_WIN_US;
		int64_t s_we = sy + g + ASY_SYNC_WIN_US;
		bool want_tag = t_ws <= s_ws || t_ws < s_we;
		bool want_sync = s_ws < t_ws || s_ws < t_we;
		int64_t ws = MIN(want_tag ? t_ws : INT64_MAX, want_sync ? s_ws : INT64_MAX);
		int64_t we = MAX(want_tag ? t_we : 0, want_sync ? s_we : 0);
		bool was_tag = want_tag;
		bool was_sync = want_sync;
		bool adopted = false;
		bool polled = false;
		bool end = false;

		if (!asy_wait(ws)) {
			why = "dw1000";
			break;
		}
		uwb_lp.windows++;
		for (bool arm = true; want_tag || want_sync; arm = true) {
			int64_t left = we - cpu_us();

			if (left <= 0 || uwb_rx(&rx, (uint32_t)left, arm) != 0) {
				break;
			}
			if (rx.type == UWB_POLL) {
				int64_t prx = rx_cpu_us(rx.ts);

				if (handle_poll(&rx)) {
					int64_t err = prx - slot;

					uwb_lp.polls++;
					polled = true;
					want_tag = false;
					if (was_tag && err > -ASY_POLL_FIX_US && err < ASY_POLL_FIX_US) {
						a.start += err / 2;
						a.corr += err / 2;
						a.last_fix = prx;
					}
				}
			} else if (rx.type == UWB_SCHED && rx.src == a.hub &&
				   (rx.dst == UWB_BCAST || rx.dst == uwb_self.addr) &&
				   sched_parse(rx.pl, rx.pl_len, &s)) {
				if (s.op != UWB_SCHED_RUN) {
					end = true;
					break;
				}
				int j = sched_slot(&s);

				if (j < 0) {
					end = true; /* no longer one of this hub's anchors */
					break;
				}
				int32_t d = asy_adopt(&a, &s, j, rx_cpu_us(rx.ts), true);

				asy_ack(&rx, &a, d);
				adopted = true;
				want_sync = false;
				want_tag = false; /* slots start over from the new mapping */
			}
		}
		uwb_idle();
		if (end) {
			break;
		}
		if (!adopted) {
			if (was_tag) {
				asy_next_slot(&a);
			}
			if (was_sync) {
				a.sync_m++;
			}
		}
		if (!polled) {
			node_note_result(false);
		}
	}
	uwb_idle();
	printk("@L sync 0 %s %u %u\n", why, (unsigned int)uwb_lp.windows,
	       (unsigned int)uwb_lp.polls);
}

/* SCHED received while listening all the time. */
static void handle_sched(const struct uwb_rx *rx)
{
	struct uwb_sched s;

	if ((rx->dst != UWB_BCAST && rx->dst != uwb_self.addr) ||
	    !sched_parse(rx->pl, rx->pl_len, &s) || s.op != UWB_SCHED_RUN) {
		return;
	}
	int me = sched_slot(&s);

	if (me >= 0) {
		anchor_synced(rx, &s, me);
	}
}
#endif

/* `uwb idle off` (shell thread) to the radio thread: one writer each side. */
static volatile bool idle_exit_req;

void node_request_idle_exit(void)
{
	idle_exit_req = true;
}

#if defined(CONFIG_TWR_LP_IDLE_SLEEP)
/* Asleep between sessions: the DW1000 deep-sleeps and is woken every
 * interval for a listen of listen_us. A WAKE frame heard there says when
 * the hub's burst ends; the board sleeps until then (so every board comes
 * up together) and returns to receiving all the time. Also left on a lost
 * DW1000 (the safe direction) or `uwb idle off`.
 */
static void idle_sleep(const struct uwb_sleep_req *s)
{
	struct uwb_rx rx;
	const int64_t iv = (int64_t)s->interval_ms * 1000;
	int64_t next = cpu_us() + iv;
	uint32_t listens = 0;
	uint32_t heard = 0;
	const char *why = "wake";

	motion_set_gating(false, false); /* MOT-08: no gating outside tracking */
	fleet_set_tracking_active(false);
	idle_exit_req = false;
	printk("@L idle 1 %u\n", (unsigned int)s->interval_ms);
	for (;;) {
		housekeeping();
		if (idle_exit_req) {
			idle_exit_req = false;
			why = "shell";
			break;
		}
		uwb_sleep();
		int64_t w = next - UWB_WAKE_US - cpu_us();

		if (w > 0) {
			k_usleep((int32_t)MIN(w, (int64_t)INT32_MAX));
		}
		if (uwb_wake() != 0) {
			why = "dw1000";
			break;
		}
		int64_t t0 = cpu_us();
		int64_t end = t0 + s->listen_us;
		bool woken = false;

		uwb_lp.idle_listens++;
		listens++;
		for (int64_t left = end - t0; left > 0; left = end - cpu_us()) {
			if (uwb_rx(&rx, (uint32_t)left, true) != 0) {
				break;
			}
			uwb_lp.idle_heard++;
			heard++;
			if (rx.type == UWB_WAKE && rx.pl_len >= UWB_WAKE_LEN) {
				woken = true;
				break;
			}
		}
		uwb_idle();
		uwb_lp.idle_awake_ms += (uint64_t)((cpu_us() - t0 + UWB_WAKE_US) / 1000);
		if (woken) {
			int64_t burst_end = cpu_us() + (int64_t)get32(rx.pl + 1);

			if (burst_end - cpu_us() > LP_MIN_SLEEP_US) {
				uwb_sleep();
				k_usleep((int32_t)MIN(burst_end - UWB_WAKE_US - cpu_us(),
						      (int64_t)INT32_MAX));
				if (uwb_wake() != 0) {
					why = "dw1000";
					break;
				}
			}
			uwb_lp.idle_wakes++;
			break;
		}
		next += iv;
		while (next - UWB_WAKE_US < cpu_us()) { /* fixed grid: no creep */
			next += iv;
		}
	}
	printk("@L idle 0 %s %u %u\n", why, (unsigned int)listens, (unsigned int)heard);
}

/* SLEEP: a listed board ACKs in its slot, then sleeps. */
static void handle_sleep(const struct uwb_rx *rx)
{
	struct uwb_sleep_req s;

	if (rx->dst != UWB_BCAST || !sleep_parse(rx->pl, rx->pl_len, &s)) {
		return;
	}
	for (int k = 0; k < s.na; k++) {
		if (s.addr[k] == uwb_self.addr) {
			send_ack_at(rx, UWB_SLEEP, 0, 0,
				    uwb_add_uus(rx->ts, s.resp_uus + (uint32_t)k * s.slot_uus));
			idle_sleep(&s);
			return;
		}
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
		if (sleeptest_req != 0) {
			run_sleeptest();
		}
#endif
		if (uwb_rx(&rx, 100000, true) != 0) {
			node_note_result(false);
			continue;
		}
		switch (rx.type) {
		case UWB_POLL:
			(void)handle_poll(&rx);
			break;
		case UWB_CMD:
			if (rx.dst == uwb_self.addr) {
				handle_cmd(&rx);
			}
			break;
		case UWB_DISCOVER:
			send_hello(&rx);
			break;
#if defined(CONFIG_TWR_LP_ANCHOR_SYNC)
		case UWB_SCHED:
			handle_sched(&rx);
			break;
#endif
#if defined(CONFIG_TWR_LP_IDLE_SLEEP)
		case UWB_SLEEP:
			handle_sleep(&rx);
			break;
#endif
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
