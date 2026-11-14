/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Hub role: the PC's command set and the coordination of every exchange.
 *
 * Commands (USB: `uwb <command>`; Bluetooth: the bare command line):
 *
 *   id                                   @I identity line
 *   scan [rounds]                        @N per board, @S per round, @D scan <boards>
 *   pair <a> <b> <n>                     n exchanges, a initiates: @R/@F each, @D pair <ok> <n>
 *   ring <rounds> <a,b,c,...>            every listed board initiates once per round,
 *                                        all others respond: @R/@F, @D ring <ok> <total>
 *   track <rounds> <tags> <anchors>      hub-scheduled tracking (rounds 0: until stop):
 *                                        @A <period_ms> <anchors>, @R/@F, @K per tag cycle, @T <cycles>
 *   setcal <addr> <delay|0> [cal_id]     @C <addr> <result> <delay_in_use>
 *   setpos <addr> <x> <y> <z> [flags]    @P <addr> <result> when stored or cleared
 *   timing [resp slot final [period_ms]] @G <resp> <slot> <final> <period_ms> <raw>
 *   raw <0|1>                            add the four DS-TWR intervals to @R lines
 *   stop                                 abort the running command
 *
 * Addresses are the 4-digit hex UWB addresses of @I and @N. Result lines:
 *
 *   @R <seq> <init> <resp> <mm> <fp1> <fp2> <fp3> <cir> <pacc> [<Ra> <Rb> <Da> <Db>]
 *   @F <seq> <init> <resp> <reason>   1 no poll, 2 no response, 3 no final,
 *                                     4 no report, 5 inconsistent timestamps
 *
 * mm is the integer DS-TWR range; fp1..pacc are the responder's diagnostics
 * of the FINAL frame (the PC turns them into first-path and receive power).
 */
#include <errno.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>
#include <zephyr/sys/util.h>
#ifdef CONFIG_SHELL
#include <zephyr/shell/shell.h>
#endif
#include "fleet_management.h"
#include "hub.h"
#include "uwb_node.h"

#define HUB_LINE_LEN 96
#define MAX_TOK 12
#define MAX_BOARDS 32
#define TRK_MAX 8
#define KICK_LEAD_UUS 1500
#define MISS_WIN_UUS 3000
#define ACK_TIMEOUT_US 300000
#define POLL_TIMEOUT_US 5000
#define UUS_PER_MS 975 /* 1 ms = 975 UWB microseconds */

/* ---- Output queue: radio thread -> output thread ----
 * Single producer (radio thread), single consumer (output thread) on a
 * single-core SoC: plain volatile indices and a compiler barrier suffice.
 */
#define OUT_SLOTS 24
#define OUT_LEN 112 /* longest line: a raw-mode @R, about 100 characters */

static char out_buf[OUT_SLOTS][OUT_LEN];
static uint8_t out_link[OUT_SLOTS];
static volatile uint32_t out_head;
static volatile uint32_t out_tail;
static uint32_t out_dropped;
static K_SEM_DEFINE(out_sem, 0, 1);
static volatile uint8_t reply_link = HUB_LINK_USB;

/* Queue one answer line for the link of the current command. */
static void out(const char *fmt, ...)
{
	uint32_t h = out_head;

	if (h - out_tail >= OUT_SLOTS) {
		out_dropped++;
		return;
	}
	va_list ap;

	va_start(ap, fmt);
	(void)vsnprintk(out_buf[h % OUT_SLOTS], OUT_LEN, fmt, ap);
	va_end(ap);
	out_link[h % OUT_SLOTS] = reply_link;
	compiler_barrier();
	out_head = h + 1;
	k_sem_give(&out_sem);
}

static void report_drops(void)
{
	if (out_dropped != 0 && out_head - out_tail < OUT_SLOTS) {
		uint32_t n = out_dropped;

		out_dropped = 0;
		out("@W dropped %u lines", n);
	}
}

/* Output thread: below the radio thread's priority, so a UART write
 * (about 4 ms per line at 115200 baud) never delays a UWB slot.
 */
static void out_thread(void *a, void *b, void *c)
{
	ARG_UNUSED(a);
	ARG_UNUSED(b);
	ARG_UNUSED(c);
	for (;;) {
		(void)k_sem_take(&out_sem, K_FOREVER);
		while (out_tail != out_head) {
			uint32_t t = out_tail;
			const char *s = out_buf[t % OUT_SLOTS];

			if (out_link[t % OUT_SLOTS] == HUB_LINK_BLE && hub_ble_ready()) {
				hub_ble_send(s, strlen(s));
			} else {
				printk("%s\n", s);
			}
			compiler_barrier();
			out_tail = t + 1;
		}
	}
}

