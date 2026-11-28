/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Hub role: the PC's command set and the coordination of every exchange.
 *
 * Commands (USB: `uwb <command>`; Bluetooth: the bare command line):
 *
 *   id                                   @I identity line
 *   scan [rounds]                        identify the boards in range: @N per board,
 *                                        @S per round, @D scan <boards>
 *   mode [idle|track|bench|field] [rounds]
 *                                        system mode over the identified boards (rounds 0 or
 *                                        none: until stop or the next mode). @M at its start
 *                                        and end; without arguments just @M.
 *                                          track  every tag against the hub and every anchor
 *                                          bench  every board ranges every other (antenna delays)
 *                                          field  hub and anchors range each other, then every
 *                                                 tag ranges to them (anchor positions)
 *   pair <a> <b> <n>                     n exchanges, a initiates: @R/@F each, @D pair <ok> <n>
 *   ring <rounds> <a,b,c,...>            every listed board initiates once per round,
 *                                        all others respond: @R/@F, @D ring <ok> <total>
 *   track <rounds> <tags> <anchors>      hub-scheduled tracking (rounds 0: until stop):
 *                                        @A <period_ms> <anchors>, @R/@F, @K per tag cycle, @T <cycles>
 *   setcal <addr> <delay|0> [cal_id]     @C <addr> <result> <delay_in_use>
 *   setpos <addr> <x> <y> <z> [flags]    @P <addr> <result> when stored or cleared
 *   timing [resp slot final [period_ms]] @G <resp> <slot> <final> <period_ms> <raw>
 *   raw <0|1>                            add the four DS-TWR intervals to @R lines
 *   motion <addr|all> <on|off>           motion gating of a tag (or every identified tag), also
 *                                        while tracking: @X <addr> gating <0|1> once the tag
 *                                        confirms, @X <addr> missing (no accelerometer)
 *   guide <addr> <byte>                  LED state (2 hex digits) for a tracked tag, accepted while
 *                                        a mode runs; sent in its RESPs for 2 s after the last one
 *   lp [anchors|tags] [on|off] [sync_ms] low power during tracking, both default on:
 *                                        anchors receive only in the tag slots (re-sync every
 *                                        sync_ms, default 5000); tags deep-sleep their DW1000
 *                                        between polls. `lp on|off` means the anchors. Also
 *                                        while tracking: the tags follow at their next poll, the
 *                                        anchors at the next sync slot (a new sync_ms waits for
 *                                        the next session). @Y lp <anchors> <sync_ms> <tags>
 *   lp idle [on|off] [ms]                idle sleep, default on, every 1000 ms (100-10000),
 *                                        stored in flash: when tracking ends the hub sends
 *                                        SLEEP; the boards deep-sleep and listen every ms
 *                                        for the hub's wake burst. Every lp form prints
 *                                        @Y idle <0|1> <ms> before @Y lp
 *   sleep                                put the identified anchors and tags to sleep now
 *   wake                                 send a wake burst now
 *   heartbeat                            capture a Memfault heartbeat now (also while a
 *                                        mode runs): @H <1|0> (0: a build without the
 *                                        fleet layer). MDS sends it to the Bluetooth
 *                                        gateway (the PC or the phone) as diagnostics.
 *   stop                                 abort the running command
 *
 * Only identified boards can be used: every address given to pair, ring,
 * track, setcal or setpos must be the hub's own or in the roster the last
 * scan built, and the modes use that roster. Nothing depends on a board
 * being calibrated.
 *
 *   @M <mode> <dim> <anchors> <tags>     dim = min(anchors, 3): the number of
 *                                        dimensions the PC can solve
 *
 * Addresses are the 4-digit hex UWB addresses of @I and @N. Result lines:
 *
 *   @R <seq> <init> <resp> <mm> <fp1> <fp2> <fp3> <cir> <pacc> [<Ra> <Rb> <Da> <Db>]
 *   @F <seq> <init> <resp> <reason>   1 no poll, 2 no response, 3 no final,
 *                                     4 no report, 5 inconsistent timestamps
 *
 *   @X <addr> moving <0|1>            a tag's motion state changed (from its POLL, RESP or
 *                                     HELLO), so the PC can reject samples taken while it moved
 *   @X <addr> gating <0|1>            a tag's motion gating changed or was acknowledged
 *   @X <addr> mark 1                  a tag's button was pressed (its POLL carried UWB_MF_MARK)
 *
 *   @Y <addr> sync <0|1>              an anchor follows the hub's receive-window schedule (1)
 *                                     or receives all the time again (0)
 *   @Y <addr> stat <windows> <polls> <drift_us> <wake_fail> <lease_exp>
 *                                     a synced anchor's counters, at every re-sync
 *   @Y <addr> sleep <0|1>             a tracked tag's DW1000 sleeps between polls (1) or idles
 *                                     (0: low power off, or a build without it), on change
 *   @Y <addr> asleep 1                a board acknowledged SLEEP (idle sleep between sessions)
 *   @Y sleep <acked> <listed>         end of a SLEEP round
 *   @Y wake <ms_left>                 a wake burst runs (at its start, then every second)
 *   @Y wake done|stopped              the burst ended (stopped: by stop or another mode)
 *
 * Idle sleep (CONFIG_TWR_LP_IDLE_SLEEP on the boards): when tracking ends,
 * and unless another mode is waiting, the hub broadcasts UWB_SLEEP to the
 * identified anchors and tags. Each board ACKs in its slot, then keeps its
 * DW1000 asleep and listens 2 ms every interval. Before scan, mode
 * track|bench|field, track, pair, ring, setcal, setpos or motion, the hub
 * wakes them with WAKE frames, about one per millisecond, for longer than one
 * interval. It records in flash (before SLEEP goes out) that boards may be
 * asleep and the interval they were given, so it still wakes them after a
 * restart; a burst cut short by stop keeps the record and the command does
 * not run. Only boards whose HELLO says protocol 5 or later are put to sleep.
 *
 * Anchor low power (CONFIG_TWR_LP_ANCHOR_SYNC on the anchors): when tracking
 * starts, the hub broadcasts a UWB_SCHED with every tag's slot and each
 * anchor's ACK slot. Anchors that answer then wake only for those slots and
 * for a re-sync the hub broadcasts every sync_ms, in a slot after the last
 * tag's exchange (the period is stretched if there is no room). The end of
 * the session broadcasts "end" at the next slot times; an anchor that misses
 * it goes back to receiving all the time once 3 x sync_ms pass without a
 * re-sync. Anchors without the option never answer and keep receiving all
 * the time, which works as before.
 *
 * Motion gating (CONFIG_TWR_MOTION) is off on every tag at boot and is only
 * turned on by `motion`. scan, `mode bench`, `mode field` and `mode idle`
 * first broadcast "gating off" (MOT-08); a tag also turns it off itself when
 * its tracking session ends. While gating is on and a tag is still, the
 * tag polls only about every CONFIG_TWR_MOTION_STILL_PERIOD_MS and the
 * hub leaves out the slots in between (no @F/@K for them).
 *
 * mm is the integer DS-TWR range; fp1..pacc are the responder's diagnostics
 * of the FINAL frame (the PC turns them into first-path and receive power).
 */
