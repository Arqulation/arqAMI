/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The CDTV's CD board. What its registers and the drive's commands do is as the machine's own cdtv.device (35.9) uses
// them. Where that doesn't settle something, the comment says so.
#include "ami.h"

#include <string.h>

enum { CD_STOPPED, CD_IDLE, CD_READING, CD_PLAYING, CD_PAUSED };
enum { NOW_READY = 0x01, NOW_PLAYING = 0x04, NOW_FAILED = 0x10, NOW_TURNING = 0x20, NOW_DISC = 0x40 };
enum { LINE_FRAME = 0x02, LINE_CHANGED = 0x04, LINE_BYTE = 0x08, LINES = 0x1F };   // on the 6525's port C
enum { PORT_DATA = 0x01, PORT_OFF = 0x02, PORT_BIT = 0x20, PORT_CLOCK = 0x40, PORT_LATCH = 0x80 };   // and its port B
enum { CONTROL_ASKS = 0x10, CONTROL_RESET = 0x40, CONTROL_COUNTS = 0x80, ASK_DONE = 0x30 };
enum { PLAY_ON = 0x11, PLAY_PAUSED = 0x12, PLAY_DONE = 0x13, PLAY_NONE = 0x15 };
enum { NO_SECTOR = -1000 };

static uint32_t colorHz(const struct Ami* a) { return a->ntsc ? 3579545 : 3546895; }
// (Guesses: how long the drive takes over a byte, and over a command that moves nothing)
static uint32_t byteClocks(const struct Ami* a) { return colorHz(a) / 10000; }
static uint32_t doneClocks(const struct Ami* a) { return colorHz(a) / 1000; }

// The disc, once the drive has it turning and has read what's on it
static bool found(const struct Ami* a) { return a->disc && !a->m.cdtv.foundAt; }

static int32_t leadOut(const struct Ami* a) { return found(a) ? (int32_t) a->disc->toc.tracks[100].lba : 0; }

bool cdtvAsks(const struct Ami* a) {
	const struct AmiCdtv* const t = &a->m.cdtv;
	return a->model == AMI_CDTV && ((t->control & CONTROL_ASKS && t->asks) || (t->mode & 1 && t->latch & t->mask & LINES));
}

int32_t cdtvVolume(const struct Ami* a) { return ((a->m.cdtv.dac >> 4 & 0x3FF) + 3) >> 2; }

// --- The drive

static void quiet(struct Ami* a) {
	if (a->m.akiko.playing) {
		chipsSound(a);
		a->m.akiko.playing = 0;
	}
}

static uint8_t condition(const struct Ami* a) {
	const struct AmiCdtv* const t = &a->m.cdtv;
	return (uint8_t) ((t->doneAt ? 0 : NOW_READY) | (t->state >= CD_PLAYING ? NOW_PLAYING : 0) | (t->failed ? NOW_FAILED : 0) |
		(found(a) && t->state != CD_STOPPED ? NOW_TURNING : 0) | (found(a) ? NOW_DISC : 0));
}

static void answer(struct Ami* a, const uint8_t* data, unsigned size) {
	struct AmiCdtv* const t = &a->m.cdtv;
	memcpy(t->answers, data, size);
	t->answerSize = (uint8_t) size;
	t->answerAtByte = t->answerThere = 0;
	t->answerAt = a->m.chips.clock + byteClocks(a);
}

static uint32_t three(const uint8_t* p) { return (uint32_t) p[0] << 16 | (uint32_t) p[1] << 8 | p[2]; }

// A place as a sector's number or, if asked, in minutes, seconds and frames
static void place(uint8_t* p, int32_t lba, bool msf) {
	uint8_t m = 0, s = 0, f = 0;
	if (msf) {
		LBA_to_AMSF(lba, &m, &s, &f);
	} else {
		m = (uint8_t) (lba >> 16), s = (uint8_t) (lba >> 8), f = (uint8_t) lba;
	}
	p[0] = m, p[1] = s, p[2] = f;
}