K_THREAD_DEFINE(hub_out_tid, 1536, out_thread, NULL, NULL, NULL, 7, 0, 0);

/* ---- Command input: any thread -> radio thread ---- */

struct hub_cmd {
	uint8_t link;
	char line[HUB_LINE_LEN];
};

K_MSGQ_DEFINE(hub_cmdq, sizeof(struct hub_cmd), 4, 4);
static volatile bool stop_req;

void hub_submit(uint8_t link, const char *line, size_t len)
{
	struct hub_cmd c = { .link = link };

	while (len > 0 && (*line == ' ' || *line == '\t')) {
		line++;
		len--;
	}
	if (len >= 4 && strncmp(line, "uwb ", 4) == 0) {
		line += 4;
		len -= 4;
	}
	while (len > 0 && (line[len - 1] == '\r' || line[len - 1] == '\n' || line[len - 1] == ' ')) {
		len--;
	}
	if (len == 0) {
		return;
	}
	len = MIN(len, sizeof(c.line) - 1);
	memcpy(c.line, line, len);
	c.line[len] = '\0';
	if (strncmp(c.line, "stop", 4) == 0) {
		stop_req = true;
	}
	(void)k_msgq_put(&hub_cmdq, &c, K_NO_WAIT);
}

void hub_link_lost(uint8_t link)
{
	if (reply_link == link) {
		stop_req = true;
	}
}

/* ---- Settings (radio thread only) ---- */

static struct uwb_timing tm = {
	.resp_uus = CONFIG_TWR_RESP_UUS,
	.slot_uus = CONFIG_TWR_SLOT_UUS,
	.final_uus = CONFIG_TWR_FINAL_UUS,
};
static uint32_t track_period_ms = CONFIG_TWR_TRACK_PERIOD_MS;
static bool raw_mode;
static uint8_t seq;

/* ---- Parsing ---- */

static int split(char *s, char **tok, int max)
{
	int n = 0;

	while (*s != '\0' && n < max) {
		while (*s == ' ' || *s == '\t') {
			*s++ = '\0';
		}
		if (*s == '\0') {
			break;
		}
		tok[n++] = s;
		while (*s != '\0' && *s != ' ' && *s != '\t') {
			s++;
		}
	}
	return n;
}

static bool parse_long(const char *s, long *v)
{
	char *end;

	*v = strtol(s, &end, 10);
	return end != s && *end == '\0';
}

static bool parse_addr(const char *s, uint16_t *a)
{
	char *end;
	unsigned long v = strtoul(s, &end, 16);

	if (end == s || *end != '\0' || v == 0 || v >= UWB_BCAST) {
		return false;
	}
	*a = (uint16_t)v;
	return true;
}

/* Comma-separated hex addresses; returns the count or -1. */
static int parse_list(char *s, uint16_t *list, int max)
{
	int n = 0;

	while (*s != '\0') {
		char *c = strchr(s, ',');

		if (c != NULL) {
			*c = '\0';
		}
		if (n >= max || !parse_addr(s, &list[n])) {
			return -1;
		}
		for (int i = 0; i < n; i++) {
			if (list[i] == list[n]) {
				return -1; /* duplicate */
			}
		}
		n++;
		if (c == NULL) {
			break;
		}
		s = c + 1;
	}
	return n;
}

/* ---- Exchanges ---- */

static bool tracking;
static bool cmd_side(void);

/* Send a CMD telling x->init to run the exchange in x (receiver on after). */
static bool send_cmd(const struct uwb_exch *x, uint8_t sub)
{
	uint8_t f[UWB_MAX_FRAME];
	uint16_t len = uwb_frame_header(f, UWB_CMD, x->seq, x->init);
	uint8_t *p = f + len;

	*p++ = sub;
	p = exch_put_plan(p, x);
	if (uwb_tx(f, (uint16_t)(p - f), 0, true) != 0) {
		return false;
	}
	return uwb_tx_done(NULL, 2000) == 0;
}