#include <ctype.h>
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
#ifdef CONFIG_SETTINGS
#include <zephyr/settings/settings.h>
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
#define DTU_PER_US 63898 /* DW1000 time units per microsecond (63.8976) */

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
				/* More Bluetooth lines right behind this one share
				 * its notification.
				 */
				hub_ble_send(s, strlen(s), t + 1 != out_head &&
					     out_link[(t + 1) % OUT_SLOTS] == HUB_LINK_BLE);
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

/* A `mode` command that arrived while another command was running: that
 * command is stopped and this one runs next (radio thread only).
 */
static struct hub_cmd pending;
static bool have_pending;
static bool idle_off_req; /* `mode idle` stopped a command: gating off after it */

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

/* Wrong arguments: the syntax is at the top of this file and in the README. */
static void usage(const char *cmd)
{
	out("@E %s: bad arguments", cmd);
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

/* ---- Roster: the boards identified by the last scan (radio thread only) ---- */

struct node {
	uint16_t addr;
	uint8_t role;
	uint8_t mf; /* last UWB_MF_* seen from it, 0 = unknown */
	bool gate;  /* motion gating as last set by the hub */
	bool asleep; /* acknowledged the hub's SLEEP in this round of SLEEPs */
	uint8_t proto; /* UWB_PROTO_VERSION from its HELLO; 5 or later can sleep */
};

static struct node roster[MAX_BOARDS];
static uint8_t roster_n;

static struct node *roster_find(uint16_t addr)
{
	for (int i = 0; i < roster_n; i++) {
		if (roster[i].addr == addr) {
			return &roster[i];
		}
	}
	return NULL;
}

/* True if every listed board is the hub or identified; else reports the
 * first one that is not.
 */
static bool identified(const uint16_t *list, int n)
{
	for (int i = 0; i < n; i++) {
		if (list[i] != uwb_self.addr && roster_find(list[i]) == NULL) {
			out("@E %04x not identified: scan first", list[i]);
			return false;
		}
	}
	return true;
}

/* ---- Motion state of the tags ---- */

#if defined(CONFIG_TWR_MOTION)
/* Motion flags from a board's POLL, RESP, HELLO or ACK: @X lines on change
 * (say_gate: always the gating line, as an acknowledgement).
 */
static void note_motion(uint16_t addr, uint8_t mf, bool say_gate)
{
	struct node *r = roster_find(addr);

	if (r == NULL || !(mf & UWB_MF_SENSOR)) {
		return;
	}
	uint8_t was = r->mf;
	bool first = !(was & UWB_MF_SENSOR);

	r->mf = mf;
	if (first || ((was ^ mf) & UWB_MF_MOVING)) {
		out("@X %04x moving %d", addr, (mf & UWB_MF_MOVING) ? 1 : 0);
	}
	if (say_gate || first || ((was ^ mf) & UWB_MF_GATED)) {
		out("@X %04x gating %d", addr, (mf & UWB_MF_GATED) ? 1 : 0);
	}
}
#else
static inline void note_motion(uint16_t addr, uint8_t mf, bool say_gate)
{
	ARG_UNUSED(addr);
	ARG_UNUSED(mf);
	ARG_UNUSED(say_gate);
}
#endif

/* ---- Exchanges ---- */

static bool tracking;
static bool cmd_side(void);

/* Calibration ranging is not time-critical: let a slow link (Bluetooth)
 * drain the output queue instead of dropping lines.
 */
static void out_wait(void)
{
	while (out_head - out_tail > OUT_SLOTS / 2 && !stop_req) {
		k_msleep(2);
	}
}

static bool lp_tags = true; /* tag low power: DW1000 deep sleep between polls (`lp tags`) */

/* Send a CMD telling x->init to run the exchange in x (receiver on after). */
static bool send_cmd(const struct uwb_exch *x, uint8_t sub)
{
	uint8_t f[UWB_MAX_FRAME];
	uint16_t len = uwb_frame_header(f, UWB_CMD, x->seq, x->init);
	uint8_t *p = f + len;

	*p++ = sub;
	p = exch_put_plan(p, x);
	if (sub == UWB_CMD_TRACK) {
		*p++ = lp_tags ? UWB_TRACK_LP : 0;
	}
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
			if (poll.pl_len >= 1) {
				note_motion(init, poll.pl[0], false);
			}
			take_part(&x, &poll, NULL, 0);
		} else {
			no_poll = true;
		}
	}
	uwb_idle();
	for (int k = 0; k < n; k++) {
		note_motion(x.resp[k], x.resp_mf[k], false);
	}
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

/* ---- Motion gating commands (MOT-07, MOT-08) ---- */

#if defined(CONFIG_TWR_MOTION)
/* Gating off on every tag in range, identified or not; no ACKs. Tags that
 * are tracking do not listen, but their session ends with the command that
 * stopped it, and that turns their gating off.
 */
static void motion_all_off(void)
{
	uint8_t f[UWB_HDR_LEN + 1];
	uint16_t len = uwb_frame_header(f, UWB_MOTION, ++seq, UWB_BCAST);

	f[len++] = 0;
	for (int i = 0; i < 2; i++) {
		if (uwb_tx(f, len, 0, false) == 0) {
			(void)uwb_tx_done(NULL, 2000);
		}
		k_busy_wait(500);
	}
	uwb_idle();
	for (int i = 0; i < roster_n; i++) {
		roster[i].gate = false;
	}
}

/* Gating of one listening tag, acknowledged. */
static void motion_send(struct node *r, bool on)
{
	uint8_t f[UWB_HDR_LEN + 1];
	uint16_t len = uwb_frame_header(f, UWB_MOTION, ++seq, r->addr);
	int rc = -ETIMEDOUT;
	uint16_t value = 0;
	bool acked = false;

	f[len++] = on ? 1 : 0;
	for (int i = 0; i < 3 && !acked; i++) {
		acked = send_and_ack(f, len, r->addr, UWB_MOTION, &rc, &value);
	}
	if (!acked) {
		out("@E motion %04x: no answer", r->addr);
	} else if (rc != 0 || !(value & UWB_MF_SENSOR)) {
		r->gate = false;
		out("@X %04x missing", r->addr);
	} else {
		r->gate = (value & UWB_MF_GATED) != 0;
		note_motion(r->addr, (uint8_t)value, true);
	}
}
#else
static inline void motion_all_off(void) {}
#endif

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

/* Identify the boards in range. The roster is rebuilt from the boards that
 * answer, so one that was switched off or moved away is forgotten.
 */
static void cmd_scan(uint32_t rounds)
{
	uint8_t f[UWB_MAX_FRAME];
	struct uwb_rx rx;
	const uint8_t nslots = 16;
	const uint16_t slot_uus = 1000;

	motion_all_off();
	roster_n = 0;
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
			if (rx.type != UWB_HELLO || rx.seq != seq || rx.pl_len < UWB_HELLO_MIN) {
				continue;
			}
			count++;
			if (roster_find(rx.src) == NULL && roster_n < MAX_BOARDS) {
				roster[roster_n] = (struct node){ .addr = rx.src, .role = rx.pl[0],
								  .proto = rx.pl[32] };
				roster_n++;
				emit_hello(rx.src, rx.pl);
				if (rx.pl_len > UWB_HELLO_MIN) {
					note_motion(rx.src, rx.pl[UWB_HELLO_MIN], false);
				}
			}
		}
		uwb_idle();
		out("@S %u %d", r, count);
	}
	out("@D scan %d", roster_n + 1);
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

