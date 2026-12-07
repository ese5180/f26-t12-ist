/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Behaviour common to every role: the one-poll, many-responses DS-TWR
 * exchange, calibration and position handling, and the listen loop that
 * anchors and tags run.
 *
 * One exchange, initiator I with responders R0..Rn-1 (n <= UWB_MAX_RESP):
 *
 *   I  -> all   POLL    names R0..Rn-1 and the timing
 *   Rk -> I     RESP    at poll_rx  + resp + k * slot
 *   I  -> all   FINAL   at poll_tx  + resp + n * slot + final, with I's
 *                       POLL and FINAL TX times and every RESP RX time
 *   Rk -> hub   REPORT  at final_rx + resp + k * slot, with Rk's POLL RX,
 *                       RESP TX and FINAL RX times and FINAL diagnostics
 *
 * The hub overhears or takes part in every exchange, so it holds all four
 * DS-TWR intervals for each pair and forwards them to the PC. With n
 * responders an exchange costs 2n + 2 frames instead of 3n.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "uwb_radio.h"

/* Everything one board learns about one exchange. */
struct uwb_exch {
	uint8_t seq;
	uint16_t init;
	uint8_t n;
	uint16_t resp[UWB_MAX_RESP];
	struct uwb_timing tm;

	uint8_t poll_flags; /* UWB_MF_* of the initiator, first byte of its POLL */

	/* Initiator side: own, or from the FINAL frame. */
	bool have_poll;
	bool have_final;
	uint8_t rxmask; /* bit k: initiator received Rk's RESP */
	uint32_t poll_tx;
	uint32_t final_tx;
	uint32_t resp_rx[UWB_MAX_RESP];
	uint64_t poll_tx40;  /* initiator only: full POLL TX time */
	uint64_t final_ref;  /* FINAL TX (initiator) or RX time, 40 bits */

	/* Responder side: own, or from REPORT frames. */
	uint8_t repmask; /* bit k: Rk's timestamps are known */
	uint32_t poll_rx[UWB_MAX_RESP];
	uint32_t resp_tx[UWB_MAX_RESP];
	uint32_t final_rx[UWB_MAX_RESP];
	struct uwb_diag diag[UWB_MAX_RESP];
	uint8_t resp_mf[UWB_MAX_RESP]; /* initiator: UWB_MF_* each responder sent */

	/* Extra fields in R0's RESP, used by the hub to steer a tracking tag. */
	bool have_next;
	uint32_t next_uus;
	bool have_pos;
	int32_t pos[3];
	bool have_gate;
	bool gate;
	uint8_t gate_skip;
	uint32_t gate_period; /* UUS */
	bool have_lp;
	bool lp_sleep; /* tag low power on (UWB_RESP_LP) */
	bool have_guide;
	uint8_t guide; /* LED state from the hub (UWB_RESP_GUIDE) */
};

/* Encode the timing and responder list (shared by CMD and POLL payloads);
 * returns the end of the written data.
 */
uint8_t *exch_put_plan(uint8_t *p, const struct uwb_exch *x);

/* Decode a plan written by exch_put_plan(); false if malformed. */
bool exch_get_plan(const uint8_t *p, uint16_t len, struct uwb_exch *x);

/* Slot of addr in the exchange's responder list, or -1. */
int exch_slot(const struct uwb_exch *x, uint16_t addr);

/* Run an exchange as initiator (x: seq, n, resp, tm, poll_flags filled in). poll_at is
 * the 40-bit time for the POLL, or 0 for now. Fills the initiator side.
 */
int exch_initiate(struct uwb_exch *x, uint64_t poll_at);

/* Fill x from a received POLL. Returns this board's slot, or -1 if it is not
 * named, or -2 if the POLL is malformed.
 */
int exch_from_poll(struct uwb_exch *x, const struct uwb_rx *poll);

/* Answer a POLL in `slot` and wait for the FINAL. resp_pl/resp_len is the
 * RESP payload (NULL for the plain one). With report, also send the REPORT
 * frame. Fills this board's responder entry and the initiator side.
 */
int exch_respond(struct uwb_exch *x, const struct uwb_rx *poll, int slot,
		 const uint8_t *resp_pl, uint8_t resp_len, bool report);

/* Hub: after the FINAL (sent, received or overheard at x->final_ref),
 * collect the REPORT frames of all responders not in skip_mask.
 */
void exch_collect(struct uwb_exch *x, uint8_t skip_mask);

/* Hub: overhear an exchange it is not part of, from its POLL on. */
int exch_observe(struct uwb_exch *x, const struct uwb_rx *poll);

/* Intervals and distance for responder k; false if data is missing or bad. */
bool exch_range(const struct uwb_exch *x, int k, uint32_t iv[4], int32_t *mm);

/* Reload the stored calibration into the radio (nominal delay without
 * one), and on fixed boards report the stored position to the fleet layer.
 */
void node_apply_calibration(void);

