/* SPDX-License-Identifier: Apache-2.0 */
/*
 * UWB frame format and radio helpers shared by every role.
 *
 * Every frame is an IEEE 802.15.4 data frame on PAN 0xDECA with 16-bit
 * addresses:
 *
 *   0-1 frame control 0x41 0x88   2 sequence   3-4 PAN (LE)
 *   5-6 destination (LE)          7-8 source   9 frame type   10.. payload
 *
 * followed by the 2-byte FCS the DW1000 appends. All multi-byte payload
 * fields are little-endian. Timestamps are the low 32 bits of the DW1000's
 * 40-bit clock (15.65 ps units); every interval in an exchange is far below
 * the 67 ms at which 32 bits wrap.
 *
 * Only the radio-owning thread (main) may call these functions. The
 * DW1000 interrupt line only wakes that thread (dw_port.c).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define UWB_PAN 0xdecau
#define UWB_BCAST 0xffffu
#define UWB_HDR_LEN 10
#define UWB_FCS_LEN 2
#define UWB_MAX_FRAME 127
#define UWB_MAX_PAYLOAD (UWB_MAX_FRAME - UWB_HDR_LEN - UWB_FCS_LEN)

/* Most responders one POLL can name (FINAL carries one timestamp each). */
#define UWB_MAX_RESP 8

/* Frame format version, printed in @I and sent in HELLO. */
#define UWB_PROTO_VERSION 5

/* 1 UWB microsecond (UUS) = 65536 DW1000 time units = 1.0256 us. */
#define UUS_TO_DTU 65536ULL
#define DTU_MASK 0xffffffffffULL /* 40-bit DW1000 clock */

enum uwb_type {
	UWB_DISCOVER = 0x01, /* hub -> all: who is there */
	UWB_HELLO = 0x02,    /* node -> hub: identity, calibration, position */
	UWB_CMD = 0x10,      /* hub -> initiator: run one exchange (or start tracking) */
	UWB_POLL = 0x21,     /* initiator -> all: names the responders and their slots */
	UWB_RESP = 0x22,     /* responder -> initiator, in its slot */
	UWB_FINAL = 0x23,    /* initiator -> all: its TX and RX timestamps */
	UWB_REPORT = 0x24,   /* responder -> hub, in its slot: its timestamps and diagnostics */
	UWB_SETCAL = 0x30,   /* hub -> node: store an antenna delay */
	UWB_SETPOS = 0x31,   /* hub -> node: position */
	UWB_MOTION = 0x32,   /* hub -> tag or all: u8 motion gating 0/1 (ACK only if unicast) */
	UWB_SCHED = 0x33,    /* hub -> anchor or all: receive-window schedule (anchor low power) */
	UWB_SLEEP = 0x34,    /* hub -> all: sleep between sessions, listening every interval */
	UWB_WAKE = 0x35,     /* hub -> all: wake burst; time left to its end */
	UWB_ACK = 0x3f,      /* node -> hub: result of SETCAL / SETPOS / MOTION / SCHED / SLEEP */
};

enum uwb_role {
	UWB_ROLE_HUB = 0,
	UWB_ROLE_ANCHOR = 1,
	UWB_ROLE_TAG = 2,
};

/* CMD sub-commands. */
#define UWB_CMD_EXCH 1  /* one exchange with the listed responders */
#define UWB_CMD_TRACK 2 /* tag: start hub-scheduled tracking */

/* RESP flags. NEXT, POS, GATE, LP and GUIDE only in the hub's response to a
 * tracking tag; the fields follow in this order.
 */
#define UWB_RESP_NEXT 0x01   /* u32 next_uus follows: poll again this long after this poll; 0 = stop */
#define UWB_RESP_POS 0x02    /* 3 x i32 position (mm) follows */
#define UWB_RESP_MOTION 0x04 /* u8 motion flags (UWB_MF_*) of the responder follow */
#define UWB_RESP_GATE 0x08   /* u8 gating 0/1, u8 skip, u32 period_uus follow: while still,
			      * the tag may leave out `skip` slots of period_uus after this poll */
#define UWB_RESP_LP 0x10     /* u8 tag low power 0/1 follows: DW1000 deep sleep between polls */
#define UWB_RESP_GUIDE 0x20  /* u8 LED state (UWB_GUIDE_* or 2 bits per LED) follows; always the last field */

/* Motion flags: the first payload byte of a POLL, the UWB_RESP_MOTION byte
 * and the last HELLO byte. 0 from boards without motion detection.
 */