/* Wait for the initiator's POLL after a CMD (receiver already on). */
static bool wait_poll(const struct uwb_exch *x, struct uwb_rx *poll, uint32_t us)
{
	int64_t end = k_uptime_get() + DIV_ROUND_UP(us, 1000);
	bool arm = false;

	for (;;) {
		int64_t left = end - k_uptime_get();

		if (left <= 0 || uwb_rx_any(poll, (uint32_t)left * 1000U, arm) != 0) {
			uwb_idle();
			return false;
		}
		arm = true;
		if (poll->type == UWB_POLL && poll->src == x->init && poll->seq == x->seq) {
			return true;
		}
	}
}

/* The hub's part once the POLL has been received: respond in its own slot
 * if named (with an optional RESP payload), then collect the REPORTs;
 * otherwise just overhear.
 */
static void take_part(struct uwb_exch *x, const struct uwb_rx *poll,
		      const uint8_t *resp_pl, uint8_t resp_len)
{
	int me = exch_slot(x, uwb_self.addr);

	if (me < 0) {
		(void)exch_observe(x, poll);
		return;
	}
	int rc = exch_respond(x, poll, me, resp_pl, resp_len, false);

	if (rc == 0) {
		uint32_t iv[4];
		int32_t mm;

		exch_collect(x, BIT(me));
		if (exch_range(x, me, iv, &mm)) {
			fleet_record_uwb_range_mm(mm);
			node_note_result(true);
		}
	} else if (rc == -ETIME) {
		/* Missed our own slot; the other pairs can still be overheard. */
		(void)exch_observe(x, poll);
	}
}

/* Emit @R / @F for every responder; returns the number of good ranges. */
static int emit(const struct uwb_exch *x, bool no_poll)
{
	int ok = 0;

	for (int k = 0; k < x->n; k++) {
		uint16_t r = x->resp[k];
		uint32_t iv[4];
		int32_t mm;
		int reason = 0;

		if (no_poll) {
			reason = 1;
		} else if (!x->have_final) {
			reason = 3;
		} else if (!(x->rxmask & BIT(k))) {
			reason = 2;
		} else if (!(x->repmask & BIT(k))) {
			reason = 4;
		} else if (!exch_range(x, k, iv, &mm)) {
			reason = 5;
		}
		if (reason) {
			out("@F %u %04x %04x %d", x->seq, x->init, r, reason);
			continue;
		}
		const struct uwb_diag *d = &x->diag[k];

		if (raw_mode) {
			out("@R %u %04x %04x %d %u %u %u %u %u %u %u %u %u", x->seq, x->init, r, mm,
			    d->fp_amp1, d->fp_amp2, d->fp_amp3, d->cir_pwr, d->pacc, iv[0], iv[1],
			    iv[2], iv[3]);
		} else {
			out("@R %u %04x %04x %d %u %u %u %u %u", x->seq, x->init, r, mm, d->fp_amp1,
			    d->fp_amp2, d->fp_amp3, d->cir_pwr, d->pacc);
		}
		ok++;
	}
	return ok;
}

/* One exchange: init (the hub or another board) with responders list. */
static int exchange(uint16_t init, const uint16_t *list, uint8_t n)
{
	struct uwb_exch x;
	bool no_poll = false;

	memset(&x, 0, sizeof(x));
	x.seq = ++seq;
	x.init = init;
	x.n = n;
	memcpy(x.resp, list, n * sizeof(list[0]));
	x.tm = tm;
	if (init == uwb_self.addr) {
		if (exch_initiate(&x, 0) == 0) {
			exch_collect(&x, 0);
		}
		no_poll = !x.have_poll;
	} else {
		struct uwb_rx poll;

		if (send_cmd(&x, UWB_CMD_EXCH) && wait_poll(&x, &poll, POLL_TIMEOUT_US)) {
			take_part(&x, &poll, NULL, 0);
		} else {
			no_poll = true;
		}
	}
	uwb_idle();
	return emit(&x, no_poll);
}

