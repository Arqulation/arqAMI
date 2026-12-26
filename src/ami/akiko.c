/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Akiko. No description of it was published: the registers and what the drive is told and answers are as the CD32's
// own cd.device, cdg.library and nonvolatile.library (40.60) use them. Where they don't settle something, the comment
// says so.
#include "ami.h"

#include <string.h>

enum { ASK_SUBCODE = 1u << 31, ASK_ANSWER = 1 << 28, ASK_SENT = 1 << 27, ASK_SECTOR = 1 << 26, ASK_OVERFLOW = 1 << 25 };
enum { CONTROL_SUBCODE = 1u << 31, CONTROL_DATA = 1 << 26 };
enum { CD_STOPPED, CD_PAUSED, CD_RUNNING };
enum { CD_DATA, CD_AUDIO, CD_CONTENTS };
enum { SAID_ERROR = 0x80, SAID_PLAYING = 0x08, SAID_TURNING = 0x02 };
enum { NO_SECTOR = -1000 };
enum { SCAN_STEP = 10 };

static uint32_t colorHz(const struct Ami* a) { return a->ntsc ? 3579545 : 3546895; }
// (Guesses: a byte each way every tenth of a millisecond, and how long a lid stays open)
static uint32_t byteClocks(const struct Ami* a) { return colorHz(a) / 10000; }
static uint32_t lidClocks(const struct Ami* a) { return colorHz(a); }

static uint8_t* memory(struct Ami* a, uint32_t at) { return a->chip + (at & (AMI_CHIP_MOST - 1)); }

static int32_t leadOut(const struct Ami* a) { return a->disc ? (int32_t) a->disc->toc.tracks[100].lba : 0; }

bool akikoAsks(const struct Ami* a) { return a->model == AMI_CD32 && a->m.akiko.status & a->m.akiko.enable; }

// --- The drive

static void answer(struct Ami* a, const uint8_t* data, unsigned size) {
	struct AmiAkiko* const k = &a->m.akiko;
	uint8_t sum = 0xFF;
	if (k->answerIn == k->answerOut) {
		k->answerAt = a->m.chips.clock + byteClocks(a);
	}
	for (unsigned i = 0; i < size; i++) {
		k->answers[k->answerIn++] = data[i];
		sum = (uint8_t) (sum - data[i]);
	}
	k->answers[k->answerIn++] = sum;
}

static uint8_t condition(const struct Ami* a) {
	const struct AmiAkiko* const k = &a->m.akiko;
	return (uint8_t) (!a->disc ? SAID_ERROR : (k->state != CD_STOPPED ? SAID_TURNING : 0) |
		(k->what == CD_AUDIO && k->state != CD_STOPPED ? SAID_PLAYING : 0));
}

static void answerCondition(struct Ami* a, uint8_t which) { answer(a, (uint8_t[]) { which, condition(a) }, 2); }

static void position(uint8_t* p, int32_t lba) {
	uint8_t m, s, f;
	LBA_to_AMSF(lba, &m, &s, &f);
	p[0] = U8_to_BCD(m), p[1] = U8_to_BCD(s), p[2] = U8_to_BCD(f);
}

// Where the head is, as subcode Q has it
static void answerPlace(struct Ami* a, uint8_t which) {
	struct AmiAkiko* const k = &a->m.akiko;
	uint8_t p[15] = { which, condition(a) };
	int32_t const at = k->playing ? k->heard : k->at;
	const struct Toc* const toc = a->disc ? &a->disc->toc : NULL;
	if (toc && at >= -150) {
		int track = toc->first_track;
		while (track < toc->last_track && at >= (int32_t) toc->tracks[track + 1].lba) {
			track++;
		}
		const struct TocTrack* const t = &toc->tracks[track];
		int32_t const into = at - (int32_t) t->lba;
		p[3] = (uint8_t) (t->control << 4 | 1);
		p[4] = U8_to_BCD((uint8_t) track);
		p[5] = into >= 0;
		position(p + 6, (into < 0 ? -into : into) - 150);
		position(p + 10, at);
	} else {
		p[1] |= SAID_ERROR;
	}
	answer(a, p, sizeof(p));
}