static int trackAt(const struct Ami* a, int32_t lba) {
	const struct Toc* const toc = &a->disc->toc;
	int track = toc->first_track;
	while (track < toc->last_track && lba >= (int32_t) toc->tracks[track + 1].lba) {
		track++;
	}
	return track;
}

static void answerPlace(struct Ami* a, bool msf) {
	const struct AmiCdtv* const t = &a->m.cdtv;
	uint8_t p[13] = { t->state == CD_PLAYING ? PLAY_ON : t->state == CD_PAUSED ? PLAY_PAUSED : t->ended };
	if (found(a)) {
		int32_t const at = a->m.akiko.playing ? a->m.akiko.heard : t->at;
		int const track = trackAt(a, at);
		const struct TocTrack* const q = &a->disc->toc.tracks[track];
		int32_t const into = at - (int32_t) q->lba;
		p[1] = (uint8_t) (0x10 | (q->control & 15));
		p[2] = (uint8_t) track;
		p[3] = into >= 0;
		place(p + 5, at, msf);
		// (Within the track the time starts at 0)
		place(p + 9, (into < 0 ? -into : into) - (msf ? 150 : 0), msf);
	}
	answer(a, p, sizeof(p));
}

static void answerTrack(struct Ami* a, bool msf, unsigned track) {
	uint8_t p[8] = { 0 };
	const struct Toc* const toc = found(a) ? &a->disc->toc : NULL;
	if (toc && track >= toc->first_track && track <= toc->last_track) {
		p[1] = (uint8_t) (0x10 | (toc->tracks[track].control & 15));
		p[2] = (uint8_t) track;
		place(p + 5, (int32_t) toc->tracks[track].lba, msf);
	}
	answer(a, p, sizeof(p));
}

static void answerDisc(struct Ami* a) {
	uint8_t p[5] = { 0 };
	if (found(a)) {
		p[0] = a->disc->toc.first_track, p[1] = a->disc->toc.last_track;
		place(p + 2, leadOut(a), true);
	}
	answer(a, p, sizeof(p));
}

// The head goes to a sector. (How long it takes isn't known: a tenth of a second and up to four more across the disc,
// and a second for the motor, is what such drives had)
static uint64_t seek(struct Ami* a, int32_t to) {
	struct AmiCdtv* const t = &a->m.cdtv;
	uint32_t const far = (uint32_t) (to > t->at ? to - t->at : t->at - to), tenth = colorHz(a) / 10;
	uint64_t const time = tenth + (uint64_t) tenth * 4 * far / 333000 + (t->state == CD_STOPPED ? tenth * 10 : 0);
	t->at = to;
	return a->m.chips.clock + time;
}

static void play(struct Ami* a, int32_t from, int32_t to) {
	struct AmiCdtv* const t = &a->m.cdtv;
	quiet(a);
	if (from >= to || from < -150 || from >= leadOut(a)) {
		t->state = t->state == CD_STOPPED ? CD_STOPPED : CD_IDLE;
		t->ended = PLAY_NONE;
		return;
	}
	t->sectorAt = seek(a, from);
	t->end = to < leadOut(a) ? to : leadOut(a);
	t->state = CD_PLAYING;
}

static int32_t trackPlace(const struct Ami* a, unsigned track) {
	const struct Toc* const toc = &a->disc->toc;
	return track > toc->last_track ? leadOut(a) : (int32_t) toc->tracks[track < toc->first_track ? toc->first_track : track].lba;
}