/* Send a frame and wait for the matching ACK. */
static bool send_and_ack(const uint8_t *f, uint16_t len, uint16_t addr, uint8_t what,
			 int *rc, uint16_t *value)
{
	struct uwb_rx rx;
	uint8_t s = f[2];

	if (uwb_tx(f, len, 0, true) != 0 || uwb_tx_done(NULL, 2000) != 0) {
		return false;
	}
	int64_t end = k_uptime_get() + ACK_TIMEOUT_US / 1000;
	bool arm = false;

	for (;;) {
		int64_t left = end - k_uptime_get();

		if (left <= 0 || uwb_rx(&rx, (uint32_t)left * 1000U, arm) != 0) {
			uwb_idle();
			return false;
		}
		arm = true;
		if (rx.type == UWB_ACK && rx.src == addr && rx.seq == s && rx.pl_len >= 4 &&
		    rx.pl[0] == what) {
			*rc = (int8_t)rx.pl[1];
			*value = get16(rx.pl + 2);
			return true;
		}
	}
}

/* ---- Commands ---- */

static void cmd_id(void)
{
	char line[96];

	(void)node_identity(line, sizeof(line));
	out("%s", line);
}

static void emit_hello(uint16_t addr, const uint8_t *p)
{
	static const char *const roles[] = { "hub", "anchor", "tag" };
	char hex[17];

	for (int i = 0; i < 8; i++) {
		(void)snprintk(&hex[2 * i], 3, "%02x", p[1 + i]);
	}
	out("@N %04x %s %08x %u %u %s %u %d %d %d %u.%u.%u %u", addr, hex,
	    (unsigned int)get32(p + 9), get16(p + 13), (unsigned int)get32(p + 15),
	    p[0] < ARRAY_SIZE(roles) ? roles[p[0]] : "?", p[19] & 1,
	    (int32_t)get32(p + 20), (int32_t)get32(p + 24), (int32_t)get32(p + 28), p[33], p[34],
	    p[35], p[32]);
}

static void cmd_scan(uint32_t rounds)
{
	static uint16_t seen[MAX_BOARDS];
	uint8_t f[UWB_MAX_FRAME];
	struct uwb_rx rx;
	int nseen = 0;
	const uint8_t nslots = 16;
	const uint16_t slot_uus = 1000;

	(void)node_hello_payload(f);
	emit_hello(uwb_self.addr, f);
	for (uint32_t r = 0; r < rounds && !cmd_side(); r++) {
		uint16_t len = uwb_frame_header(f, UWB_DISCOVER, ++seq, UWB_BCAST);
		uint8_t *p = f + len;
		uint64_t t;
		int count = 0;

		*p++ = (uint8_t)r;
		*p++ = nslots;
		p = put16(p, slot_uus);
		p = put16(p, tm.resp_uus);
		if (uwb_tx(f, (uint16_t)(p - f), 0, true) != 0 || uwb_tx_done(&t, 2000) != 0) {
			out("@E scan: transmit failed");
			break;
		}
		uint64_t end = uwb_add_uus(t, tm.resp_uus + (uint32_t)(nslots + 1) * slot_uus);
		bool arm = false;

		for (;;) {
			uint32_t us = uwb_us_until(end);

			if (us == 0 || uwb_rx(&rx, us, arm) != 0) {
				break;
			}
			arm = true;
			if (rx.type != UWB_HELLO || rx.seq != seq || rx.pl_len < 36) {
				continue;
			}
			count++;
			bool known = false;

			for (int i = 0; i < nseen; i++) {
				known |= seen[i] == rx.src;
			}
			if (!known && nseen < MAX_BOARDS) {
				seen[nseen++] = rx.src;
				emit_hello(rx.src, rx.pl);
			}
		}
		uwb_idle();
		out("@S %u %d", r, count);
	}
	out("@D scan %d", nseen + 1);
}

static void cmd_pair(uint16_t a, uint16_t b, uint32_t n)
{
	uint32_t ok = 0;
	uint32_t i;

	for (i = 0; i < n && !cmd_side(); i++) {
		ok += (uint32_t)exchange(a, &b, 1);
	}
	out("@D pair %u %u", ok, i);
}

static void cmd_ring(uint32_t rounds, const uint16_t *list, int nl)
{
	uint16_t resp[UWB_MAX_RESP];
	uint32_t ok = 0;
	uint32_t total = 0;

	for (uint32_t r = 0; r < rounds && !stop_req; r++) {
		for (int i = 0; i < nl && !cmd_side(); i++) {
			int m = 0;

			/* Everyone else responds, at most UWB_MAX_RESP per POLL. */
			for (int j = 0; j < nl; j++) {
				if (j == i) {
					continue;
				}
				resp[m++] = list[j];
				if (m == UWB_MAX_RESP) {
					ok += (uint32_t)exchange(list[i], resp, (uint8_t)m);
					total += (uint32_t)m;
					m = 0;
				}
			}
			if (m > 0) {
				ok += (uint32_t)exchange(list[i], resp, (uint8_t)m);
				total += (uint32_t)m;
			}
		}
	}
	out("@D ring %u %u", ok, total);
}