/* One all-pairs round: every listed board initiates once, all others respond. */
static void ring_round(const uint16_t *list, int nl, uint32_t *ok, uint32_t *total)
{
	uint16_t resp[UWB_MAX_RESP];

	for (int i = 0; i < nl && !cmd_side(); i++) {
		int m = 0;

		/* Everyone else responds, at most UWB_MAX_RESP per POLL. */
		for (int j = 0; j < nl; j++) {
			if (j != i) {
				resp[m++] = list[j];
			}
			if (m == UWB_MAX_RESP || (j == nl - 1 && m > 0)) {
				out_wait();
				*ok += (uint32_t)exchange(list[i], resp, (uint8_t)m);
				*total += (uint32_t)m;
				m = 0;
			}
		}
	}
}

/* rounds 0: until stopped. */
static void cmd_ring(uint32_t rounds, const uint16_t *list, int nl)
{
	uint32_t ok = 0;
	uint32_t total = 0;

	for (uint32_t r = 0; (rounds == 0 || r < rounds) && !stop_req; r++) {
		ring_round(list, nl, &ok, &total);
	}
	out("@D ring %u %u", ok, total);
}

/* Field calibration: the fixed boards range each other, then every tag
 * (standing still, wherever it is) ranges to them. rounds 0: until stopped.
 */
static void cmd_field(uint32_t rounds, const uint16_t *fixed, int nf, const uint16_t *tags,
		      int nt)
{
	uint32_t ok = 0;
	uint32_t total = 0;
	uint8_t n = (uint8_t)MIN(nf, UWB_MAX_RESP);

	for (uint32_t r = 0; (rounds == 0 || r < rounds) && !stop_req; r++) {
		ring_round(fixed, nf, &ok, &total);
		for (int i = 0; i < nt && !cmd_side(); i++) {
			out_wait();
			ok += (uint32_t)exchange(tags[i], fixed, n);
			total += n;
		}
	}
	out("@D field %u %u", ok, total);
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
	bool was_active; /* has polled in this session */
	bool gate;       /* motion gating sent in every RESP */
	uint8_t skip_left; /* still tag: slots it leaves out before polling again */
	int8_t lp_rep;     /* tag low power as its POLLs last said (-1: not yet) */
	uint8_t guide;     /* LED state the host last sent for it (UWB_RESP_GUIDE) */
	uint32_t guide_at; /* k_uptime_get_32() of that byte; 0 = none, never append */
};

/* A guidance byte the host has not refreshed within this long is dropped: the
 * host sends it every tracking cycle, so silence means it crashed, left or
 * stopped tracking, and the tag's own dark timeout only works if the hub stops
 * repeating the last instruction.
 */
#define GUIDE_LIVE_MS 2000

static struct trk trk[TRK_MAX];
static uint8_t trk_n;
static uint16_t trk_list[UWB_MAX_RESP];
static uint8_t trk_nl;
static uint32_t trk_period; /* UUS */
static uint32_t trk_rounds;
static bool trk_stopping;
static uint8_t trk_skip; /* slots a still, gated tag may leave out */

static struct trk *trk_find(uint16_t addr)
{
	for (int i = 0; i < trk_n; i++) {
		if (trk[i].addr == addr) {
			return &trk[i];
		}
	}
	return NULL;
}

/* ---- Anchor low power (UWB_SCHED) ---- */

#define LP_SYNC_LEAD_UUS 1000 /* the hub sets up the re-sync this early */
#define LP_SYNC_MIN_MS 500
#define LP_SYNC_MAX_MS 600000
#define LP_MISS_MAX 3         /* re-syncs without an ACK before "sync 0" */

static bool lp_on = true;
static uint32_t lp_sync_ms = 5000;
static bool lp_active;          /* this tracking session schedules the anchors */
static uint8_t lp_epoch;
static struct uwb_sched lp_s;
static uint64_t lp_start64;     /* hub period start of the current sync interval */
static bool lp_synced[UWB_SCHED_MAX_ANCHORS];
static uint8_t lp_miss[UWB_SCHED_MAX_ANCHORS];

/* The hub's DW1000 clock without the 17 s wrap; called at least every few
 * seconds while tracking.
 */
static uint64_t hub_now64(void)
{
	static uint64_t hi;
	static uint64_t last;
	uint64_t n = uwb_now();

	if (n < last) {
		hi += DTU_MASK + 1;
	}
	last = n;
	return hi + n;
}

static uint32_t lp_sync_uus(uint8_t na)
{
	return (uint32_t)tm.resp_uus + (uint32_t)(na + 1) * tm.slot_uus + 1500U;
}

/* Broadcast the schedule (op) at hub time at; with want_ack, collect the
 * anchors' ACKs and report their counters. Returns the mask of anchors
 * that answered.
 */
static uint32_t lp_send(uint8_t op, uint64_t at, bool want_ack)
{
	uint8_t f[UWB_MAX_FRAME];
	struct uwb_rx rx;
	uint16_t len = uwb_frame_header(f, UWB_SCHED, ++seq, UWB_BCAST);
	uint32_t mask = 0;
	uint64_t ts;

	lp_s.op = op;
	lp_s.ref_uus = (int32_t)(uwb_diff(uwb_tx_stamp(at), lp_start64 & DTU_MASK) /
				 (int64_t)UUS_TO_DTU);
	len = (uint16_t)(sched_put(f + len, &lp_s) - f);
	if (uwb_tx(f, len, at, want_ack) != 0 || uwb_tx_done(&ts, uwb_us_until(at) + 1500) != 0) {
		uwb_idle();
		return 0;
	}
	uint64_t end = uwb_add_uus(ts, lp_sync_uus(lp_s.na) - 1000U);
	bool arm = false;

	while (want_ack) {
		uint32_t us = uwb_us_until(end);

		if (us == 0 || uwb_rx(&rx, us, arm) != 0) {
			break;
		}
		arm = true;
		if (rx.type != UWB_ACK || rx.seq != f[2] || rx.pl_len < UWB_SCHED_ACK_LEN ||
		    rx.pl[0] != UWB_SCHED) {
			continue;
		}
		for (int j = 0; j < lp_s.na; j++) {
			if (lp_s.anchor[j] == rx.src && !(mask & BIT(j))) {
				const uint8_t *p = rx.pl;

				mask |= BIT(j);
				out("@Y %04x stat %u %u %d %u %u", rx.src, (unsigned int)get32(p + 4),
				    (unsigned int)get32(p + 8), (int16_t)get16(p + 2), get16(p + 12),
				    get16(p + 14));
			}
		}
	}
	uwb_idle();
	return mask;
}

/* Update the anchors' sync state from the ACK mask of one schedule round. */
static void lp_note(uint32_t mask, bool first)
{
	for (int j = 0; j < lp_s.na; j++) {
		if (mask & BIT(j)) {
			lp_miss[j] = 0;
			if (!lp_synced[j]) {
				lp_synced[j] = true;
				out("@Y %04x sync 1", lp_s.anchor[j]);
			}
		} else if (first) {
			out("@Y %04x sync 0", lp_s.anchor[j]);
		} else if (lp_synced[j] && ++lp_miss[j] >= LP_MISS_MAX) {
			lp_synced[j] = false;
			out("@Y %04x sync 0", lp_s.anchor[j]);
		}
	}
}