// The lead-in has an entry a sector, each of them three times: the first track's number, the last one's, where the
// lead-out is, and then the tracks
static void answerContents(struct Ami* a) {
	struct AmiAkiko* const k = &a->m.akiko;
	const struct Toc* const toc = &a->disc->toc;
	unsigned const tracks = toc->last_track - toc->first_track + 1u, entry = k->tocAt / 3;
	uint8_t p[15] = { 6, condition(a) };
	unsigned const track = entry < 3 ? entry == 1 ? toc->last_track : entry == 2 ? 100 : toc->first_track : toc->first_track + entry - 3;
	p[3] = (uint8_t) (toc->tracks[track].control << 4 | 1);
	p[5] = entry < 3 ? (uint8_t) (0xA0 + entry) : U8_to_BCD((uint8_t) track);
	if (entry < 2) {
		p[10] = U8_to_BCD((uint8_t) track);
		p[11] = entry ? 0 : toc->disc_type;
	} else {
		position(p + 10, (int32_t) toc->tracks[track].lba);
	}
	answer(a, p, sizeof(p));
	k->tocAt = (uint16_t) ((k->tocAt + 1) % ((tracks + 3) * 3));
}

static void quiet(struct Ami* a) {
	if (a->m.akiko.playing) {
		chipsSound(a);
		a->m.akiko.playing = 0;
	}
}

static int32_t place(const uint8_t* p) {
	return BCD_is_valid(p[0]) && BCD_is_valid(p[1]) && BCD_is_valid(p[2]) ? AMSF_to_LBA(BCD_to_U8(p[0]), BCD_to_U8(p[1]), BCD_to_U8(p[2])) : INT32_MAX;
}

// To run from one place to another: [7]'s top bit is for data, its bits 2 and 3 are for scanning on and back, [8]'s
// bit 6 is for the double speed, and [10]'s bit 2 is off for the lead-in
static void run(struct Ami* a) {
	struct AmiAkiko* const k = &a->m.akiko;
	const uint8_t* const p = k->command;
	quiet(a);
	if (!a->disc) {
		k->state = CD_STOPPED;
		return;
	}
	int32_t const was = k->at, from = place(p + 1), to = place(p + 4);
	k->what = p[7] & 0x80 ? CD_DATA : p[10] & 4 ? CD_AUDIO : CD_CONTENTS;
	k->scan = k->what == CD_AUDIO ? p[7] >> 2 & 3 : 0;
	k->twice = k->what == CD_DATA && p[8] & 0x40;
	k->at = from < leadOut(a) ? from : leadOut(a);
	k->end = to < leadOut(a) ? to : leadOut(a);
	k->tocAt = 0;
	// (How long the head takes isn't known: a tenth of a second and up to three more across the disc, and the motor's
	// start before it, is what such drives had)
	uint32_t const far = (uint32_t) (was > k->at ? was - k->at : k->at - was), tenth = colorHz(a) / 10;
	k->sectorAt = a->m.chips.clock + tenth + (uint64_t) tenth * 3 * far / 333000 + (k->state == CD_STOPPED ? tenth * 10 : 0);
	k->sectorRest = 0;
	k->state = CD_RUNNING;
}

// A command's bytes after its first, whose low half says which it is and whose high half comes back in the answer
static unsigned commandLength(uint8_t which) {
	static const uint8_t length[16] = { 1, 2, 1, 1, 12, 2, 1, 1, 4, 1, 1, 1, 1, 1, 1, 1 };
	return length[which & 15];
}

static void obey(struct Ami* a) {
	struct AmiAkiko* const k = &a->m.akiko;
	uint8_t const which = k->command[0];
	switch (which & 15) {
	case 1:
		quiet(a);
		k->state = CD_STOPPED;
		k->what = CD_DATA;
		answerCondition(a, which);
		break;
	case 2:
		quiet(a);
		k->state = k->state == CD_RUNNING ? CD_PAUSED : k->state;
		answerCondition(a, which);
		break;
	case 3:
		if (k->state == CD_PAUSED) {
			k->state = CD_RUNNING;
			k->sectorAt = a->m.chips.clock + colorHz(a) / 75;
		}
		answerCondition(a, which);
		break;
	case 4:
		run(a);
		answerCondition(a, which);
		break;
	case 5:   // the light, in bit 0
		if (k->command[1] & 0x80) {
			answer(a, (uint8_t[]) { which, 0 }, 2);
		}
		break;
	case 6: answerPlace(a, which); break;
	case 7: {   // whether there's a disc, and the drive's name, which nothing here reads
		uint8_t p[20] = { which, a->disc != NULL };
		k->present = p[1];
		answer(a, p, sizeof(p));
		break;
	}
	}
}