static void cmd_setcal(uint16_t addr, long delay, long id)
{
	if (delay != 0 && (delay < FLEET_CAL_ANT_DELAY_MIN || delay > FLEET_CAL_ANT_DELAY_MAX)) {
		out("@E setcal: delay must be 0 or %d-%d", FLEET_CAL_ANT_DELAY_MIN,
		    FLEET_CAL_ANT_DELAY_MAX);
		return;
	}
	if (addr == uwb_self.addr) {
		int rc = delay ? fleet_cal_set((uint16_t)delay, (uint32_t)id) : fleet_cal_clear();

		if (delay == 0 && rc == -ENOENT) {
			rc = 0;
		}
		node_apply_calibration();
		out("@C %04x %d %u", addr, rc, uwb_self.ant_delay);
		return;
	}
	uint8_t f[UWB_HDR_LEN + 6];
	uint16_t len = uwb_frame_header(f, UWB_SETCAL, ++seq, addr);
	uint8_t *p = f + len;
	int rc = -ETIMEDOUT;
	uint16_t value = 0;

	p = put16(p, (uint16_t)delay);
	p = put32(p, (uint32_t)id);
	for (int i = 0; i < 3; i++) {
		if (send_and_ack(f, (uint16_t)(p - f), addr, UWB_SETCAL, &rc, &value)) {
			break;
		}
	}
	out("@C %04x %d %u", addr, rc, value);
}

/* ---- Tracking ---- */

struct trk {
	uint16_t addr;
	uint64_t due; /* when its next POLL is expected (hub DW1000 time) */
	uint32_t cycle;
	uint8_t miss;
	bool active; /* polling on the hub's schedule */
	bool done;
	bool pos_pending;
	int32_t pos[3];
};

static struct trk trk[TRK_MAX];
static uint8_t trk_n;
static uint16_t trk_list[UWB_MAX_RESP];
static uint8_t trk_nl;
static uint32_t trk_period; /* UUS */
static uint32_t trk_rounds;
static bool trk_stopping;

static struct trk *trk_find(uint16_t addr)
{
	for (int i = 0; i < trk_n; i++) {
		if (trk[i].addr == addr) {
			return &trk[i];
		}
	}
	return NULL;
}

static void trk_end_cycle(struct trk *t, int ok)
{
	out("@K %u %04x %d %u", t->cycle, t->addr, ok, trk_nl);
	t->cycle++;
	if (trk_stopping || (trk_rounds != 0 && t->cycle >= trk_rounds)) {
		t->done = true;
		t->active = false;
	}
}

/* A tracked tag's POLL: answer in slot 0 with its next poll time (and a
 * position from the PC, if one is waiting), then forward the ranges.
 */
static void trk_poll(struct trk *t, const struct uwb_rx *poll)
{
	struct uwb_exch x;
	uint8_t pl[1 + 4 + 12];
	uint8_t *p = pl;

	memset(&x, 0, sizeof(x));
	if (exch_from_poll(&x, poll) < -1) {
		return;
	}
	t->due = uwb_add_uus(t->due, trk_period);
	bool last = trk_stopping || (trk_rounds != 0 && t->cycle + 1 >= trk_rounds);
	uint32_t next = 0;

	if (!last) {
		int64_t d = uwb_diff(t->due, poll->ts) / (int64_t)UUS_TO_DTU;

		next = (uint32_t)CLAMP(d, (int64_t)trk_period / 2, (int64_t)trk_period * 2);
	}
	*p++ = UWB_RESP_NEXT | (t->pos_pending ? UWB_RESP_POS : 0);
	p = put32(p, next);
	if (t->pos_pending) {
		for (int i = 0; i < 3; i++) {
			p = put32(p, (uint32_t)t->pos[i]);
		}
		t->pos_pending = false;
	}
	take_part(&x, poll, pl, (uint8_t)(p - pl));
	uwb_idle();
	t->miss = 0;
	t->active = !last;
	trk_end_cycle(t, emit(&x, false));
}