/* Tracking starts: schedule for tags at base + i * phase every period. The
 * re-sync goes right after the last tag's exchange (ex_uus each).
 */
static void lp_setup(uint64_t base64, uint8_t nt, uint32_t phase, uint32_t ex_uus)
{
	memset(&lp_s, 0, sizeof(lp_s));
	memset(lp_synced, 0, sizeof(lp_synced));
	memset(lp_miss, 0, sizeof(lp_miss));
	lp_s.epoch = ++lp_epoch;
	lp_s.period_uus = trk_period;
	lp_s.win_pre_uus = KICK_LEAD_UUS;
	lp_s.win_post_uus = MISS_WIN_UUS;
	lp_s.sync_every = (uint16_t)CLAMP((uint64_t)lp_sync_ms * UUS_PER_MS / trk_period, 1, 65535);
	lp_s.sync_off_uus = (uint32_t)(nt - 1) * phase + ex_uus - KICK_LEAD_UUS;
	lp_s.lease_ms = LP_MISS_MAX * lp_sync_ms;
	lp_s.resp_uus = tm.resp_uus;
	lp_s.slot_uus = tm.slot_uus;
	lp_s.n = nt;
	for (int i = 0; i < nt; i++) {
		lp_s.off_uus[i] = (uint32_t)i * phase;
	}
	for (int k = 1; k < trk_nl && lp_s.na < UWB_SCHED_MAX_ANCHORS; k++) {
		lp_s.anchor[lp_s.na++] = trk_list[k];
	}
	lp_start64 = base64;
}

/* Before the first tag slot: up to three rounds; anchors that answered are
 * asleep until base.
 */
static void lp_begin(void)
{
	uint32_t mask = 0;
	uint32_t all = BIT(lp_s.na) - 1U;

	for (int r = 0; r < 3 && mask != all; r++) {
		mask |= lp_send(UWB_SCHED_RUN, uwb_add_uus(uwb_now(), 1000), true);
	}
	lp_note(mask, true);
	lp_active = true;
}

/* The next schedule event, as a 64-bit hub time (UINT64_MAX: none):
 * synced anchors get a re-sync (or, after `lp anchors off`, "end") every
 * sync interval, when they are awake for it; after `lp anchors on` mid-session
 * the schedule goes out in the next period's sync slot, which every anchor
 * hears because it is receiving all the time.
 */
static uint64_t lp_next_at(void)
{
	uint64_t per = (uint64_t)trk_period * UUS_TO_DTU;
	uint64_t off = (uint64_t)lp_s.sync_off_uus * UUS_TO_DTU;

	if (lp_active) {
		return lp_start64 + lp_s.sync_every * per + off;
	}
	if (!lp_on || trk_stopping) {
		return UINT64_MAX;
	}
	/* lp_start64 follows the period starts while the anchors are not synced. */
	uint64_t lead = (uint64_t)LP_SYNC_LEAD_UUS * UUS_TO_DTU;
	uint64_t now = hub_now64();

	while (lp_start64 + off - lead < now) {
		lp_start64 += per;
	}
	return lp_start64 + off;
}

static void lp_event(void)
{
	uint64_t at = lp_next_at();

	if (!lp_active) {
		/* Mid-session start; lp_next_at() left lp_start64 at that period. */
		lp_s.epoch = ++lp_epoch;
		memset(lp_miss, 0, sizeof(lp_miss));
		lp_note(lp_send(UWB_SCHED_RUN, at & DTU_MASK, true), true);
		lp_active = true;
		return;
	}
	lp_start64 += (uint64_t)lp_s.sync_every * trk_period * UUS_TO_DTU;
	if (lp_on) {
		lp_note(lp_send(UWB_SCHED_RUN, at & DTU_MASK, true), false);
		return;
	}
	/* `lp anchors off` mid-session: "end" at the re-sync they wait for. */
	(void)lp_send(UWB_SCHED_END, at & DTU_MASK, false);
	for (int j = 0; j < lp_s.na; j++) {
		if (lp_synced[j]) {
			lp_synced[j] = false;
			out("@Y %04x sync 0", lp_s.anchor[j]);
		}
	}
	lp_active = false;
}

/* Session over: "end" at the next three tag slot times, when every synced
 * anchor is awake. ref is a period start on the grid (tag 0's due time).
 */
static void lp_stop(uint64_t ref)
{
	bool any = false;

	for (int j = 0; j < lp_s.na; j++) {
		any |= lp_synced[j];
	}
	if (any) {
		uint64_t lim = uwb_add_uus(uwb_now(), 2000);
		int sent = 0;

		for (uint32_t k = 0; sent < 3 && k < 1000; k++) {
			for (int i = 0; i < lp_s.n && sent < 3; i++) {
				uint64_t t = uwb_add_uus(ref, k * trk_period + lp_s.off_uus[i]);

				if (uwb_diff(t, lim) > 0) {
					(void)lp_send(UWB_SCHED_END, t, false);
					sent++;
					lim = uwb_add_uus(t, 2000);
				}
			}
		}
	}
	for (int j = 0; j < lp_s.na; j++) {
		if (lp_synced[j]) {
			lp_synced[j] = false;
			out("@Y %04x sync 0", lp_s.anchor[j]);
		}
	}
	lp_active = false;
}

/* ---- Idle sleep between sessions (radio thread only) ---- */

#define IDLE_LISTEN_US 2000
#define IDLE_PROGRESS_MS 1000
#define IDLE_FRAME_US 1000 /* WAKE spacing: two frames in every 2 ms listen, ~1 frame/ms */
#define IDLE_MIN_PROTO 5   /* boards that understand SLEEP */

/* Stored in flash ("hub/idle": on u8, ms u16, pending u8, given_ms u16), so
 * a hub that restarts while the boards sleep still wakes them, with the
 * interval they were given. pending is set before SLEEP goes out (an ACK
 * may be lost) and cleared only by a completed wake burst.
 */
static bool idle_on = true;
static uint16_t idle_ms = 1000;
static bool idle_pending;         /* boards may be asleep */
static uint16_t idle_given_ms;    /* the longest interval they may have been given */
static bool idle_store_ok;        /* the settings could be read: the record is trusted */
static bool idle_woke_since_boot; /* without a trusted record: one burst after boot */
static uint8_t idle_burst_id;

#ifdef CONFIG_SETTINGS
static int idle_set(const char *name, size_t len, settings_read_cb read_cb, void *cb_arg)
{
	uint8_t b[6];
	const char *next;

	if (!settings_name_steq(name, "idle", &next) || next || len != sizeof(b) ||
	    read_cb(cb_arg, b, sizeof(b)) != (ssize_t)sizeof(b)) {
		return 0;
	}
	uint16_t ms = get16(b + 1);
	uint16_t given = get16(b + 4);

	if (ms >= UWB_SLEEP_MIN_MS && ms <= UWB_SLEEP_MAX_MS) {
		idle_on = b[0] != 0;
		idle_ms = ms;
	}
	idle_pending = b[3] != 0;
	idle_given_ms = given <= UWB_SLEEP_MAX_MS ? given : UWB_SLEEP_MAX_MS;
	return 0;
}

SETTINGS_STATIC_HANDLER_DEFINE(hub_idle, "hub", NULL, idle_set, NULL, NULL);
#endif