// The head is past a sector
static void sector(struct Ami* a) {
	struct AmiAkiko* const k = &a->m.akiko;
	if (k->what == CD_CONTENTS) {
		answerContents(a);
		return;
	}
	if (k->at >= k->end || k->at < -150) {
		quiet(a);
		k->state = CD_PAUSED;
		if (k->what == CD_AUDIO) {
			k->what = CD_DATA;   // (for the condition: it plays no more)
			answerCondition(a, 4);
		}
		return;
	}
	if (k->what == CD_AUDIO) {
		// (What's heard is a sector behind the head)
		chipsSound(a);
		k->phase = k->playing && k->phase > 588 * AMI_SOUND_HZ ? k->phase - 588 * AMI_SOUND_HZ : 0;
		k->heard = k->at;
		k->playing = 1;
		a->discSector = NO_SECTOR;
		if (k->control & CONTROL_SUBCODE) {
			// Two halves of 128 bytes in turn; the register is left past the last byte
			uint8_t const half = k->subcode & 0x80 ? 0 : 0x80;
			uint8_t* const to = memory(a, (k->commands & ~UINT32_C(0x3FF)) + 0x100 + half);
			if (!a->disc->read(a->disc->with, k->at, NULL, to)) {
				memset(to, 0, CD_SUBCODE);
			}
			k->subcode = half + CD_SUBCODE;
			k->status |= ASK_SUBCODE;
		}
		k->at += k->scan == 1 ? SCAN_STEP : k->scan ? -SCAN_STEP : 1;
		return;
	}
	if (k->control & CONTROL_DATA) {
		unsigned const buffer = k->counter & 15;
		if (k->wanted >> buffer & 1) {
			uint8_t* const to = memory(a, (k->data & ~UINT32_C(0xFFFF)) + buffer * 0x1000);
			// (As it is on the disc, but for the first four bytes: what was wrong with it, and its number)
			if (!a->disc->read(a->disc->with, k->at, to, NULL)) {
				memset(to, 0, CD_SECTOR);
			}
			to[0] = to[1] = to[2] = 0;
			to[3] = k->counter & 31;
			k->wanted &= (uint16_t) ~(1u << buffer);
			k->counter = (k->counter + 1) & 31;
			k->status |= ASK_SECTOR;
		} else {
			k->status |= ASK_SECTOR | ASK_OVERFLOW;
		}
	}
	k->at++;
}

void akikoDisc(struct Ami* a) {
	struct AmiAkiko* const k = &a->m.akiko;
	quiet(a);
	k->state = CD_STOPPED;
	k->what = CD_DATA;
	k->at = 0;
	a->discSector = NO_SECTOR;
	// The lid: no disc at once, and the new one once it's closed
	if (k->present) {
		k->present = 0;
		answer(a, (uint8_t[]) { 0x0A, 0 }, 2);
	}
	k->lidAt = a->disc ? a->m.chips.clock + lidClocks(a) : 0;
	ciasRun(a);
}

static uint64_t sooner(uint64_t x, uint64_t y) { return y < x ? y : x; }

uint64_t akikoNext(const struct Ami* a) {
	const struct AmiAkiko* const k = &a->m.akiko;
	uint64_t next = UINT64_MAX;
	if (a->model != AMI_CD32) {
		return next;
	}
	next = k->sent != k->sendTo ? sooner(next, k->sendAt) : next;
	next = k->answerIn != k->answerOut ? sooner(next, k->answerAt) : next;
	next = k->state == CD_RUNNING ? sooner(next, k->sectorAt) : next;
	return k->lidAt ? sooner(next, k->lidAt) : next;
}