/* Format the @I identity line (no newline). */
int node_identity(char *buf, size_t len);

/* Length of the HELLO payload: role, hardware ID (8), factory delay word (4),
 * delay in use (2), calibration ID (4), has-position flag, position (3 x 4),
 * protocol version, firmware version (3), motion flags (UWB_MF_*). Boards
 * before motion detection send the first UWB_HELLO_MIN bytes.
 */
#define UWB_HELLO_LEN 37
#define UWB_HELLO_MIN 36

/* Build the HELLO payload; returns its length (UWB_HELLO_LEN). */
uint16_t node_hello_payload(uint8_t *p);

/* tracking_active bookkeeping: true while good exchanges keep coming. */
void node_note_result(bool ok);

/* Ask the radio thread to run `cycles` DW1000 deep-sleep/wake cycles of
 * sleep_ms each and check the chip after every wake-up (@L lines). Picked up
 * within about 100 ms while the board is idle. CONFIG_TWR_LP_DW_SLEEP only.
 */
void node_request_sleeptest(uint32_t cycles, uint32_t sleep_ms);

/* ---- Anchor low power: the hub's receive-window schedule (UWB_SCHED) ----
 *
 * While tracking, the hub broadcasts a schedule to the anchors. Times are in
 * UUS on the hub's clock, relative to a "period start" that lies ref_uus
 * before the frame's TX timestamp (ref_uus < 0: the start is still ahead).
 * Tag slot i of period k is at start + k * period + off[i]; the hub's next
 * re-sync (a SCHED broadcast) is at start + sync_every * period + sync_off.
 * An anchor listens from win_pre before a tag slot to win_post after it
 * (plus its own drift guard), answers every SCHED in ACK slot j (its index
 * in anchor[]) at RX + resp + j * slot, and goes back to receiving all the
 * time on op 0, or once lease_ms passes without a re-sync.
 *
 * Payload: op u8, epoch u8, period u32, win_pre u16, win_post u16,
 * sync_every u16, sync_off u32, lease_ms u32, resp u16, slot u16, ref i32,
 * n u8, off[n] u32, na u8, anchor[na] u16.
 *
 * ACK payload: UWB_SCHED, rc i8, drift_us i16 (re-sync arrival: actual
 * minus expected, CPU clock), windows u32, polls u32, wake_fail u16,
 * lease_exp u16.
 */
#define UWB_SCHED_MAX_SLOTS 8
#define UWB_SCHED_MAX_ANCHORS (UWB_MAX_RESP - 1)
#define UWB_SCHED_ACK_LEN 16

enum { UWB_SCHED_END = 0, UWB_SCHED_RUN = 1 };

struct uwb_sched {
	uint8_t op;
	uint8_t epoch;
	uint32_t period_uus;
	uint16_t win_pre_uus;
	uint16_t win_post_uus;
	uint16_t sync_every;
	uint32_t sync_off_uus;
	uint32_t lease_ms;
	uint16_t resp_uus;
	uint16_t slot_uus;
	int32_t ref_uus;
	uint8_t n;
	uint32_t off_uus[UWB_SCHED_MAX_SLOTS];
	uint8_t na;
	uint16_t anchor[UWB_SCHED_MAX_ANCHORS];
};

/* Encode / decode a SCHED payload; sched_parse() is false if malformed. */
uint8_t *sched_put(uint8_t *p, const struct uwb_sched *s);
bool sched_parse(const uint8_t *p, uint16_t len, struct uwb_sched *s);

/* Idle sleep between sessions (UWB_SLEEP, UWB_WAKE), shared with the hub.
 *
 * SLEEP payload (broadcast): interval_ms u16, listen_us u16, resp_uus u16,
 * slot_uus u16, na u8, addr[na] u16. A listed board ACKs (what = UWB_SLEEP)
 * at its RX time + resp_uus + index * slot_uus, then sleeps and listens for
 * listen_us every interval_ms.
 *
 * WAKE payload (broadcast, sent back to back): burst_id u8, left_us u32
 * (from this frame to the end of the burst).
 */
#define UWB_SLEEP_MAX_BOARDS 32
#define UWB_SLEEP_MIN_MS 100
#define UWB_SLEEP_MAX_MS 10000
#define UWB_WAKE_LEN 5

struct uwb_sleep_req {
	uint16_t interval_ms;
	uint16_t listen_us;
	uint16_t resp_uus;
	uint16_t slot_uus;
	uint8_t na;
	uint16_t addr[UWB_SLEEP_MAX_BOARDS];
};

/* Encode / decode a SLEEP payload; sleep_parse() is false if malformed. */
uint8_t *sleep_put(uint8_t *p, const struct uwb_sleep_req *s);
bool sleep_parse(const uint8_t *p, uint16_t len, struct uwb_sleep_req *s);

/* `uwb idle off`: a sleeping board leaves idle sleep at its next listen. */
void node_request_idle_exit(void);

/* Anchor and tag main loop; never returns. */
void node_run(void);