static void idle_save(void)
{
#ifdef CONFIG_SETTINGS
	uint8_t b[6] = { idle_on ? 1U : 0U };

	(void)put16(b + 1, idle_ms);
	b[3] = idle_pending ? 1U : 0U;
	(void)put16(b + 4, idle_given_ms);
	(void)settings_save_one("hub/idle", b, sizeof(b));
#endif
}

static void idle_load(void)
{
#ifdef CONFIG_SETTINGS
	idle_store_ok = settings_load_subtree("hub") == 0;
#endif
}

/* Put the identified anchors and tags to sleep: up to three SLEEP rounds,
 * the later ones listing only the boards that have not answered. Each board
 * ACKs in its slot (its index in the list) and then sleeps, so it cannot
 * answer twice. @Y <addr> asleep 1 per ACK, then @Y sleep <acked> <listed>.
 */
static void idle_sleep_roster(void)
{
	static struct uwb_sleep_req q;
	uint8_t f[UWB_MAX_FRAME];
	struct uwb_rx rx;
	int listed = 0;
	int acked = 0;

	for (int r = 0; r < 3; r++) {
		memset(&q, 0, sizeof(q));
		q.interval_ms = idle_ms;
		q.listen_us = IDLE_LISTEN_US;
		q.resp_uus = tm.resp_uus;
		q.slot_uus = tm.slot_uus;
		for (int i = 0; i < roster_n && q.na < UWB_SLEEP_MAX_BOARDS; i++) {
			if (roster[i].role != UWB_ROLE_HUB && roster[i].proto >= IDLE_MIN_PROTO &&
			    !roster[i].asleep) {
				q.addr[q.na++] = roster[i].addr;
			}
		}
		if (r == 0) {
			listed = q.na;
			for (int i = 0; i < roster_n; i++) {
				roster[i].asleep = false;
			}
			if (q.na > 0) {
				/* Before anything is sent: a lost ACK or a hub
				 * restart must not leave boards nobody wakes.
				 */
				idle_pending = true;
				idle_given_ms = MAX(idle_given_ms, idle_ms);
				idle_save();
			}
		}
		if (q.na == 0) {
			break;
		}
		uint16_t len = uwb_frame_header(f, UWB_SLEEP, ++seq, UWB_BCAST);
		uint64_t ts;

		len = (uint16_t)(sleep_put(f + len, &q) - f);
		if (uwb_tx(f, len, 0, true) != 0 || uwb_tx_done(&ts, 2000) != 0) {
			uwb_idle();
			continue;
		}
		uint64_t end = uwb_add_uus(ts, (uint32_t)q.resp_uus +
						       (uint32_t)q.na * q.slot_uus + 1000U);
		bool arm = false;

		for (;;) {
			uint32_t us = uwb_us_until(end);

			if (us == 0 || uwb_rx(&rx, us, arm) != 0) {
				break;
			}
			arm = true;
			if (rx.type != UWB_ACK || rx.seq != f[2] || rx.pl_len < 4 ||
			    rx.pl[0] != UWB_SLEEP) {
				continue;
			}
			struct node *n = roster_find(rx.src);

			if (n != NULL && !n->asleep) {
				n->asleep = true;
				acked++;
				out("@Y %04x asleep 1", rx.src);
			}
		}
		uwb_idle();
	}
	out("@Y sleep %d %d", acked, listed);
}

/* Wake every sleeping board in range: WAKE frames back to back for longer
 * than one listen interval, each saying how long the burst still lasts.
 * `stop` (or another mode) aborts it; the boards then count as still asleep.
 */
static bool idle_wake_burst(uint32_t ms)
{
	uint8_t f[UWB_HDR_LEN + UWB_WAKE_LEN];
	uint32_t burst = ms + UWB_WAKE_US / 1000U + IDLE_LISTEN_US / 1000U + 5U + ms / 10U;
	int64_t end = k_uptime_get() + burst;
	int64_t say = 0;
	uint8_t id = ++idle_burst_id;
	bool aborted = false;

	for (uint32_t k = 0;; k++) {
		int64_t now = k_uptime_get();

		if (now >= end) {
			break;
		}
		if (now >= say) {
			out("@Y wake %u", (unsigned int)(end - now));
			say = now + IDLE_PROGRESS_MS;
		}
		if ((k & 63U) == 63U && cmd_side()) {
			aborted = true;
			break;
		}
		uint16_t len = uwb_frame_header(f, UWB_WAKE, ++seq, UWB_BCAST);
		uint8_t *p = f + len;
		int64_t t0 = k_uptime_ticks();

		*p++ = id;
		p = put32(p, (uint32_t)(end - now) * 1000U);
		if (uwb_tx(f, (uint16_t)(p - f), 0, false) == 0) {
			(void)uwb_tx_done(NULL, 2000);
		}
		/* About one frame per millisecond (the smart TX power limit). */
		int64_t used = (int64_t)k_ticks_to_us_floor64((uint64_t)(k_uptime_ticks() - t0));

		if (used < IDLE_FRAME_US) {
			k_usleep((int32_t)(IDLE_FRAME_US - used));
		}
	}
	uwb_idle();
	if (aborted) {
		out("@Y wake stopped");
		return false;
	}
	for (int i = 0; i < roster_n; i++) {
		roster[i].asleep = false;
	}
	idle_woke_since_boot = true;
	if (idle_pending || idle_given_ms != 0) {
		idle_pending = false;
		idle_given_ms = 0;
		idle_save();
	}
	out("@Y wake done");
	return true;
}

/* Before a command that needs the boards: wake them if the hub may have put
 * them to sleep (the flash record survives a restart), for as long as the
 * longest interval they may have been given. Without a readable record, one
 * burst of the longest interval after boot. False if the burst was stopped:
 * the command must not run, and the record stays for the next one.
 */
static bool idle_wake_if_needed(void)
{
	if (idle_pending) {
		return idle_wake_burst(idle_given_ms ? idle_given_ms : idle_ms);
	}
	if (!idle_store_ok && !idle_woke_since_boot) {
		return idle_wake_burst(UWB_SLEEP_MAX_MS);
	}
	return true;
}

/* lp                          query
 * lp on|off [sync_ms]         anchors (as before)
 * lp anchors on|off [sync_ms] anchors; while tracking a new sync_ms waits for the next session
 * lp tags on|off              tags: DW1000 deep sleep between polls
 * lp idle [on|off] [ms]       boards sleep between sessions, listening every ms (stored)
 * Every form prints @Y idle first and @Y lp last.
 */