static void trk_miss(struct trk *t)
{
	for (int k = 0; k < trk_nl; k++) {
		out("@F 0 %04x %04x 1", t->addr, trk_list[k]);
	}
	t->due = uwb_add_uus(t->due, trk_period);
	if (++t->miss >= 2) {
		t->active = false; /* the tag is listening again: kick it */
	}
	trk_end_cycle(t, 0);
}

/* Start (or restart) a listening tag with a TRACK command. */
static void trk_kick(struct trk *t)
{
	struct uwb_exch x;
	struct uwb_rx poll;

	memset(&x, 0, sizeof(x));
	x.seq = ++seq;
	x.init = t->addr;
	x.n = trk_nl;
	memcpy(x.resp, trk_list, trk_nl * sizeof(trk_list[0]));
	x.tm = tm;
	if (send_cmd(&x, UWB_CMD_TRACK) && wait_poll(&x, &poll, POLL_TIMEOUT_US)) {
		t->active = true;
		trk_poll(t, &poll);
	} else {
		uwb_idle();
		trk_miss(t);
	}
}

/* Listen up to us for a POLL from an active tag and handle it. */
static void trk_listen(uint32_t us)
{
	struct uwb_rx rx;

	if (uwb_rx_any(&rx, us, true) != 0) {
		return;
	}
	if (rx.type == UWB_POLL) {
		struct trk *t = trk_find(rx.src);

		if (t != NULL && t->active && !t->done) {
			trk_poll(t, &rx);
			return;
		}
	}
	uwb_idle();
}

static void cmd_track(uint32_t rounds, const uint16_t *tags, int nt, const uint16_t *anchors,
		      int na)
{
	/* The hub always answers first: its RESP carries the schedule. */
	trk_nl = 0;
	trk_list[trk_nl++] = uwb_self.addr;
	for (int i = 0; i < na && trk_nl < UWB_MAX_RESP; i++) {
		if (anchors[i] != uwb_self.addr) {
			trk_list[trk_nl++] = anchors[i];
		}
	}
	uint32_t ex_uus = 2U * tm.resp_uus + 2U * trk_nl * tm.slot_uus + tm.final_uus +
			  KICK_LEAD_UUS + 2000U;

	trk_period = MAX(track_period_ms * UUS_PER_MS, (uint32_t)nt * ex_uus);
	uint32_t phase = trk_period / (uint32_t)nt;
	uint64_t base = uwb_add_uus(uwb_now(), 5000);

	trk_n = (uint8_t)nt;
	for (int i = 0; i < nt; i++) {
		trk[i] = (struct trk){ .addr = tags[i], .due = uwb_add_uus(base, (uint32_t)i * phase) };
	}
	trk_rounds = rounds;
	trk_stopping = false;
	tracking = true;
	out("@A %u %u", trk_period / UUS_PER_MS, trk_nl);

	for (;;) {
		if (cmd_side()) {
			trk_stopping = true;
		}
		/* Next event: an active tag's POLL deadline, or a kick. */
		struct trk *t = NULL;
		uint64_t ev = 0;

		for (int i = 0; i < trk_n; i++) {
			struct trk *c = &trk[i];

			if (c->done) {
				continue;
			}
			if (trk_stopping && !c->active) {
				c->done = true;
				continue;
			}
			uint64_t e = c->active ? uwb_add_uus(c->due, MISS_WIN_UUS)
					       : (c->due - (uint64_t)KICK_LEAD_UUS * UUS_TO_DTU) & DTU_MASK;

			if (t == NULL || uwb_diff(e, ev) < 0) {
				t = c;
				ev = e;
			}
		}
		if (t == NULL) {
			break;
		}
		uint32_t us = uwb_us_until(ev);

		if (us > 0) {
			trk_listen(MIN(us, 20000U));
		} else if (t->active) {
			trk_miss(t);
		} else {
			trk_kick(t);
		}
		report_drops();
	}
	uwb_idle();
	tracking = false;
	uint32_t cycles = 0;

	for (int i = 0; i < trk_n; i++) {
		cycles = MAX(cycles, trk[i].cycle);
	}
	out("@T %u", cycles);
}