static void obey(struct Ami* a) {
	struct AmiCdtv* const t = &a->m.cdtv;
	const uint8_t* const p = t->command;
	uint8_t const which = p[0];
	switch (which) {
	case 0x81:
		answer(a, (uint8_t[]) { condition(a) }, 1);
		return;
	case 0x82: {   // what went wrong, of which only that something did is told
		uint8_t const e[6] = { 0, 0, t->failed };
		t->failed = 0;
		answer(a, e, sizeof(e));
		return;
	}
	case 0x87: answerPlace(a, p[1] & 2); return;
	case 0x89: answerDisc(a); return;
	case 0x8A: answerTrack(a, p[1] & 2, p[2]); return;
	}
	t->doneAt = a->m.chips.clock + doneClocks(a);
	t->failed = 0;
	if (!found(a) && which < 0x10 && which != 5) {
		t->failed = 1;
		return;
	}
	switch (which) {
	case 0x01:
		quiet(a);
		t->doneAt = seek(a, (int32_t) three(p + 2) < leadOut(a) ? (int32_t) three(p + 2) : 0);
		t->state = CD_IDLE;
		break;
	case 0x02: {
		int32_t const from = (int32_t) three(p + 1), many = p[4] << 8 | p[5];
		quiet(a);
		t->held = t->given = 0;
		if (from + many > leadOut(a)) {
			t->failed = 1;
			t->state = CD_IDLE;
			break;
		}
		// (Going on from where it was takes no time)
		bool const on = t->state == CD_IDLE && from == t->at && t->sectorAt > a->m.chips.clock;
		t->sectorAt = on ? t->sectorAt : from == t->at && t->state == CD_IDLE ? a->m.chips.clock + colorHz(a) / 75 : seek(a, from);
		t->at = from;
		t->end = from + many;
		t->state = many ? CD_READING : CD_IDLE;
		break;
	}
	case 0x04:
		if (t->state == CD_STOPPED) {
			t->doneAt = seek(a, 0);
			t->state = CD_IDLE;
		}
		break;
	case 0x05:
		quiet(a);
		t->state = CD_STOPPED;
		break;
	case 0x09: play(a, (int32_t) three(p + 1), (int32_t) (three(p + 1) + three(p + 4))); break;
	case 0x0A: play(a, AMSF_to_LBA(p[1], p[2], p[3]), AMSF_to_LBA(p[4], p[5], p[6])); break;
	case 0x0B: {   // from a track and index to another, whose index 1 it stops before
		int32_t const from = trackPlace(a, p[1]), to = trackPlace(a, p[4] > 1 ? p[3] + 1u : p[3]);
		play(a, from, to);
		break;
	}
	case 0x84:
		if ((p[2] || p[3]) && p[1] != 0x81) {
			unsigned const size = (unsigned) (p[2] << 8 | p[3]);
			t->size = size == 2048 || size == 2336 || size == 2340 || size == 2352 ? (uint16_t) size : t->size;
		}
		break;
	case 0x8B:
		if (p[1] & 0x80 && t->state == CD_PAUSED) {
			t->state = CD_PLAYING;
			t->sectorAt = a->m.chips.clock + colorHz(a) / 75;
		} else if (!(p[1] & 0x80) && t->state == CD_PLAYING) {
			quiet(a);
			t->state = CD_PAUSED;
		}
		break;
	}
}

// The head is past a sector
static void sector(struct Ami* a) {
	struct AmiCdtv* const t = &a->m.cdtv;
	if (t->state == CD_PLAYING) {
		struct AmiAkiko* const k = &a->m.akiko;
		if (t->at >= t->end) {
			quiet(a);
			t->state = CD_IDLE;
			t->ended = PLAY_DONE;
			t->latch |= LINE_CHANGED;
			return;
		}
		chipsSound(a);
		k->phase = k->playing && k->phase > 588 * AMI_SOUND_HZ ? k->phase - 588 * AMI_SOUND_HZ : 0;
		k->heard = t->at++;
		k->playing = 1;
		a->discSector = NO_SECTOR;
		return;
	}
	if (t->given < t->held) {
		return;   // (it waits for what it has to be taken)
	}
	uint8_t raw[CD_SECTOR];
	if (!a->disc || !a->disc->read(a->disc->with, t->at, raw, NULL)) {
		memset(raw, 0, sizeof(raw));
	}
	unsigned const from = t->size == 2352 ? 0 : t->size == 2340 ? 12 : raw[15] == 2 && t->size == 2048 ? 24 : 16;
	memcpy(t->buffer, raw + from, t->size);
	t->held = t->size;
	t->given = 0;
	if (t->dma && !t->dmaAt) {
		t->dmaAt = a->m.chips.clock;
	}
	if (++t->at >= t->end) {
		t->state = CD_IDLE;
	}
}