static void cmd_lp(char **t, int n)
{
	int a = 1;
	bool tags = false;
	long ms = (long)lp_sync_ms;

	if (n > 1 && strcmp(t[1], "idle") == 0) {
		long im = idle_ms;
		bool on = idle_on;

		if (n > 2) {
			on = strcmp(t[2], "on") == 0;
			if ((!on && strcmp(t[2], "off") != 0) || n > 4 ||
			    (n > 3 && (!parse_long(t[3], &im) || im < UWB_SLEEP_MIN_MS ||
				       im > UWB_SLEEP_MAX_MS))) {
				out("@E usage: lp [anchors|tags|idle] [on|off] [ms]");
				return;
			}
			idle_on = on;
			idle_ms = (uint16_t)im;
			idle_save();
		}
		out("@Y idle %d %u", idle_on ? 1 : 0, (unsigned int)idle_ms);
		out("@Y lp %d %u %d", lp_on ? 1 : 0, (unsigned int)lp_sync_ms, lp_tags ? 1 : 0);
		return;
	}
	if (n > 1 && (strcmp(t[1], "anchors") == 0 || strcmp(t[1], "tags") == 0)) {
		tags = t[1][0] == 't';
		a = 2;
	}
	if (n > a) {
		bool on = strcmp(t[a], "on") == 0;

		if ((!on && strcmp(t[a], "off") != 0) || (tags && n > a + 1) || n > a + 2 ||
		    (n > a + 1 &&
		     (!parse_long(t[a + 1], &ms) || ms < LP_SYNC_MIN_MS || ms > LP_SYNC_MAX_MS))) {
			out("@E usage: lp [anchors|tags|idle] [on|off] [ms] (sync_ms %d-%d)",
			    LP_SYNC_MIN_MS, LP_SYNC_MAX_MS);
			return;
		}
		if (tags) {
			lp_tags = on;
		} else {
			lp_on = on;
			lp_sync_ms = (uint32_t)ms;
		}
	} else if (n > 1 && a == 1) {
		out("@E usage: lp [anchors|tags|idle] [on|off] [ms] (sync_ms %d-%d)",
		    LP_SYNC_MIN_MS, LP_SYNC_MAX_MS);
		return;
	}
	out("@Y idle %d %u", idle_on ? 1 : 0, (unsigned int)idle_ms);
	out("@Y lp %d %u %d", lp_on ? 1 : 0, (unsigned int)lp_sync_ms, lp_tags ? 1 : 0);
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
	uint8_t pl[1 + 4 + 12 + 1 + 6 + 1 + 1]; /* flags, NEXT, POS, MOTION, GATE, LP, GUIDE */
	uint8_t *p = pl;

	memset(&x, 0, sizeof(x));
	if (exch_from_poll(&x, poll) < -1) {
		return;
	}
	t->was_active = true;
	note_motion(t->addr, x.poll_flags, false);
	if (x.poll_flags & UWB_MF_MARK) {
		out("@X %04x mark 1", t->addr);
	}
	int8_t sl = (x.poll_flags & UWB_MF_LP) ? 1 : 0;

	if (t->lp_rep != sl) {
		t->lp_rep = sl;
		out("@Y %04x sleep %d", t->addr, sl);
	}
	t->due = uwb_add_uus(t->due, trk_period);
	bool last = trk_stopping || (trk_rounds != 0 && t->cycle + 1 >= trk_rounds);
	uint32_t next = 0;

	if (!last) {
		int64_t d = uwb_diff(t->due, poll->ts) / (int64_t)UUS_TO_DTU;

		next = (uint32_t)CLAMP(d, (int64_t)trk_period / 2, (int64_t)trk_period * 2);
	}
	/* guide_at is 32-bit ms: the subtraction wraps safely, but after ~49.7 days
	 * in one session with the host silent the age could read small again and one
	 * stale RESP go out before the next poll clears it.
	 */
	bool guide = t->guide_at != 0 && (uint32_t)(k_uptime_get_32() - t->guide_at) <= GUIDE_LIVE_MS;

	if (!guide) {
		t->guide_at = 0; /* expired: append nothing until the host sends again */
	}
	*p++ = UWB_RESP_NEXT | (t->pos_pending ? UWB_RESP_POS : 0) |
	       (IS_ENABLED(CONFIG_TWR_MOTION) ? UWB_RESP_GATE : 0) | UWB_RESP_LP |
	       (guide ? UWB_RESP_GUIDE : 0);
	p = put32(p, next);
	if (t->pos_pending) {
		for (int i = 0; i < 3; i++) {
			p = put32(p, (uint32_t)t->pos[i]);
		}
		t->pos_pending = false;
	}
#if defined(CONFIG_TWR_MOTION)
	/* The gating state goes out in every RESP, so the tag follows the hub
	 * even if one is lost. A "still" POLL leaves out the next trk_skip slots.
	 */
	*p++ = t->gate ? 1 : 0;
	*p++ = trk_skip;
	p = put32(p, trk_period);
	t->skip_left = (t->gate && (x.poll_flags & UWB_MF_STILL)) ? trk_skip : 0;
#endif
	*p++ = lp_tags ? 1 : 0; /* UWB_RESP_LP */
	if (guide) {
		*p++ = t->guide; /* UWB_RESP_GUIDE, the last field */
	}
	__ASSERT_NO_MSG((size_t)(p - pl) <= sizeof(pl));
	take_part(&x, poll, pl, (uint8_t)(p - pl));
	uwb_idle();
	t->miss = 0;
	t->active = !last;
	trk_end_cycle(t, emit(&x, false));
}

static void trk_miss(struct trk *t)
{
	if (t->skip_left != 0) {
		/* A still tag leaving out this slot, as agreed: not a miss. */
		t->skip_left--;
		t->due = uwb_add_uus(t->due, trk_period);
		return;
	}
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

	if (t->was_active) {
		/* The tag's session ended, and with it its gating. */
		struct node *r = roster_find(t->addr);

		t->gate = false;
		if (r != NULL) {
			r->gate = false;
		}
	}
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

	/* Anchor low power: room after the last tag's exchange for the schedule,
	 * kept also with it off, so `lp anchors on` works mid-session.
	 */
	bool sched = trk_nl > 1;

	lp_active = false;
	uint32_t need = sched ? lp_sync_uus(trk_nl - 1) + 1000U : 0U;

	trk_period = MAX(track_period_ms * UUS_PER_MS, (uint32_t)nt * (ex_uus + need));
	uint32_t phase = trk_period / (uint32_t)nt;
	/* Three schedule rounds before the first tag slot. */
	uint32_t lead = 5000U + ((sched && lp_on) ? 3U * (lp_sync_uus(trk_nl - 1) + 2000U) : 0U);
	uint64_t base64 = hub_now64() + (uint64_t)lead * UUS_TO_DTU;
	uint64_t base = base64 & DTU_MASK;

#if defined(CONFIG_TWR_MOTION)
	uint32_t still = (uint32_t)CONFIG_TWR_MOTION_STILL_PERIOD_MS * UUS_PER_MS;

	trk_skip = (uint8_t)MIN(255U, MAX(1U, still / trk_period) - 1U);
#else
	trk_skip = 0;
#endif
	trk_n = (uint8_t)nt;
	for (int i = 0; i < nt; i++) {
		struct node *r = roster_find(tags[i]);

		trk[i] = (struct trk){ .addr = tags[i],
				       .due = uwb_add_uus(base, (uint32_t)i * phase),
				       .gate = r != NULL && r->gate,
				       .lp_rep = -1 };
	}
	trk_rounds = rounds;
	trk_stopping = false;
	tracking = true;
	out("@A %u %u", trk_period / UUS_PER_MS, trk_nl);
	if (sched) {
		lp_setup(base64, (uint8_t)nt, phase, ex_uus);
		if (lp_on) {
			lp_begin();
		}
	}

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
		uint64_t lp_at = sched ? lp_next_at() : UINT64_MAX;
		int64_t sync_dtu = lp_at == UINT64_MAX
					   ? INT64_MAX
					   : (int64_t)(lp_at - (uint64_t)LP_SYNC_LEAD_UUS * UUS_TO_DTU -
						       hub_now64());

		if (sync_dtu < (int64_t)us * DTU_PER_US) {
			/* The schedule event comes first. */
			if (sync_dtu > 0) {
				trk_listen(MIN((uint32_t)(sync_dtu / DTU_PER_US) + 1U, 20000U));
			} else {
				lp_event();
			}
		} else if (us > 0) {
			trk_listen(MIN(us, 20000U));
		} else if (t->active) {
			trk_miss(t);
		} else {
			trk_kick(t);
		}
		report_drops();
	}
	uwb_idle();
	if (lp_active) {
		lp_stop(trk[0].due);
	}
	tracking = false;
	/* Session over: the boards sleep until the next command needs them,
	 * unless another mode is already waiting (it would wake them at once).
	 */
	if (idle_on && !have_pending) {
		idle_sleep_roster();
	}
	uint32_t cycles = 0;

	for (int i = 0; i < trk_n; i++) {
		struct node *r = roster_find(trk[i].addr);

		cycles = MAX(cycles, trk[i].cycle);
		trk[i].guide_at = 0; /* session over: no cached guidance outlives it */
		if (r != NULL) {
			r->gate = false; /* session over: the tag turned gating off */
		}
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
		usage(t[0]);
		return;
	}
	int32_t xyz[3] = { (int32_t)v[0], (int32_t)v[1], (int32_t)v[2] };
	bool acked = (fl & (UWB_POS_STORE | UWB_POS_CLEAR)) != 0;

	if (!identified(&addr, 1)) {
		return;
	}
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