void akikoRun(struct Ami* a) {
	struct AmiAkiko* const k = &a->m.akiko;
	uint64_t const now = a->m.chips.clock;
	if (akikoNext(a) > now) {
		return;
	}
	uint8_t* const talk = memory(a, k->commands & ~UINT32_C(0x3FF));
	while (k->sent != k->sendTo && k->sendAt <= now) {
		k->sendAt += byteClocks(a);
		uint8_t const v = talk[0x200 + k->sent++];
		if (k->sent == k->sendTo) {
			k->status |= ASK_SENT;
		}
		k->command[k->commandSize++] = v;
		if (k->commandSize > commandLength(k->command[0])) {
			uint8_t sum = 0;
			for (unsigned i = 0; i < k->commandSize; i++) {
				sum = (uint8_t) (sum + k->command[i]);
			}
			k->commandSize = 0;
			if (sum == 0xFF) {
				obey(a);
			}
		}
	}
	while (k->answerIn != k->answerOut && k->answerAt <= now) {
		k->answerAt += byteClocks(a);
		talk[k->answered++] = k->answers[k->answerOut++];
		if (k->answered == k->answerTo) {
			k->status |= ASK_ANSWER;
		}
	}
	while (k->state == CD_RUNNING && k->sectorAt <= now) {
		uint32_t const rate = k->twice ? 150 : 75, all = colorHz(a) + k->sectorRest;
		k->sectorAt += all / rate;
		k->sectorRest = all % rate;
		sector(a);
	}
	if (k->lidAt && k->lidAt <= now) {
		k->lidAt = 0;
		if (a->disc && !k->present) {
			k->present = 1;
			answer(a, (uint8_t[]) { 0x0A, 1 }, 2);
		}
	}
}

// --- The CD's sound: bit 0 of CIA A's port lets it through

static int32_t volume(const struct Ami* a) { return a->model == AMI_CDTV ? cdtvVolume(a) : ciaPortA(&a->m.cia[0]) & 1 ? 256 : 0; }

void akikoSound(struct Ami* a, int32_t* sample) {
	struct AmiAkiko* const k = &a->m.akiko;
	if (!k->playing || !a->disc) {
		return;
	}
	if (a->discSector != k->heard) {
		uint8_t raw[CD_SECTOR];
		if (!a->disc->read(a->disc->with, k->heard, raw, NULL)) {
			memset(raw, 0, sizeof(raw));
		}
		int const track = tocFindTrackByLba(&a->disc->toc, (uint32_t) k->heard);
		bool const data = track > 0 && a->disc->toc.tracks[track].control & SUBQ_CTRLF_DATA;
		// (The last sample before it too, to go on from)
		if (a->discSector != k->heard - 1) {
			uint8_t before[CD_SECTOR];
			bool const good = a->disc->read(a->disc->with, k->heard - 1, before, NULL) && !data;
			for (int i = 0; i < 2; i++) {
				a->discSound[588][i] = good ? (int16_t) (before[587 * 4 + i * 2] | before[587 * 4 + i * 2 + 1] << 8) : 0;
			}
		}
		memcpy(a->discSound[0], a->discSound[588], sizeof(a->discSound[0]));
		for (int i = 0; i < 588 * 2; i++) {
			a->discSound[1 + i / 2][i & 1] = data ? 0 : (int16_t) (raw[i * 2] | raw[i * 2 + 1] << 8);
		}
		a->discSector = k->heard;
	}
	int32_t const at = k->phase / AMI_SOUND_HZ < 587 ? k->phase / AMI_SOUND_HZ : 587, part = k->phase % AMI_SOUND_HZ;
	k->phase += 44100;
	int32_t const loud = volume(a);
	if (loud) {
		for (int i = 0; i < 2; i++) {
			int32_t const x = a->discSound[at][i], y = a->discSound[at + 1][i];
			// (How loud it is beside Paula isn't measured)
			sample[i] += (x + (int32_t) ((int64_t) (y - x) * part / AMI_SOUND_HZ)) * 3 / 4 * loud / 256;
		}
	}
}

// --- The saved memory, an EEPROM of four blocks of 256 bytes on an I2C bus

enum { ROM_IDLE, ROM_DEVICE, ROM_PLACE, ROM_WRITE, ROM_READ };