#define UWB_MF_SENSOR 0x01 /* accelerometer present; the other bits are valid */
#define UWB_MF_MOVING 0x02 /* motion within the last CONFIG_TWR_MOTION_HOLD_MS */
#define UWB_MF_GATED 0x04  /* motion gating on (only ever set by the hub) */
#define UWB_MF_STILL 0x08  /* POLL only: the tag skips the slots the hub allowed */
#define UWB_MF_LP 0x10     /* POLL only: the tag's DW1000 sleeps between polls */
#define UWB_MF_MARK 0x20   /* POLL only: the button was pressed since the last poll */

/* The UWB_RESP_GUIDE byte: 2 bits per LED, the distance band on that axis:
 * 0 off, 1 far, 2 medium, 3 near (the tag pulses slower the nearer it is),
 * or one of these reserved values. The host has its own copy of these.
 */
#define UWB_GUIDE_LOST 0xFF   /* no trusted position fix */
#define UWB_GUIDE_MARKED 0xFE /* the mark was recorded */

/* Optional last byte of a TRACK CMD (after the plan). */
#define UWB_TRACK_LP 0x01 /* the tag may deep-sleep its DW1000 between polls */

/* SETPOS flags. */
#define UWB_POS_STORE 0x01     /* fixed boards: keep in flash */
#define UWB_POS_HEARTBEAT 0x02 /* capture a Memfault heartbeat afterwards */
#define UWB_POS_CLEAR 0x04     /* forget the position (flash and RAM) */
#define UWB_POS_KEEP 0x08      /* tags: do not expire after 5 s */

/* Exchange timing, all in UUS, carried in every CMD and POLL so the hub can
 * retune it at run time:
 *   responder k sends RESP   at poll_rx  + resp + k * slot
 *   initiator sends FINAL    at poll_tx  + resp + n * slot + final
 *   responder k sends REPORT at final_rx + resp + k * slot
 */
struct uwb_timing {
	uint16_t resp_uus;
	uint16_t slot_uus;
	uint16_t final_uus;
};

/* Received-signal diagnostics of one frame, raw DW1000 register values.
 * The host turns them into first-path and total receive power (dBm).
 */
struct uwb_diag {
	uint16_t fp_amp1;
	uint16_t fp_amp2;
	uint16_t fp_amp3;
	uint16_t cir_pwr;
	uint16_t pacc;
};

/* One received frame. ts is the 40-bit RX timestamp. */
struct uwb_rx {
	uint8_t buf[UWB_MAX_FRAME];
	uint16_t len;
	uint64_t ts;
	uint8_t seq;
	uint8_t type;
	uint16_t dst;
	uint16_t src;
	const uint8_t *pl;
	uint16_t pl_len;
};

/* Identity of this board, filled in by uwb_radio_init(). */
struct uwb_self {
	uint16_t addr;
	uint8_t hwid[8];
	char hwid_hex[17];
	uint32_t otp_ant_delay;
	uint16_t ant_delay; /* per-direction delay in use (TX = RX) */
	uint32_t cal_id;
	uint8_t role;
};

extern struct uwb_self uwb_self;

/* Bring up the DW1000 (channel 5, 64 MHz PRF, 6.8 Mbps, preamble 128) and
 * derive this board's UWB address from its hardware ID. Returns 0 or a
 * negative errno; the board keeps running Bluetooth either way.
 */
int uwb_radio_init(uint8_t role);

/* Program the antenna delay (TX and RX) into the DW1000. */
void uwb_set_ant_delay(uint16_t delay);

/* Fill the frame header; returns the header length. */
uint16_t uwb_frame_header(uint8_t *f, uint8_t type, uint8_t seq, uint16_t dst);

/* Transmit a frame (header included, FCS excluded). at_dtu == 0 sends at
 * once, otherwise at that 40-bit DW1000 time. With expect_resp the receiver
 * turns on right after the transmission. Returns 0 or -ETIME if the
 * scheduled time had already passed (nothing is sent).
 */
int uwb_tx(const uint8_t *frame, uint16_t len, uint64_t at_dtu, bool expect_resp);

/* Wait up to timeout_us for the frame started by uwb_tx() to leave; returns
 * 0 and its 40-bit TX timestamp (antenna delay included) in *ts (may be
 * NULL), or -ETIMEDOUT with the radio idle.
 */
int uwb_tx_done(uint64_t *ts, uint32_t timeout_us);

/* The antenna-referenced TX timestamp a frame scheduled at at_dtu will get
 * (the DW1000 ignores the low 9 bits of the scheduled time).
 */
uint64_t uwb_tx_stamp(uint64_t at_dtu);

/* Receive the next frame addressed to this board (or broadcast) within
 * timeout_us. arm turns the receiver on first; pass false when a preceding
 * uwb_tx(..., expect_resp = true) already did. Frames for other boards and
 * receive errors re-arm the receiver and keep waiting. Returns 0 with the
 * receiver off, or -ETIMEDOUT with the receiver off.
 */