/* guide <addr> <byte>: the LED state (two hex digits) for a tracked tag, sent
 * in its next tracking RESP and for GUIDE_LIVE_MS after the last one. Answers
 * nothing; a line outside a tracking session is dropped (the host's last
 * lines can cross the end of one).
 */
static void cmd_guide(char **t, int n)
{
	uint16_t addr;
	char *end;
	unsigned long v;

	if (n != 3 || !parse_addr(t[1], &addr) || strlen(t[2]) > 2 || !isxdigit((unsigned char)t[2][0]) ||
	    (t[2][1] != '\0' && !isxdigit((unsigned char)t[2][1]))) {
		usage(t[0]);
		return;
	}
	v = strtoul(t[2], &end, 16);
	if (end == t[2] || *end != '\0' || v > 0xff) {
		usage(t[0]);
		return;
	}
	if (!identified(&addr, 1)) {
		return;
	}
	struct node *r = roster_find(addr);

	if (r == NULL || r->role != UWB_ROLE_TAG) {
		usage(t[0]); /* the hub itself, or an anchor */
		return;
	}
	struct trk *k = tracking ? trk_find(addr) : NULL;

	if (k != NULL) {
		k->guide = (uint8_t)v;
		k->guide_at = MAX(k_uptime_get_32(), 1U);
	}
}

#if defined(CONFIG_TWR_MOTION)
/* motion <addr|all> <on|off>. While tracking, the setting goes out in the
 * hub's next RESP to the tag and is confirmed by its next POLL (@X gating
 * on change). Otherwise each tag gets a MOTION frame and acknowledges it.
 */
static void cmd_motion(char **t, int n)
{
	uint16_t addr = 0;
	bool all = n == 3 && strcmp(t[1], "all") == 0;

	if (n != 3 || (!all && !parse_addr(t[1], &addr)) ||
	    (strcmp(t[2], "on") != 0 && strcmp(t[2], "off") != 0)) {
		usage(t[0]);
		return;
	}
	bool on = strcmp(t[2], "on") == 0;

	if (!all) {
		struct node *r = roster_find(addr);

		if (r == NULL || r->role != UWB_ROLE_TAG) {
			out("@E %04x is not an identified tag (scan)", addr);
			return;
		}
	}
	if (tracking) {
		bool found = false;

		for (int i = 0; i < trk_n; i++) {
			struct node *r = roster_find(trk[i].addr);

			if (r == NULL || (!all && trk[i].addr != addr)) {
				continue;
			}
			found = true;
			trk[i].gate = on;
			r->gate = on;
			if ((r->mf & UWB_MF_SENSOR) && ((r->mf & UWB_MF_GATED) != 0) == on) {
				out("@X %04x gating %d", r->addr, on ? 1 : 0); /* already so */
			}
		}
		if (!found && !all) {
			out("@E busy"); /* not in this tracking session */
		}
		return;
	}
	if (all && !on) {
		motion_all_off(); /* also reaches tags the scan missed */
	}
	for (int i = 0; i < roster_n && !stop_req; i++) {
		if (roster[i].role == UWB_ROLE_TAG && (all || roster[i].addr == addr)) {
			motion_send(&roster[i], on);
		}
	}
}
#endif

/* ---- System modes ---- */

enum hub_mode {
	MODE_IDLE,
	MODE_TRACK,
	MODE_BENCH,
	MODE_FIELD,
	MODE_COUNT,
};

static const char *const mode_names[MODE_COUNT] = { "idle", "track", "bench", "field" };
static uint8_t mode;

/* Split the roster by role: fixed = the hub, then the anchors; tags after
 * them in the same array. Returns the number of fixed boards.
 */
static int roster_lists(uint16_t *list, int *ntags)
{
	int nf = 0;
	int nt = 0;

	list[nf++] = uwb_self.addr;
	for (int i = 0; i < roster_n; i++) {
		if (roster[i].role == UWB_ROLE_ANCHOR) {
			list[nf++] = roster[i].addr;
		}
	}
	for (int i = 0; i < roster_n; i++) {
		if (roster[i].role == UWB_ROLE_TAG) {
			list[nf + nt++] = roster[i].addr;
		}
	}
	*ntags = nt;
	return nf;
}

static void emit_mode(void)
{
	uint16_t list[MAX_BOARDS + 1];
	int nt;
	int na = roster_lists(list, &nt) - 1;

	out("@M %s %d %d %d", mode_names[mode], MIN(na, 3), na, nt);
}

/* Capture a Memfault heartbeat now instead of at the hourly interval. The
 * Memfault diagnostic service (MDS) then hands it to whichever Bluetooth
 * central streams diagnostics: istcal `heartbeat`, or the phone app.
 */
static void cmd_heartbeat(void)
{
	fleet_capture_heartbeat();
	out("@H %d", IS_ENABLED(FLEET_ENABLED) ? 1 : 0);
}