static void romByte(struct AmiAkiko* k) {
	uint8_t const v = k->romShift;
	k->romLow = 1;
	switch (k->romState) {
	case ROM_DEVICE:
		if ((v & 0xF0) != 0xA0) {
			k->romState = ROM_IDLE;
			k->romLow = 0;
			break;
		}
		k->romAt = (uint16_t) ((v & 6) << 7 | (k->romAt & 0xFF));
		k->romRead = v & 1;
		k->romState = ROM_PLACE;
		break;
	case ROM_PLACE:
		k->romAt = (uint16_t) ((k->romAt & 0x300) | v);
		k->romState = ROM_WRITE;
		break;
	case ROM_WRITE:   // (within a page of 16)
		k->nvram[k->romAt] = v;
		k->romAt = (uint16_t) ((k->romAt & 0x3F0) | ((k->romAt + 1) & 15));
		break;
	}
}

static void romLines(struct AmiAkiko* k, uint8_t scl, uint8_t sda) {
	uint8_t const wasScl = k->scl, wasSda = k->sda;
	k->scl = scl, k->sda = sda;
	if (wasScl && scl) {
		if (sda != wasSda) {
			k->romState = sda ? ROM_IDLE : ROM_DEVICE;
			k->romBits = k->romLow = 0;
		}
		return;
	}
	if (k->romState == ROM_IDLE || wasScl == scl) {
		return;
	}
	if (scl) {
		if (k->romBits < 8) {
			k->romShift = (uint8_t) (k->romShift << 1 | (k->romState == ROM_READ ? 0 : sda));
		} else if (k->romState == ROM_READ && sda) {
			k->romState = ROM_IDLE;   // (it's told that's all)
			k->romLow = 0;
		}
		k->romBits++;
		return;
	}
	if (k->romBits == 9) {
		k->romBits = 0;
		k->romLow = 0;
		if (k->romState == ROM_PLACE && k->romRead) {
			k->romState = ROM_READ;
		} else if (k->romState == ROM_READ) {
			k->romAt = (k->romAt + 1) & (AKIKO_NVRAM - 1);
		}
	}
	if (k->romState == ROM_READ) {
		k->romLow = k->romBits < 8 && !(k->nvram[k->romAt] >> (7 - k->romBits) & 1);
	} else if (k->romBits == 8) {
		romByte(k);
	}
}

// --- Its registers, 32 bits each

static uint32_t planar(struct AmiAkiko* k) {
	// Eight longwords of a byte a dot, the first dot's first, come back as a longword for each plane
	uint32_t v = 0;
	unsigned const plane = k->planarOut;
	for (unsigned i = 0; i < 32; i++) {
		v = v << 1 | (k->chunky[i >> 2] >> (24 - 8 * (i & 3) + plane) & 1);
	}
	k->planarOut = (plane + 1) & 7;
	k->chunkyIn = 0;
	return v;
}

uint32_t akikoRead(struct Ami* a, uint32_t reg) {
	struct AmiAkiko* const k = &a->m.akiko;
	ciasRun(a);
	switch (reg & 0x3C) {
	case 0x00: return 0x0000CAFE;
	case 0x04: return k->status;
	case 0x08: return k->enable;
	case 0x10: return k->data;
	case 0x14: return k->commands;
	case 0x18: return (uint32_t) k->subcode << 24 | (uint32_t) k->sent << 16 | (uint32_t) k->answered << 8;
	case 0x1C: return (uint32_t) k->sendTo << 16 | k->answerTo;
	case 0x20: return (uint32_t) k->wanted << 16;
	case 0x24: return k->control;
	case 0x30: return (uint32_t) k->scl << 31 | (uint32_t) (k->sda && !k->romLow) << 30 | (uint32_t) k->sclOut << 15 | (uint32_t) k->sdaOut << 14;
	case 0x38: return planar(k);
	}
	return 0;
}

static void put(uint32_t* to, uint32_t data, uint32_t mask) { *to = (*to & ~mask) | (data & mask); }

