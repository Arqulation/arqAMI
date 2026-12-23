/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The keyboard: a small computer of its own that sends each key's change to CIA A's serial port, a bit at a time,
// and waits for the Amiga to pull the data line low before the next (Hardware Reference Manual, appendix G).
#include "ami.h"

#include <string.h>

enum { TESTING, READY, SENDING, WAITING };
#define MICROSECONDS(n) ((n) * 71u / 20)   // in colour clocks
#define NEVER UINT64_MAX
enum { KEY_CAPS = 0x62, CODE_LOST = 0xF9, CODE_START = 0xFD, CODE_END = 0xFE };
enum { AGAIN_LOST = 1, AGAIN_LAST = 2 };

void keyboardPower(struct Ami* a) {
	struct AmiKeyboard* const k = &a->m.chips.keyboard;
	memset(k, 0, sizeof(*k));
	k->state = TESTING;
	k->starting = 1;
	k->next = a->m.chips.clock + MICROSECONDS(200000);
}

static void put(struct AmiKeyboard* k, uint8_t code) {
	if (k->queued < sizeof(k->queue)) {
		k->queue[k->queued++] = code;
	}
}

static void changes(struct Ami* a, int from, int to) {
	struct AmiKeyboard* const k = &a->m.chips.keyboard;
	for (int key = from; key < to && k->queued < sizeof(k->queue); key++) {
		uint8_t const bit = (uint8_t) (1u << (key & 7));
		bool const down = a->input.keys[key >> 3] & bit;
		if (down == !!(k->known[key >> 3] & bit)) {
			continue;
		}
		k->known[key >> 3] ^= bit;
		if (key != KEY_CAPS) {
			put(k, (uint8_t) (key | (down ? 0 : 0x80)));
		} else if (down) {
			// It says only that it was pushed, and whether its light went on
			k->caps ^= 1;
			put(k, (uint8_t) (key | (k->caps ? 0 : 0x80)));
		}
	}
}

void keyboardFrame(struct Ami* a) {
	struct AmiKeyboard* const k = &a->m.chips.keyboard;
	if (k->starting) {
		return;
	}
	// Shift and its like first, so that a key pressed with one in the same frame has it
	changes(a, 0x60, 0x68);
	changes(a, 0, 0x60);
	if (k->state == READY && k->next == NEVER && k->queued) {
		k->next = a->m.chips.clock;
		ciasRun(a);
	}
}

static void send(struct AmiKeyboard* k, uint8_t code, uint8_t bits) {
	k->sending = (uint8_t) (code << 1 | code >> 7);   // the up or down bit goes last
	k->bits = bits;
	k->step = 0;
	k->state = SENDING;
}

static void ready(struct AmiKeyboard* k) {
	if (k->again & AGAIN_LOST) {
		k->again &= (uint8_t) ~AGAIN_LOST;
		send(k, CODE_LOST, 8);
	} else if (k->again & AGAIN_LAST) {
		k->again = 0;
		send(k, k->last, 8);
	} else if (k->queued) {
		k->last = k->queue[0];
		memmove(k->queue, k->queue + 1, --k->queued);
		send(k, k->last, 8);
	} else {
		k->state = READY;
		k->next = NEVER;
	}
}

static void step(struct Ami* a) {
	struct AmiKeyboard* const k = &a->m.chips.keyboard;
	struct Cia* const cia = &a->m.cia[0];
	switch (k->state) {
	case READY:
		ready(k);
		return;
	case TESTING:
	case WAITING:
		// No answer: it clocks out 1s until there is one
		k->again = k->starting ? 0 : AGAIN_LOST | AGAIN_LAST;
		send(k, 0xFF, 1);
		return;
	}
	k->next += MICROSECONDS(20);
	switch (k->step++) {
	case 0:
		ciaSp(cia, !(k->sending & 0x80));   // (a 1 is low)
		break;
	case 1:
		ciaCnt(cia, false);
		break;
	case 2:
		k->shaken = 0;
		ciaCnt(cia, true);
		break;
	default:
		k->sending = (uint8_t) (k->sending << 1);
		k->step = 0;
		if (!--k->bits) {
			ciaSp(cia, true);
			k->state = WAITING;
			k->next += MICROSECONDS(143000);
			keyboardLine(a);
		}
	}
}

void keyboardRun(struct Ami* a) {
	struct AmiKeyboard* const k = &a->m.chips.keyboard;
	while (k->next <= a->m.chips.clock) {
		step(a);
	}
}

// The Amiga's end of the data line: low while CIA A's serial port is an output with a 0 on it
void keyboardLine(struct Ami* a) {
	struct AmiKeyboard* const k = &a->m.chips.keyboard;
	const struct Cia* const cia = &a->m.cia[0];
	if (cia->cra & 0x40 && !cia->spOut) {
		k->shaken = 1;
	} else if (k->shaken && k->state == WAITING) {
		k->shaken = 0;
		if (k->starting) {
			// In step with the Amiga for the first time: the keys that are down already, between two codes
			k->starting = 0;
			put(k, CODE_START);
			for (int key = 0; key < 0x68 && k->queued < sizeof(k->queue) - 1; key++) {
				if (a->input.keys[key >> 3] >> (key & 7) & 1 && key != KEY_CAPS) {
					k->known[key >> 3] |= (uint8_t) (1u << (key & 7));
					put(k, (uint8_t) key);
				}
			}
			put(k, CODE_END);
		}
		k->state = READY;
		k->next = a->m.chips.clock + MICROSECONDS(100);
	}
}

void keyboardLoaded(struct Ami* a) {
	struct AmiKeyboard* const k = &a->m.chips.keyboard;
	uint64_t const now = a->m.chips.clock;
	k->state &= 3;
	k->step &= 3;
	k->bits = k->state != SENDING || (k->bits && k->bits <= 8) ? k->bits : 1;
	k->queued = k->queued > sizeof(k->queue) ? 0 : k->queued;
	if (k->next < now || (k->next != NEVER && k->next > now + MICROSECONDS(1000000)) || (k->next == NEVER && k->state != READY)) {
		k->next = now;
	}
}