static void cmd_mode(char **t, int n)
{
	static uint16_t list[MAX_BOARDS + 1];
	long rounds = 0;
	int m = 0;
	int nt;
	int nf = roster_lists(list, &nt);

	if (n == 1) {
		emit_mode();
		return;
	}
	while (m < MODE_COUNT && strcmp(t[1], mode_names[m]) != 0) {
		m++;
	}
	if (m == MODE_COUNT || (n > 2 && (!parse_long(t[2], &rounds) || rounds < 0))) {
		usage(t[0]);
		return;
	}
	/* track: an anchor and a tag; field: an anchor; bench: any other board. */
	if ((m == MODE_TRACK && (nf < 2 || nt < 1)) || (m == MODE_FIELD && nf < 2) ||
	    (m == MODE_BENCH && nf + nt < 2)) {
		out("@E mode %s: too few identified boards (scan)", t[1]);
		return;
	}
	if (m != MODE_IDLE && !idle_wake_if_needed()) {
		return; /* sleeping boards first hear the wake burst; stopped: nothing runs */
	}
	if (m != MODE_TRACK) {
		motion_all_off(); /* MOT-08: calibration and idle run ungated */
	}
	mode = (uint8_t)m;
	emit_mode();
	if (m == MODE_TRACK) {
		cmd_track((uint32_t)rounds, list + nf, MIN(nt, TRK_MAX), list + 1, nf - 1);
	} else if (m == MODE_BENCH) {
		cmd_ring((uint32_t)rounds, list, nf + nt);
	} else if (m == MODE_FIELD) {
		cmd_field((uint32_t)rounds, list, nf, list + nf, nt);
	} else {
		return;
	}
	mode = MODE_IDLE;
	emit_mode();
}

static void cmd_timing(char **t, int n)
{
	long v[4];

	if (n >= 4) {
		for (int i = 0; i < 3 + (n > 4); i++) {
			if (!parse_long(t[1 + i], &v[i])) {
				usage(t[0]);
				return;
			}
		}
		if (v[0] < 300 || v[1] < 300 || v[2] < 300 || v[0] > 20000 || v[1] > 20000 ||
		    v[2] > 20000 || (n > 4 && (v[3] < 10 || v[3] > 10000))) {
			usage(t[0]);
			return;
		}
		tm.resp_uus = (uint16_t)v[0];
		tm.slot_uus = (uint16_t)v[1];
		tm.final_uus = (uint16_t)v[2];
		if (n > 4) {
			track_period_ms = (uint32_t)v[3];
		}
	} else if (n != 1) {
		usage(t[0]);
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
		if (idle_wake_if_needed()) {
			cmd_scan(n > 1 && parse_long(t[1], &a) && a > 0 ? (uint32_t)a : 3U);
		}
	} else if (strcmp(t[0], "mode") == 0) {
		cmd_mode(t, n);
	} else if (strcmp(t[0], "pair") == 0) {
		if (n < 4 || !parse_addr(t[1], &x) || !parse_addr(t[2], &y) || x == y ||
		    !parse_long(t[3], &a) || a < 1) {
			usage(t[0]);
			return;
		}
		if (identified(&x, 1) && identified(&y, 1)) {
			if (idle_wake_if_needed()) {
				cmd_pair(x, y, (uint32_t)a);
			}
		}
	} else if (strcmp(t[0], "ring") == 0) {
		int nl = n == 3 ? parse_list(t[2], l1, MAX_BOARDS) : -1;

		if (nl < 2 || !parse_long(t[1], &a) || a < 1) {
			usage(t[0]);
			return;
		}
		if (identified(l1, nl)) {
			if (idle_wake_if_needed()) {
				cmd_ring((uint32_t)a, l1, nl);
			}
		}
	} else if (strcmp(t[0], "track") == 0) {
		int nt = n == 4 ? parse_list(t[2], l1, TRK_MAX) : -1;
		int na = n == 4 ? parse_list(t[3], l2, MAX_BOARDS) : -1;

		if (nt < 1 || na < 0 || !parse_long(t[1], &a) || a < 0) {
			usage(t[0]);
			return;
		}
		if (identified(l1, nt) && identified(l2, na)) {
			if (idle_wake_if_needed()) {
				cmd_track((uint32_t)a, l1, nt, l2, na);
			}
		}
	} else if (strcmp(t[0], "setcal") == 0) {
		if (n < 3 || !parse_addr(t[1], &x) || !parse_long(t[2], &a) ||
		    (n > 3 && !parse_long(t[3], &b))) {
			usage(t[0]);
			return;
		}
		if (identified(&x, 1)) {
			if (idle_wake_if_needed()) {
				cmd_setcal(x, a, b);
			}
		}
	} else if (strcmp(t[0], "setpos") == 0) {
		if (idle_wake_if_needed()) {
			cmd_setpos(t, n);
		}
	} else if (strcmp(t[0], "sleep") == 0) {
		idle_sleep_roster(); /* explicit: also with idle sleep off */
	} else if (strcmp(t[0], "wake") == 0) {
		(void)idle_wake_burst(MAX(idle_ms, idle_given_ms));
	} else if (strcmp(t[0], "timing") == 0) {
		cmd_timing(t, n);
	} else if (strcmp(t[0], "raw") == 0) {
		if (n != 2 || !parse_long(t[1], &a)) {
			usage(t[0]);
			return;
		}
		raw_mode = a != 0;
		cmd_timing(t, 1);
	} else if (strcmp(t[0], "heartbeat") == 0) {
		cmd_heartbeat();
	} else if (strcmp(t[0], "lp") == 0) {
		cmd_lp(t, n);
	} else if (strcmp(t[0], "guide") == 0) {
		cmd_guide(t, n);
#if defined(CONFIG_TWR_MOTION)
	} else if (strcmp(t[0], "motion") == 0) {
		if (idle_wake_if_needed()) {
			cmd_motion(t, n);
		}
#endif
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
		struct hub_cmd whole = c; /* split() cuts c.line into words */
		int n = split(c.line, t, MAX_TOK);
		uint8_t saved = reply_link;

		if (n == 0) {
			continue;
		}
		reply_link = c.link;
		if (strcmp(t[0], "stop") == 0) {
			stop_req = true;
		} else if (strcmp(t[0], "mode") == 0) {
			if (n == 1) {
				emit_mode();
			} else {
				/* A new mode ends the running command; any mode
				 * but idle then starts from hub_run().
				 */
				stop_req = true;
				if (strcmp(t[1], mode_names[MODE_IDLE]) != 0) {
					pending = whole;
					have_pending = true;
				} else {
					idle_off_req = true;
				}
			}
		} else if (strcmp(t[0], "id") == 0) {
			cmd_id();
		} else if (strcmp(t[0], "heartbeat") == 0) {
			cmd_heartbeat();
		} else if (strcmp(t[0], "lp") == 0) {
			cmd_lp(t, n); /* also while tracking: applied at the next poll / sync slot */
		} else if (strcmp(t[0], "guide") == 0) {
			cmd_guide(t, n); /* also while any mode runs: the host sends it every cycle */
		} else if (strcmp(t[0], "setpos") == 0 && tracking) {
			cmd_setpos(t, n);
#if defined(CONFIG_TWR_MOTION)
		} else if (strcmp(t[0], "motion") == 0 && tracking) {
			cmd_motion(t, n);
#endif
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
	idle_load();
	node_apply_calibration();
	cmd_id();
	for (;;) {
		bool got = have_pending;

		if (got) {
			c = pending;
			have_pending = false;
		} else {
			got = k_msgq_get(&hub_cmdq, &c, K_MSEC(100)) == 0;
		}
		if (got) {
			reply_link = c.link;
			stop_req = false;
			exec(c.line);
			uwb_idle();
			if (idle_off_req) {
				idle_off_req = false;
				motion_all_off();
			}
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

/* No help text: CONFIG_SHELL_HELP is off to save flash, and the string
 * would still be linked in. The commands are listed at the top of this file.
 */
SHELL_CMD_ARG_REGISTER(uwb, NULL, "", cmd_uwb, 2, MAX_TOK - 1);
#endif