// --- The DMA controller

static uint8_t* memory(struct Ami* a, uint32_t at) {
	uint8_t* const fast = amiFast(a, at);
	return fast ? fast : at < 0x200000 ? a->chip + (at & (amiModels[a->model].chipSize - 1)) : NULL;
}

static void move(struct Ami* a) {
	struct AmiCdtv* const t = &a->m.cdtv;
	t->dmaAt = 0;
	if (!t->dma || (t->portB & (PORT_DATA | PORT_OFF)) != PORT_DATA) {
		return;
	}
	while (t->count && t->given + 1 < t->held) {
		uint8_t* const to = memory(a, t->address & 0xFFFFFE);
		if (to) {
			to[0] = t->buffer[t->given], to[1] = t->buffer[t->given + 1];
		}
		t->given += 2;
		t->address += 2;
		t->count--;
	}
	if (!t->count) {
		t->dma = 0;
		t->asks |= t->control & CONTROL_COUNTS ? ASK_DONE : 0;
	}
}

// --- Time

static uint64_t sooner(uint64_t x, uint64_t y) { return y < x ? y : x; }

uint64_t cdtvNext(const struct Ami* a) {
	const struct AmiCdtv* const t = &a->m.cdtv;
	if (a->model != AMI_CDTV) {
		return UINT64_MAX;
	}
	uint64_t next = t->frameAt;
	next = t->answerAt ? sooner(next, t->answerAt) : next;
	next = t->doneAt ? sooner(next, t->doneAt) : next;
	next = t->dmaAt ? sooner(next, t->dmaAt) : next;
	next = t->foundAt ? sooner(next, t->foundAt) : next;
	return t->state == CD_READING || t->state == CD_PLAYING ? sooner(next, t->sectorAt) : next;
}

void cdtvRun(struct Ami* a) {
	struct AmiCdtv* const t = &a->m.cdtv;
	uint64_t const now = a->m.chips.clock;
	if (cdtvNext(a) > now) {
		return;
	}
	while (t->frameAt <= now) {
		t->frameAt += colorHz(a) / 75;
		t->latch |= LINE_FRAME;
	}
	if (t->answerAt && t->answerAt <= now) {
		t->answerAt = 0;
		t->answerThere = 1;
		t->latch |= LINE_BYTE;
	}
	if (t->foundAt && t->foundAt <= now) {
		t->foundAt = 0;
		t->state = CD_IDLE;
		t->latch |= LINE_CHANGED;
	}
	if (t->doneAt && t->doneAt <= now) {
		t->doneAt = 0;
		t->latch |= LINE_CHANGED;
	}
	while ((t->state == CD_READING || t->state == CD_PLAYING) && t->sectorAt <= now) {
		t->sectorAt += colorHz(a) / 75;
		sector(a);
	}
	if (t->dmaAt && t->dmaAt <= now) {
		move(a);
	}
}

// The drive looks for a disc. (How long that takes isn't known: 4 seconds is a guess. It matters at power-on: with the
// disc there within 2.5 seconds the machine skips its own opening pictures, and then has less memory in one piece than
// some discs' programs need; from 3 seconds on it's right)
static void look(struct Ami* a) {
	struct AmiCdtv* const t = &a->m.cdtv;
	t->state = CD_STOPPED;
	t->foundAt = a->disc ? a->m.chips.clock + (uint64_t) colorHz(a) * 4 : 0;
}

void cdtvDisc(struct Ami* a) {
	struct AmiCdtv* const t = &a->m.cdtv;
	quiet(a);
	look(a);
	t->ended = PLAY_NONE;
	t->at = 0;
	t->held = t->given = 0;
	a->discSector = NO_SECTOR;
	t->latch |= LINE_CHANGED;
	ciasRun(a);
}

// --- Its registers