static void cmd_setpos(char **t, int n)
{
	uint16_t addr;
	long v[3];
	long fl = 0;

	if (n < 5 || !parse_addr(t[1], &addr) || !parse_long(t[2], &v[0]) ||
	    !parse_long(t[3], &v[1]) || !parse_long(t[4], &v[2]) ||
	    (n > 5 && !parse_long(t[5], &fl))) {
		out("@E usage: setpos <addr> <x> <y> <z> [flags]");
		return;
	}
	int32_t xyz[3] = { (int32_t)v[0], (int32_t)v[1], (int32_t)v[2] };
	bool acked = (fl & (UWB_POS_STORE | UWB_POS_CLEAR)) != 0;

	if (tracking) {
		struct trk *tr = trk_find(addr);

		if (tr == NULL || acked) {
			out("@E busy");
			return;
		}
		memcpy(tr->pos, xyz, sizeof(xyz));
		tr->pos_pending = true; /* goes out in the hub's next RESP to it */
		return;
	}
	if (addr == uwb_self.addr) {
		int rc = 0;

		if (fl & UWB_POS_CLEAR) {
			rc = fleet_cal_clear_position();
			rc = rc == -ENOENT ? 0 : rc;
			fleet_clear_position();
		} else {
			if (fl & UWB_POS_STORE) {
				rc = fleet_cal_set_position(xyz);
			}
			fleet_set_position_mm(xyz[0], xyz[1], xyz[2]);
		}
		if (fl & UWB_POS_HEARTBEAT) {
			fleet_capture_heartbeat();
		}
		if (acked) {
			out("@P %04x %d", addr, rc);
		}
		return;
	}
	uint8_t f[UWB_HDR_LEN + 13];
	uint16_t len = uwb_frame_header(f, UWB_SETPOS, ++seq, addr);
	uint8_t *p = f + len;

	for (int i = 0; i < 3; i++) {
		p = put32(p, (uint32_t)xyz[i]);
	}
	*p++ = (uint8_t)fl;
	if (!acked) {
		if (uwb_tx(f, (uint16_t)(p - f), 0, false) == 0) {
			(void)uwb_tx_done(NULL, 2000);
		}
		return;
	}
	int rc = -ETIMEDOUT;
	uint16_t value;

	for (int i = 0; i < 3; i++) {
		if (send_and_ack(f, (uint16_t)(p - f), addr, UWB_SETPOS, &rc, &value)) {
			break;
		}
	}
	out("@P %04x %d", addr, rc);
}

static void cmd_timing(char **t, int n)
{
	long v[4];

	if (n >= 4) {
		for (int i = 0; i < 3 + (n > 4); i++) {
			if (!parse_long(t[1 + i], &v[i])) {
				out("@E usage: timing [resp slot final [period_ms]]");
				return;
			}
		}
		if (v[0] < 300 || v[1] < 300 || v[2] < 300 || v[0] > 20000 || v[1] > 20000 ||
		    v[2] > 20000 || (n > 4 && (v[3] < 10 || v[3] > 10000))) {
			out("@E timing: resp/slot/final 300-20000 UUS, period 10-10000 ms");
			return;
		}
		tm.resp_uus = (uint16_t)v[0];
		tm.slot_uus = (uint16_t)v[1];
		tm.final_uus = (uint16_t)v[2];
		if (n > 4) {
			track_period_ms = (uint32_t)v[3];
		}
	} else if (n != 1) {
		out("@E usage: timing [resp slot final [period_ms]]");
		return;
	}
	out("@G %u %u %u %u %d", tm.resp_uus, tm.slot_uus, tm.final_uus, track_period_ms,
	    raw_mode);
}