int uwb_rx(struct uwb_rx *rx, uint32_t timeout_us, bool arm);

/* Like uwb_rx(), but also returns frames addressed to other boards. The hub
 * uses it to overhear exchanges it is not part of.
 */
int uwb_rx_any(struct uwb_rx *rx, uint32_t timeout_us, bool arm);

/* Diagnostics of the frame just received (call before re-arming). */
void uwb_read_diag(struct uwb_diag *d);

/* Turn the radio off (idle) and clear pending events. */
void uwb_idle(void);

/* Deep sleep (low-power mode, CONFIG_TWR_LP_DW_SLEEP). uwb_sleep() puts the
 * DW1000 into DEEPSLEEP (about 1 uA instead of about 13 mA idle); its clock
 * and system time stop. uwb_wake() wakes it through the SPI chip select,
 * restores the full configuration and the antenna delay, and leaves it
 * idle, about UWB_WAKE_US later. If the chip does not answer it is reset
 * and initialised again. Returns 0, or a negative errno if the DW1000 is
 * lost. DW1000 timestamps from before the sleep are meaningless after it.
 */
#define UWB_WAKE_US 7000
void uwb_sleep(void);
int uwb_wake(void);

/* Low-power counters since boot, for `uwb lp`. */
struct uwb_lp_stats {
	uint32_t sleeps;
	uint32_t wake_fail; /* wake-ups that needed a full reset */
	uint32_t wake_us_last;
	uint32_t wake_us_max;
	uint64_t asleep_ms; /* total time the DW1000 spent in deep sleep */
	/* Anchor low power (CONFIG_TWR_LP_ANCHOR_SYNC). */
	uint32_t windows;   /* receive windows opened while synced */
	uint32_t polls;     /* POLLs answered while synced */
	uint32_t syncs;     /* schedules received (start and refresh) */
	uint32_t lease_exp; /* sessions left because the hub's refreshes stopped */
	int32_t drift_us_last; /* refresh arrival: expected minus actual (CPU clock) */
	uint32_t drift_us_max; /* largest |drift| */
	/* Idle sleep between sessions (CONFIG_TWR_LP_IDLE_SLEEP). */
	uint32_t idle_listens;  /* listen windows opened while asleep */
	uint32_t idle_heard;    /* frames received in those windows */
	uint32_t idle_wakes;    /* idle sleeps ended by the hub's wake burst */
	uint64_t idle_awake_ms; /* DW1000 awake time while in idle sleep */
};
extern struct uwb_lp_stats uwb_lp;

/* Current DW1000 time, 40 bits. */
uint64_t uwb_now(void);

/* DW1000 time us microseconds after t. */
uint64_t uwb_add_us(uint64_t t, uint32_t us);

/* Microseconds from now until DW1000 time t (0 if already past). */
uint32_t uwb_us_until(uint64_t t);

/* a - b on the 40-bit clock, as a signed value. */
static inline int64_t uwb_diff(uint64_t a, uint64_t b)
{
	int64_t d = (int64_t)((a - b) & DTU_MASK);

	return d > (int64_t)(DTU_MASK >> 1) ? d - (int64_t)(DTU_MASK + 1) : d;
}

static inline uint64_t uwb_add_uus(uint64_t t, uint32_t uus)
{
	return (t + (uint64_t)uus * UUS_TO_DTU) & DTU_MASK;
}

/* Distance in millimetres from the four asymmetric DS-TWR intervals (DW1000
 * units): Ra/Da on the initiator, Rb/Db on the responder. Integer only.
 * Returns false if the intervals are inconsistent.
 */
bool uwb_dstwr_mm(uint32_t ra, uint32_t rb, uint32_t da, uint32_t db, int32_t *mm);

/* UWB microseconds to microseconds (1 UUS = 1.0256 us). */
static inline uint32_t uwb_uus_to_us(uint32_t uus)
{
	return (uint32_t)(((uint64_t)uus * UUS_TO_DTU * 10ULL) / 638976ULL);
}

/* Little-endian helpers for payload building. */
static inline uint8_t *put16(uint8_t *p, uint16_t v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
	return p + 2;
}

static inline uint8_t *put32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
	p[2] = (uint8_t)(v >> 16);
	p[3] = (uint8_t)(v >> 24);
	return p + 4;
}

static inline uint16_t get16(const uint8_t *p)
{
	return (uint16_t)(p[0] | (p[1] << 8));
}

static inline uint32_t get32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
	       ((uint32_t)p[3] << 24);
}