static uint8_t portRead(struct AmiCdtv* t, unsigned reg) {
	switch (reg) {
	case 0: return (uint8_t) (t->portA & t->ddrA) | (uint8_t) ~t->ddrA;
	case 1: return (uint8_t) (t->portB & t->ddrB) | (uint8_t) ~t->ddrB;
	case 2: return t->mode & 1 ? (uint8_t) (t->latch | (t->latch & t->mask & LINES ? 0 : 0x20)) : 0xFF;   // (the lines are high at rest)
	case 3: return t->ddrA;
	case 4: return t->ddrB;
	case 5: return t->mask;
	case 6: return t->mode;
	}
	uint8_t const now = t->latch & t->mask & LINES;
	t->latch &= (uint8_t) ~now;
	return now;
}

static void portWrite(struct Ami* a, unsigned reg, uint8_t v) {
	struct AmiCdtv* const t = &a->m.cdtv;
	switch (reg) {
	case 0: t->portA = v; break;
	case 1: {
		uint8_t const up = v & ~t->portB;
		t->portB = v;
		if (up & PORT_CLOCK) {
			t->dacShift = (uint16_t) (t->dacShift >> 1 | (v & PORT_BIT ? 0x8000 : 0));   // (the lowest bit is sent first)
		}
		if (up & PORT_LATCH) {
			chipsSound(a);
			t->dac = t->dacShift;
		}
		if (t->dma && !t->dmaAt) {
			t->dmaAt = a->m.chips.clock + 1;
		}
		break;
	}
	case 2: t->latch &= t->mode & 1 ? v : 0xFF; break;
	case 3: t->ddrA = v; break;
	case 4: t->ddrB = v; break;
	case 5: t->mask = v; break;
	case 6:
		t->latch = v & 1 && !(t->mode & 1) ? 0 : t->latch;
		t->mode = v;
		break;
	}
}

static uint8_t driveRead(struct Ami* a) {
	struct AmiCdtv* const t = &a->m.cdtv;
	if (!t->answerThere) {
		return 0xFF;
	}
	uint8_t const v = t->answers[t->answerAtByte++ & 15];
	t->answerThere = 0;
	t->answerAt = t->answerAtByte < t->answerSize ? a->m.chips.clock + byteClocks(a) : 0;
	return v;
}

static void driveWrite(struct Ami* a, uint8_t v) {
	struct AmiCdtv* const t = &a->m.cdtv;
	if (!t->commandSize) {
		t->answerAt = t->answerThere = t->answerSize = 0;   // (what was left of the last answer is gone)
	}
	t->command[t->commandSize++] = v;
	if (t->commandSize == (t->command[0] == 0x81 ? 1 : 7)) {
		t->commandSize = 0;
		obey(a);
	}
}

// Before the system gives it a place it says what it is at $E80000, as amiRead's board of memory does
static bool asks(const struct Ami* a, uint32_t address) { return !a->m.cdtv.boardAt && !a->m.cdtv.boardOff && address >> 16 == 0xE8; }

bool cdtvAt(const struct Ami* a, uint32_t address) {
	return a->model == AMI_CDTV && (asks(a, address) || (a->m.cdtv.boardAt && address >> 16 == a->m.cdtv.boardAt));
}

uint16_t cdtvRead(struct Ami* a, uint32_t address, bool upper, bool lower) {
	struct AmiCdtv* const t = &a->m.cdtv;
	if (asks(a, address)) {
		// (64 KB, Commodore's number 514, its product 3)
		static const uint8_t what[8] = { 0xC1, 3, 0, 0, 0x02, 0x02, 0, 0 };
		unsigned const at = address >> 2 & 0x3F;
		uint8_t const v = at < 8 ? what[at] : 0, half = address & 2 ? v & 15 : v >> 4;
		return (uint16_t) ((at && at != 16 ? half ^ 15 : half) << 12 | 0xFFF);
	}
	ciasRun(a);
	uint32_t const reg = address & 0xFE;
	uint16_t v = 0xFFFF;
	if (reg == 0x40) {
		v = (uint16_t) (0xFF00 | t->asks | (t->given < t->held ? 0 : 1));
	} else if (reg == 0x42) {
		v = (uint16_t) (0xFF00 | t->control);
	} else if (reg == 0xA0 && lower) {
		v = (uint16_t) (0xFF00 | driveRead(a));
	} else if (reg >= 0xB0 && reg < 0xC0 && lower) {
		v = (uint16_t) (0xFF00 | portRead(t, reg >> 1 & 7));
	} else if (reg >= 0xE0) {
		cdtvWrite(a, address, 0, upper, lower);   // (these act on any access)
	}
	ciasRun(a);
	return v;
}