/* Run one command line (radio thread). */
static void exec(char *line)
{
	char *t[MAX_TOK];
	int n = split(line, t, MAX_TOK);
	long a;
	long b = 0;
	uint16_t x;
	uint16_t y;
	static uint16_t l1[MAX_BOARDS];
	static uint16_t l2[MAX_BOARDS];

	if (n == 0) {
		return;
	}
	if (strcmp(t[0], "id") == 0) {
		cmd_id();
	} else if (strcmp(t[0], "scan") == 0) {
		cmd_scan(n > 1 && parse_long(t[1], &a) && a > 0 ? (uint32_t)a : 3U);
	} else if (strcmp(t[0], "pair") == 0) {
		if (n < 4 || !parse_addr(t[1], &x) || !parse_addr(t[2], &y) || x == y ||
		    !parse_long(t[3], &a) || a < 1) {
			out("@E usage: pair <a> <b> <n>");
			return;
		}
		cmd_pair(x, y, (uint32_t)a);
	} else if (strcmp(t[0], "ring") == 0) {
		int nl = n == 3 ? parse_list(t[2], l1, MAX_BOARDS) : -1;

		if (nl < 2 || !parse_long(t[1], &a) || a < 1) {
			out("@E usage: ring <rounds> <a,b[,c...]>");
			return;
		}
		cmd_ring((uint32_t)a, l1, nl);
	} else if (strcmp(t[0], "track") == 0) {
		int nt = n == 4 ? parse_list(t[2], l1, TRK_MAX) : -1;
		int na = n == 4 ? parse_list(t[3], l2, MAX_BOARDS) : -1;

		if (nt < 1 || na < 0 || !parse_long(t[1], &a) || a < 0) {
			out("@E usage: track <rounds> <tag[,tag...]> <anchor[,anchor...]>");
			return;
		}
		cmd_track((uint32_t)a, l1, nt, l2, na);
	} else if (strcmp(t[0], "setcal") == 0) {
		if (n < 3 || !parse_addr(t[1], &x) || !parse_long(t[2], &a) ||
		    (n > 3 && !parse_long(t[3], &b))) {
			out("@E usage: setcal <addr> <delay|0> [cal_id]");
			return;
		}
		cmd_setcal(x, a, b);
	} else if (strcmp(t[0], "setpos") == 0) {
		cmd_setpos(t, n);
	} else if (strcmp(t[0], "timing") == 0) {
		cmd_timing(t, n);
	} else if (strcmp(t[0], "raw") == 0) {
		if (n != 2 || !parse_long(t[1], &a)) {
			out("@E usage: raw <0|1>");
			return;
		}
		raw_mode = a != 0;
		cmd_timing(t, 1);
	} else if (strcmp(t[0], "stop") == 0) {
		/* Nothing running. */
	} else {
		out("@E unknown command '%s'", t[0]);
	}
}

/* Between the steps of a long command: handle lines that arrived in the
 * meantime. Returns true when the running command should stop.
 */
static bool cmd_side(void)
{
	struct hub_cmd c;

	while (k_msgq_get(&hub_cmdq, &c, K_NO_WAIT) == 0) {
		char *t[MAX_TOK];
		int n = split(c.line, t, MAX_TOK);
		uint8_t saved = reply_link;

		if (n == 0) {
			continue;
		}
		reply_link = c.link;
		if (strcmp(t[0], "stop") == 0) {
			stop_req = true;
		} else if (strcmp(t[0], "id") == 0) {
			cmd_id();
		} else if (strcmp(t[0], "setpos") == 0 && tracking) {
			cmd_setpos(t, n);
		} else {
			out("@E busy");
		}
		reply_link = saved;
	}
	report_drops();
	return stop_req;
}

void hub_run(void)
{
	struct hub_cmd c;

	hub_ble_init();
	node_apply_calibration();
	cmd_id();
	for (;;) {
		if (k_msgq_get(&hub_cmdq, &c, K_MSEC(100)) == 0) {
			reply_link = c.link;
			stop_req = false;
			exec(c.line);
			uwb_idle();
			report_drops();
		}
		if (fleet_cal_take_change()) {
			node_apply_calibration();
			cmd_id();
		}
		node_note_result(false);
	}
}

#ifdef CONFIG_SHELL
/* USB shell: `uwb <command>` queues the command for the radio thread. */
static int cmd_uwb(const struct shell *sh, size_t argc, char **argv)
{
	char line[HUB_LINE_LEN];
	size_t len = 0;

	ARG_UNUSED(sh);
	for (size_t i = 1; i < argc && len < sizeof(line) - 1; i++) {
		int w = snprintk(&line[len], sizeof(line) - len, "%s%s", i > 1 ? " " : "", argv[i]);

		if (w < 0) {
			break;
		}
		len = MIN(len + (size_t)w, sizeof(line) - 1);
	}
	hub_submit(HUB_LINK_USB, line, len);
	return 0;
}

SHELL_CMD_ARG_REGISTER(uwb, NULL,
		       "Hub commands: id, scan [rounds], pair <a> <b> <n>, ring <rounds> <list>, "
		       "track <rounds> <tags> <anchors>, setcal <addr> <delay|0> [id], "
		       "setpos <addr> <x> <y> <z> [flags], timing [resp slot final [period_ms]], "
		       "raw <0|1>, stop",
		       cmd_uwb, 2, MAX_TOK - 1);
#endif