void akikoWrite(struct Ami* a, uint32_t reg, uint32_t data, uint32_t mask) {
	struct AmiAkiko* const k = &a->m.akiko;
	ciasRun(a);
	switch (reg & 0x3C) {
	case 0x08: put(&k->enable, data, mask); break;
	case 0x10: put(&k->data, data, mask); break;
	case 0x14:
		// (Its positions go back to the start, by what a driver does: cd.device, and one of a game's own that takes over
		// from it, put $1D at 0, then write this, and only then read where the positions are to go on from there. If
		// they weren't 0, bytes from before would go to the drive meanwhile)
		put(&k->commands, data, mask);
		k->sent = k->sendTo = k->answered = 0;
		break;
	case 0x18:
		if (mask >> 24) {
			k->status &= ~ASK_SUBCODE;
		}
		break;
	case 0x1C:
		if (mask & 0xFF0000) {
			if (k->sent == k->sendTo) {
				k->sendAt = a->m.chips.clock + byteClocks(a);
			}
			k->sendTo = (uint8_t) (data >> 16);
			k->status &= ~(uint32_t) ASK_SENT;
		}
		if (mask & 0xFF) {
			// (cd.device looks for itself whether the answer was already past this)
			k->answerTo = (uint8_t) data;
			k->status &= ~(uint32_t) ASK_ANSWER;
		}
		break;
	case 0x20:
		// Frees buffers: the others stay as they are. Any write lets the interrupt go
		k->wanted |= (uint16_t) ((data & mask) >> 16);
		k->status &= ~(uint32_t) (ASK_SECTOR | ASK_OVERFLOW);
		break;
	case 0x24: {
		uint32_t const was = k->control;
		put(&k->control, data, mask);
		if (k->control & ~was & CONTROL_DATA) {
			k->counter = 0;
		}
		break;
	}
	case 0x30: {
		uint32_t lines = (uint32_t) k->scl << 31 | (uint32_t) k->sda << 30 | (uint32_t) k->sclOut << 15 | (uint32_t) k->sdaOut << 14;
		put(&lines, data, mask);
		k->sclOut = lines >> 15 & 1, k->sdaOut = lines >> 14 & 1;
		romLines(k, !k->sclOut || lines >> 31, !k->sdaOut || (lines >> 30 & 1));
		break;
	}
	case 0x38:
		// (Its words come one after the other from a processor with 16 bits)
		put(&k->chunky[k->chunkyIn], data, mask);
		if (mask & 0xFF) {
			k->chunkyIn = (k->chunkyIn + 1) & 7;
			k->planarOut = 0;
		}
		break;
	}
	ciasRun(a);
}

// --- Power

void akikoPower(struct Ami* a) {
	memset(a->m.akiko.nvram, 0xFF, AKIKO_NVRAM);
	akikoReset(a);
}

void akikoReset(struct Ami* a) {
	struct AmiAkiko* const k = &a->m.akiko;
	memset(k, 0, offsetof(struct AmiAkiko, nvram));
	k->scl = k->sda = 1;
	k->subcode = 0x80;
	a->discSector = NO_SECTOR;
}

void akikoLoaded(struct Ami* a) {
	struct AmiAkiko* const k = &a->m.akiko;
	uint64_t const now = a->m.chips.clock, most = (uint64_t) colorHz(a) * 4;
	uint64_t* const times[] = { &k->sendAt, &k->answerAt, &k->sectorAt, &k->lidAt };
	for (unsigned i = 0; i < 4; i++) {
		*times[i] = *times[i] && (*times[i] > now + most || *times[i] + most < now) ? now : *times[i];
	}
	k->sectorRest %= 150;
	k->state = k->state > CD_RUNNING || !a->disc ? CD_STOPPED : k->state;
	k->what = k->what > CD_CONTENTS ? CD_DATA : k->what;
	k->twice &= 1, k->scl &= 1, k->sda &= 1, k->sclOut &= 1, k->sdaOut &= 1;
	k->counter &= 31;
	k->chunkyIn &= 7, k->planarOut &= 7;
	k->commandSize &= 15;
	k->commandSize = k->commandSize > commandLength(k->command[0]) ? 0 : k->commandSize;
	k->romState = k->romState > ROM_READ ? ROM_IDLE : k->romState;
	k->romBits = k->romBits > 9 ? 0 : k->romBits;
	k->romAt &= AKIKO_NVRAM - 1;
	k->playing = k->playing && a->disc && k->heard >= -150 && k->heard < leadOut(a);
	k->phase = k->phase < 0 || k->phase > 1000 * AMI_SOUND_HZ ? 0 : k->phase;
	k->at = k->at < -150 - SCAN_STEP || k->at > leadOut(a) + SCAN_STEP ? 0 : k->at;
	k->end = k->end > leadOut(a) ? leadOut(a) : k->end;
	unsigned const entries = a->disc ? (a->disc->toc.last_track - a->disc->toc.first_track + 4u) * 3 : 1;
	k->tocAt %= entries;
	a->discSector = NO_SECTOR;
}