void cdtvWrite(struct Ami* a, uint32_t address, uint16_t data, bool upper, bool lower) {
	struct AmiCdtv* const t = &a->m.cdtv;
	uint32_t const reg = address & 0xFE;
	if (asks(a, address)) {
		if (upper && reg == 0x48) {
			t->boardAt = (uint8_t) ((data >> 8 & 0xF0) | t->boardLow);
		} else if (upper && reg == 0x4A) {
			t->boardLow = (uint8_t) (data >> 12);
		} else if (upper && reg == 0x4C) {
			t->boardOff = 1;
		}
		return;
	}
	ciasRun(a);
	switch (reg) {
	case 0x42:
		if (lower) {
			t->control = (uint8_t) data;
			if (data & CONTROL_RESET) {
				quiet(a);
				t->state = found(a) ? CD_IDLE : CD_STOPPED;
				t->commandSize = 0;
				t->answerAt = t->doneAt = t->held = t->given = t->answerThere = 0;
			}
		}
		break;
	case 0x80: t->count = (t->count & 0xFFFF) | (uint32_t) data << 16; break;
	case 0x82: t->count = (t->count & 0xFFFF0000) | data; break;
	case 0x84: t->address = (t->address & 0xFFFF) | (uint32_t) data << 16; break;
	case 0x86: t->address = (t->address & 0xFFFF0000) | data; break;
	case 0xA0:
		if (lower) {
			driveWrite(a, (uint8_t) data);
		}
		break;
	case 0xE0:
		t->dma = 1;
		t->dmaAt = a->m.chips.clock + 64;   // (a guess)
		break;
	case 0xE2:
		t->dma = 0;
		t->dmaAt = 0;
		break;
	case 0xE4: t->asks = 0; break;
	default:
		if (reg >= 0xB0 && reg < 0xC0 && lower) {
			portWrite(a, reg >> 1 & 7, (uint8_t) data);
		}
		break;
	}
	ciasRun(a);
}

// --- Power

void cdtvReset(struct Ami* a) {
	struct AmiCdtv* const t = &a->m.cdtv;
	memset(t, 0, offsetof(struct AmiCdtv, kept));
	t->size = 2048;
	t->frameAt = a->m.chips.clock + colorHz(a) / 75;
	look(a);
	t->ended = PLAY_NONE;
}

void cdtvLoaded(struct Ami* a) {
	struct AmiCdtv* const t = &a->m.cdtv;
	uint64_t const now = a->m.chips.clock, most = (uint64_t) colorHz(a) * 10;
	uint64_t* const times[] = { &t->answerAt, &t->doneAt, &t->sectorAt, &t->frameAt, &t->dmaAt, &t->foundAt };
	for (unsigned i = 0; i < 6; i++) {
		*times[i] = *times[i] && (*times[i] > now + most || *times[i] + most < now) ? now : *times[i];
	}
	t->frameAt = t->frameAt ? t->frameAt : now;
	t->size = t->size == 2336 || t->size == 2340 || t->size == 2352 ? t->size : 2048;
	t->held = t->held > CDTV_BUFFER ? 0 : t->held;
	t->given = t->given > t->held ? t->held : t->given;
	t->commandSize = t->commandSize > 6 ? 0 : t->commandSize;
	t->answerSize = t->answerSize > 16 ? 0 : t->answerSize;
	t->foundAt = a->disc ? t->foundAt : 0;
	t->state = t->state > CD_PAUSED || !found(a) ? CD_STOPPED : t->state;
	t->at = t->at < -150 || t->at > leadOut(a) ? 0 : t->at;
	t->end = t->end > leadOut(a) ? leadOut(a) : t->end;
}
