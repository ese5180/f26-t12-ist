/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The tag's mark button (sw0, P0.2, pull-up, active low).
 *
 * A stagehand stands the prop where it belongs and presses the button; the
 * tag reports it as UWB_MF_MARK in its next POLL and the host records the
 * tag's position as the scene's target.
 *
 * The press is debounced off the radio thread (a GPIO interrupt and a delayable work item) and latched in one atomic
 * holding the press time. The latch is one-shot (a long or bouncy press is
 * one press), expires MARK_LATCH_MS after the press, and is cleared when a
 * tracking session starts: a tag only polls while tracking, so a press made
 * while idle must not be delivered in a later session.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define MARK_LATCH_MS 10000

#ifdef CONFIG_TWR_GUIDE_MARK_BUTTON

/* Configure the button and its interrupt. Call once at boot. */
void mark_init(void);

/* The pending press as a nonzero token, or 0 if none (or it has expired).
 * Does not clear it: call mark_consume() once the POLL carrying it was sent.
 */
uint32_t mark_peek(void);

/* Clear the latch if it still holds the press that mark_peek() returned
 * (a newer press made meanwhile stays latched).
 */
void mark_consume(uint32_t token);

/* Drop any pending press (start of a tracking session). */
void mark_clear(void);

/* True once per press, clearing the latch. */
bool mark_take(void);

#else

static inline void mark_init(void) {}
static inline uint32_t mark_peek(void) { return 0; }
static inline void mark_consume(uint32_t token) { (void)token; }
static inline void mark_clear(void) {}
static inline bool mark_take(void) { return false; }

#endif
