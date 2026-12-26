/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Agnus, Denise and Paula, a colour clock at a time, from the Amiga Hardware Reference Manual (3rd edition): each
// clock has one slot on the chip bus, which goes to the first of refresh, disk, sound, bitplanes, sprites, the
// copper, the blitter and the 68000 that wants it.
#include "ami.h"

#include <pthread.h>
#include <string.h>

enum { DMA_SOUND = 15, DMA_DISK = 16, DMA_SPRITE = 32, DMA_BLIT = 64, DMA_COPPER = 128, DMA_PLANES = 256, DMA_ALL = 512, DMA_NASTY = 1024 };
enum { INT_TBE = 1, INT_DISK = 2, INT_SOFT = 4, INT_PORTS = 8, INT_COPPER = 16, INT_VBLANK = 32, INT_BLIT = 64, INT_SOUND = 128, INT_RBF = 0x800,
	INT_SYNC = 0x1000, INT_EXTER = 0x2000, INT_MASTER = 0x4000 };
enum { COP_OFF, COP_FIRST, COP_SECOND, COP_IDLE, COP_WAIT, COP_SKIP, COP_LATE, COP_HELD, COP_JUMP1, COP_JUMP2 };
enum { SKIP_ASKED = 2 };
enum { NO_DRIVE = 4, SPIN_UP = 1700000 };   // (the motor's half a second)
enum { LINE_AHEAD = 2 };   // how much sooner than c->h's the DMA's next line starts
enum { INT_DELAY = 5 };   // the colour clocks from a slot that asks for an interrupt to the 68000 seeing it
enum { FIRST_CLOCK = 0x35, WRAP_CLOCK = 14, COUNT_CLOCK = 2 };   // the picture's first colour clock, and where a line's last ones end,
                                                                     // and the one Denise's own counter starts again in

static bool dma(const struct AmiChips* c, unsigned which) { return (c->dmacon & (DMA_ALL | which)) == (DMA_ALL | which); }

static bool ecs(const struct Ami* a) { return amiModels[a->model].chipSet >= AMI_ECS; }
static bool aga(const struct Ami* a) { return amiModels[a->model].chipSet == AMI_AGA; }
// Whether a field has 60 Hz's lines: as the machine was sold, or as the ECS's BEAMCON0 has it
bool chipsSixty(const struct Ami* a) { return ecs(a) ? !(a->m.chips.beamcon & 0x20) : a->ntsc; }

static uint32_t chipMask(const struct Ami* a) { return amiModels[a->model].chipSize - 2; }
static uint16_t fetch(struct Ami* a, uint32_t at) {
	const uint8_t* const p = a->chip + (at & chipMask(a));
	a->m.busDma = 1;
	return a->m.bus = (uint16_t) (p[0] << 8 | p[1]);
}
static void store(struct Ami* a, uint32_t at, uint16_t data) {
	uint8_t* const p = a->chip + (at & chipMask(a));
	a->m.busDma = 1;
	a->m.bus = data;
	p[0] = (uint8_t) (data >> 8);
	p[1] = (uint8_t) data;
}

// --- Interrupts

void irqArrives(struct Ami* a) {
	a->m.irq = a->m.irqLevel[0];
	a->m.irqWaiting--;
	for (int i = 0; i < a->m.irqWaiting; i++) {
		a->m.irqLevel[i] = a->m.irqLevel[i + 1];
		a->m.irqAt[i] = a->m.irqAt[i + 1];
	}
	a->m.irqLevel[a->m.irqWaiting] = 0;
	a->m.irqAt[a->m.irqWaiting] = 0;
}

static void levels(struct Ami* a, uint64_t slot) {
	struct AmiChips* const c = &a->m.chips;
	uint16_t const cias = (uint16_t) ((a->m.cia[0].irq || ideAsks(a) || akikoAsks(a) || cdtvAsks(a) ? INT_PORTS : 0) | (a->m.cia[1].irq ? INT_EXTER : 0));
	c->intreq |= cias;
	uint16_t const on = c->intena & INT_MASTER ? c->intreq & c->intena & 0x3FFF : 0;
	uint8_t const level = on & INT_EXTER ? 6 : on & (INT_RBF | INT_SYNC) ? 5 : on & 15 * INT_SOUND ? 4 : on & (INT_COPPER | INT_VBLANK | INT_BLIT) ? 3 :
		on & INT_PORTS ? 2 : on ? 1 : 0;
	uint8_t const last = a->m.irqWaiting ? a->m.irqLevel[a->m.irqWaiting - 1] : a->m.irq;
	if (level != last) {
		if (a->m.irqWaiting == AMI_IRQ_MOST) {
			irqArrives(a);
		}
		a->m.irqLevel[a->m.irqWaiting] = level;
		a->m.irqAt[a->m.irqWaiting++] = slot + INT_DELAY;
	}
}

static void raise(struct Ami* a, uint16_t which) {
	a->m.chips.intreq |= which;
	levels(a, a->m.chips.clock);
}

// --- The CIAs: E is a tenth of the 68000's clock, five colour clocks

static void ciasNext(struct Ami* a) {
	struct AmiChips* const c = &a->m.chips;
	uint32_t const x = ciaNext(&a->m.cia[0]), y = ciaNext(&a->m.cia[1]);
	c->ciaCheck = (c->ciaAt + (x < y ? x : y)) * 5;
	c->ciaCheck = c->keyboard.next < c->ciaCheck ? c->keyboard.next : c->ciaCheck;
	uint64_t const disc = a->model == AMI_CDTV ? cdtvNext(a) : akikoNext(a);
	c->ciaCheck = disc < c->ciaCheck ? disc : c->ciaCheck;
}

void ciasRun(struct Ami* a) {
	struct AmiChips* const c = &a->m.chips;
	uint64_t const now = c->clock / 5;
	if (now > c->ciaAt) {
		uint32_t const n = (uint32_t) (now - c->ciaAt);
		ciaRun(&a->m.cia[0], n);
		ciaRun(&a->m.cia[1], n);
		c->ciaAt = now;
	}
	keyboardRun(a);
	akikoRun(a);
	cdtvRun(a);
	ciasNext(a);
	levels(a, a->m.chips.clock);
}

// --- The disk drives

static uint32_t colorHz(const struct Ami* a) { return a->ntsc ? 3579545 : 3546895; }
static void disksTurn(struct Ami* a, uint64_t until);

static uint8_t driveLines(const struct Ami* a) {
	const struct AmiChips* const c = &a->m.chips;
	uint8_t const port = ciaPortB(&a->m.cia[1]);
	uint8_t lines = 0x3C;
	for (int i = 0; i < a->drives; i++) {
		const struct AmiDrive* const d = &c->drive[i];
		if (port >> (3 + i) & 1) {
			continue;
		}
		// (With its motor off, one outside the machine says what it is there: 32 bits, all set for this kind)
		lines &= (d->motor ? d->speed >= SPIN_UP && a->disks[i] : i > 0) ? (uint8_t) ~0x20 : 0xFF;
		lines &= d->cylinder ? 0xFF : (uint8_t) ~0x10;
		// (No disk is write-protected: what's written is kept apart from the image)
		lines &= d->changed || !a->disks[i] ? (uint8_t) ~0x04 : 0xFF;
	}
	return lines;
}

// What has gone to the head so far is put on the track it's over
static void writeOut(struct Ami* a) {
	struct AmiChips* const c = &a->m.chips;
	if (c->writeCount && c->selected < NO_DRIVE) {
		uint64_t const clocks = (uint64_t) c->writeCount * 16 * c->writeCell;
		arqDiskWrite(a->disks[c->selected], c->headCylinder, c->headSide, c->writeAt, a->m.written, c->writeCount * 16u,
			(uint32_t) (clocks * 1000000000 / (colorHz(a))));
	}
	c->writeCount = 0;
}

// With no disk turning, Paula still takes a bit from the silence every two microseconds
enum { EMPTY_CELL = 2000 };

static bool readsNothing(const struct AmiChips* c) {
	return c->selected == NO_DRIVE && c->diskOn && !c->diskWaiting && !(c->diskLength & 0x4000);
}

// Which track is under the head now
static void diskSeek(struct Ami* a, bool anew) {
	struct AmiChips* const c = &a->m.chips;
	disksTurn(a, c->clock);
	c->turnCheck = c->clock;
	uint8_t const port = ciaPortB(&a->m.cia[1]), side = !(port & 4);
	uint8_t const was = c->selected;
	uint8_t now = NO_DRIVE;
	for (int i = a->drives - 1; i >= 0; i--) {
		if (!(port >> (3 + i) & 1) && c->drive[i].motor && a->disks[i]) {
			now = (uint8_t) i;
		}
	}
	uint8_t const cylinder = now < NO_DRIVE ? c->drive[now].cylinder : 0;
	bool const moved = was != now || c->headCylinder != cylinder || c->headSide != side;
	if (moved && c->writeCount) {
		writeOut(a);
		c->writeAt = c->turn;
	}
	c->selected = now;
	if (now == NO_DRIVE && was < NO_DRIVE) {
		c->diskEnds = c->turn + EMPTY_CELL;
	}
	if (now < NO_DRIVE && (anew || moved)) {
		c->headCylinder = cylinder;
		c->headSide = side;
		const struct ArqDiskTrack* const t = arqDiskTrack(a->disks[c->selected], cylinder, side);
		uint32_t const random = c->diskAt.random | 1;
		arqDiskSeek(t, &c->diskAt, c->turn);
		c->diskAt.random = random;
		// (The one that's passing has been read)
		arqDiskNext(t, &c->diskAt, &c->diskEnds);
	}
}

static void drivePort(struct Ami* a, uint8_t was, uint8_t now) {
	struct AmiChips* const c = &a->m.chips;
	for (int i = 0; i < a->drives; i++) {
		struct AmiDrive* const d = &c->drive[i];
		uint8_t const bit = (uint8_t) (8 << i);
		if (was & bit && !(now & bit)) {
			// The drive takes the motor's line as it's selected. When one write changes both, the old level is still there
			// (one game's protection sets the line high with it and needs the motor on), and so may the new one be
			bool const motor = !(was & now & 0x80);
			d->speed = motor && d->motor ? d->speed : 0;
			d->motor = motor;
		}
		if (!(now & bit) && !(was & 1) && now & 1) {
			if (now & 2) {
				d->cylinder -= d->cylinder != 0;
			} else {
				d->cylinder += d->cylinder < 83;
			}
			d->changed = !a->disks[i];
		}
	}
	diskSeek(a, false);
}

void chipsDiskLeaves(struct Ami* a, int drive) {
	if (a->m.chips.selected == drive) {
		disksTurn(a, a->m.chips.clock);
		a->m.chips.turnCheck = a->m.chips.clock;
		writeOut(a);
		a->m.chips.selected = NO_DRIVE;
	}
}

void chipsDiskChanged(struct Ami* a, int drive) {
	a->m.chips.drive[drive].changed = 1;
	diskSeek(a, true);
}

// A cell has gone past the head
static void diskCell(struct Ami* a, unsigned bit) {
	struct AmiChips* const c = &a->m.chips;
	c->diskShift = (uint16_t) (c->diskShift << 1 | bit);
	c->diskBits++;
	if (c->diskShift == c->diskSync) {
		raise(a, INT_SYNC);
		if (c->adkcon & 0x400) {
			// The next word starts here. When it comes in the middle of one, as after a track's gap, that one is never stored
			c->diskBits = c->diskBits == 16 ? 16 : 0;
			if (c->diskWaiting) {
				c->diskBits = 0;
				c->diskWaiting = 0;
				return;
			}
		}
	}
	if (!(c->diskBits & 7)) {
		c->diskByte = (uint16_t) (0x8000 | (c->diskShift & 0xFF));
	}
	if (c->diskBits >= 16) {
		c->diskBits = 0;
		if (c->diskOn && !c->diskWaiting && !(c->diskLength & 0x4000)) {
			c->diskCount -= c->diskCount > 3;
			c->diskWords[c->diskCount++] = c->diskShift;
		}
	}
}

// Paula sends the head a word after another, a bit in two microseconds or four, until there are no more
static void diskWrite(struct Ami* a) {
	struct AmiChips* const c = &a->m.chips;
	if (c->writeLeft && --c->writeLeft) {
		return;
	}
	if (c->writeCount == AMI_WRITTEN_MOST || !c->diskCount) {
		writeOut(a);
	}
	if (c->diskCount) {
		if (!c->writeCount) {
			c->writeAt = c->turn;
			c->writeCell = c->adkcon & 0x100 ? 7 : 14;
		}
		a->m.written[c->writeCount * 2] = (uint8_t) (c->diskWords[0] >> 8);
		a->m.written[c->writeCount * 2 + 1] = (uint8_t) c->diskWords[0];
		c->writeCount++;
		c->writeLeft = (uint16_t) (16 * c->writeCell);
		memmove(c->diskWords, c->diskWords + 1, 3 * sizeof(*c->diskWords));
		c->diskCount--;
	} else if (!c->diskOn) {
		c->writing = 0;
		diskSeek(a, true);
	}
}

// The colour clocks that can go by before the disk's next cell, or the next turn, may need a look
static uint32_t turnQuiet(const struct Ami* a) {
	const struct AmiChips* const c = &a->m.chips;
	bool const cells = c->selected < NO_DRIVE || readsNothing(c);
	uint32_t const next = cells && c->diskEnds < ARQ_DISK_TURN ? c->diskEnds : ARQ_DISK_TURN;
	return c->writing || next <= c->turn ? 0 : (next - c->turn - 1) / (1000000000 / colorHz(a) + 1);
}

static void turnClock(struct Ami* a) {
	struct AmiChips* const c = &a->m.chips;
	if (c->writing) {
		diskWrite(a);
	} else if (c->selected < NO_DRIVE) {
		const struct ArqDiskTrack* t = NULL;
		while (c->diskEnds <= c->turn && c->diskEnds < ARQ_DISK_TURN) {
			t = t ? t : arqDiskTrack(a->disks[c->selected], c->headCylinder, c->headSide);
			unsigned const bit = arqDiskNext(t, &c->diskAt, &c->diskEnds);
			diskCell(a, bit);
		}
	} else {
		while (readsNothing(c) && c->diskEnds <= c->turn && c->diskEnds < ARQ_DISK_TURN) {
			c->diskEnds += EMPTY_CELL;
			diskCell(a, 0);
		}
	}
	if (c->turn >= ARQ_DISK_TURN) {
		c->turn -= ARQ_DISK_TURN;
		if (c->selected < NO_DRIVE) {
			c->diskEnds = 0;   // the last cell's end is the first one's start
			ciasRun(a);
			ciaFlag(&a->m.cia[1]);
			levels(a, a->m.chips.clock);
		} else {
			c->diskEnds = EMPTY_CELL;
		}
	}
}

// The disks turn up to a colour clock. It's put off like the picture: until turnCheck, or something looks
static void disksTurn(struct Ami* a, uint64_t until) {
	struct AmiChips* const c = &a->m.chips;
	uint32_t const hz = colorHz(a), whole = 1000000000 / hz, rest = 1000000000 % hz;
	while (c->turnAt < until) {
		uint32_t const quiet = turnQuiet(a);
		uint64_t const left = until - c->turnAt;
		uint32_t const n = !quiet ? 1 : quiet < left ? quiet : (uint32_t) left;
		uint64_t const parts = c->turnRest + (uint64_t) rest * n;
		c->turn += whole * n + (uint32_t) (parts / hz);
		c->turnRest = (uint32_t) (parts % hz);
		c->turnAt += n;
		if (!quiet) {
			turnClock(a);
		}
	}
	c->turnCheck = c->turnAt + turnQuiet(a);
}

// The disk's slot: a word to memory, or from it
static bool diskSlot(struct Ami* a) {
	struct AmiChips* const c = &a->m.chips;
	bool const writes = c->diskLength & 0x4000;
	if (!c->diskOn || !dma(c, DMA_DISK) || (writes ? c->diskCount > 2 : !c->diskCount)) {
		return false;
	}
	if (!writes) {
		store(a, c->diskPointer, c->diskWords[0]);
		memmove(c->diskWords, c->diskWords + 1, 3 * sizeof(*c->diskWords));
		c->diskCount--;
	} else {
		c->diskWords[c->diskCount++] = fetch(a, c->diskPointer);
	}
	c->diskPointer += 2;
	c->diskLength--;
	if (!(c->diskLength & 0x3FFF)) {
		// (The last words written are still on their way to the head)
		c->diskOn = 0;
		c->diskCount = writes ? c->diskCount : 0;
		raise(a, INT_DISK);
	}
	return true;
}

static void diskLength(struct Ami* a, uint16_t data) {
	struct AmiChips* const c = &a->m.chips;
	disksTurn(a, c->clock);
	c->turnCheck = c->clock;
	// It starts on the second write with the top bit set
	if (data & 0x8000 && c->diskLength & 0x8000 && !(data & 0x3FFF)) {
		// (No words at all are done at once, which a protection looks for)
		c->diskOn = 0;
		raise(a, INT_DISK);
	} else if (data & 0x8000 && c->diskLength & 0x8000) {
		if (c->writing) {
			writeOut(a);
			c->writing = 0;
			diskSeek(a, true);
		}
		c->diskOn = 1;
		c->diskCount = 0;
		c->writing = data >> 14 & 1;
		c->writeLeft = 0;
		c->diskWaiting = c->adkcon & 0x400 && !(data & 0x4000);
		if (c->selected == NO_DRIVE) {
			// (The silence before it isn't followed, but it has pushed out what was read last)
			c->diskEnds = c->turn + EMPTY_CELL;
			c->diskShift = 0;
		}
	} else if (!(data & 0x8000)) {
		c->diskOn = 0;
	}
	c->diskLength = data;
	c->turnCheck = c->clock;
}

// --- Sound: the manual's state machine (figure 5-8), a channel's state being whether it's silent, waiting for its
// first words by DMA, or playing the high or the low byte of one

enum { SOUND_OFF, SOUND_FIRST, SOUND_SECOND, SOUND_HIGH, SOUND_LOW };

static uint32_t soundPeriod(const struct AmiSound* s) { return s->period ? s->period : 65536; }

static void soundPlay(struct Ami* a, int n) {
	struct AmiChips* const c = &a->m.chips;
	struct AmiSound* const s = &c->sound[n];
	s->playing = s->data;
	s->wait = soundPeriod(s);
	s->state = SOUND_HIGH;
	bool const volume = c->adkcon >> n & 1, period = c->adkcon >> (4 + n) & 1;
	if (volume || period) {
		// Its words set the next channel's volume or period, by turns when both
		s->out = 0;
		if (n < 3) {
			if (volume && !(period && s->second)) {
				c->sound[n + 1].volume = s->playing & 0x40 ? 64 : s->playing & 0x3F;
			} else {
				c->sound[n + 1].period = s->playing;
			}
		}
		s->second = volume && period && !s->second;
		return;
	}
	s->out = (int8_t) (s->playing >> 8);
}

static void soundData(struct Ami* a, int n, uint16_t data) {
	struct AmiChips* const c = &a->m.chips;
	struct AmiSound* const s = &c->sound[n];
	bool const on = dma(c, 1u << n);
	s->data = data;
	if (!on) {
		if (s->state == SOUND_OFF && !(c->intreq >> 7 >> n & 1)) {
			raise(a, (uint16_t) (INT_SOUND << n));
			soundPlay(a, n);
		}
		return;
	}
	bool const first = s->state == SOUND_FIRST;
	if (first || s->state == SOUND_SECOND || s->state >= SOUND_HIGH) {
		if (s->left == 1) {
			s->left = s->length;
			s->pointer = s->start;
			s->ended = !first;
		} else {
			s->left--;
		}
	}
	if (first) {
		raise(a, (uint16_t) (INT_SOUND << n));
		s->state = SOUND_SECOND;
		s->request = 1;
	} else if (s->state == SOUND_SECOND) {
		soundPlay(a, n);
		s->request = 1;
	}
}

static void soundTick(struct Ami* a, int n) {
	struct AmiChips* const c = &a->m.chips;
	struct AmiSound* const s = &c->sound[n];
	bool const on = dma(c, 1u << n);
	if (s->state < SOUND_HIGH) {
		if (on && s->state == SOUND_OFF) {
			s->left = s->length;
			s->pointer = s->start;
			s->state = SOUND_FIRST;
			s->request = 1;
		} else if (!on && s->state) {
			s->state = SOUND_OFF;   // (the word it asked for still comes, and is played)
		}
		return;
	}
	if (s->wait > 1) {
		s->wait--;
		return;
	}
	if (s->state == SOUND_HIGH) {
		s->wait = soundPeriod(s);
		s->state = SOUND_LOW;
		s->out = c->adkcon >> n & 0x11 ? 0 : (int8_t) s->playing;
	} else if (on || !(c->intreq >> 7 >> n & 1)) {
		soundPlay(a, n);
		if (!on || s->ended) {
			raise(a, (uint16_t) (INT_SOUND << n));
			s->ended = 0;
		}
		s->request = on;
	} else {
		s->state = SOUND_OFF;
		s->out = 0;
	}
}

// A channel that plays its word over and over until DMA brings the next, both of its bytes the same: as after a sample's
// end, with a period far shorter than a line. Nothing's heard of its going round
static bool soundRound(const struct AmiChips* c, int n) {
	const struct AmiSound* const s = &c->sound[n];
	return s->state >= SOUND_HIGH && s->request && !s->ended && s->playing == s->data && (s->data >> 8) == (s->data & 0xFF) &&
		s->out == (int8_t) s->data && !(c->adkcon >> n & 0x11) && dma(c, 1u << n);
}

static void soundSkip(struct AmiSound* s, uint32_t n) {
	uint32_t const wait = s->wait ? s->wait : 1, period = soundPeriod(s);
	if (n < wait) {
		s->wait = wait - n;
		return;
	}
	n -= wait;
	s->wait = period - n % period;
	s->state = n / period & 1 ? s->state : SOUND_HIGH + SOUND_LOW - s->state;
}

// The colour clocks in which the channels, and the serial port, do nothing but count
static uint32_t soundQuiet(const struct AmiChips* c) {
	uint32_t quiet = c->serialLeft ? c->serialLeft - 1u : UINT32_MAX;
	quiet = c->serialWait || c->serialTold ? 0 : quiet;
	for (int n = 0; n < 4; n++) {
		const struct AmiSound* const s = &c->sound[n];
		if (s->state >= SOUND_HIGH && s->wait < 200 && soundRound(c, n)) {
			continue;
		}
		if (s->state >= SOUND_HIGH) {
			quiet = s->wait <= 1 ? 0 : s->wait - 1 < quiet ? s->wait - 1 : quiet;
		} else if (dma(c, 1u << n) ? s->state == SOUND_OFF : s->state) {
			quiet = 0;
		}
	}
	return quiet;
}

// The sound up to a colour clock. It's put off too: until soundCheck, or something it depends on is about to change
static void soundRun(struct Ami* a, uint64_t until) {
	struct AmiChips* const c = &a->m.chips;
	uint32_t const hz = colorHz(a);
	while (c->soundAt < until) {
		uint32_t const quiet = soundQuiet(c);
		uint64_t const left = until - c->soundAt;
		uint32_t n = !quiet ? 1 : quiet < left ? quiet : (uint32_t) left;
		c->soundAt += n;
		for (int i = 0; i < 4; i++) {
			if (!quiet) {
				soundTick(a, i);
			} else if (c->sound[i].state >= SOUND_HIGH) {
				soundSkip(&c->sound[i], n);
			}
		}
		// The serial port sends to nobody: a word goes from its buffer to the shift register once that's empty, and
		// from there bit by bit, a start bit first, until no ones are left
		// (vAmigaTS's tsre1 to tsre9 have the clock it goes, and moveRgRg the interrupt, one later)
		if (c->serialTold) {
			c->serialTold = 0;
			raise(a, INT_TBE);
		}
		c->serialWait = 0;
		if (c->serialLeft) {
			c->serialLeft -= n;
		}
		if (c->serialFull && !c->serialLeft) {
			unsigned bits = 1;
			for (unsigned v = c->serdat; v; v >>= 1) {
				bits++;
			}
			c->serialLeft = bits * ((c->serper & 0x7FFFu) + 1);
			c->serialFull = 0;
			c->serialTold = 1;
		}
		int32_t level[4];
		for (int i = 0; i < 4; i++) {
			level[i] = c->sound[i].out * c->sound[i].volume;
		}
		while (n) {
			uint32_t const sample = (hz - c->samplePhase + AMI_SOUND_HZ - 1) / AMI_SOUND_HZ, some = n < sample ? n : sample;
			c->heard[0] += (level[0] + level[3]) * (int32_t) some;
			c->heard[1] += (level[1] + level[2]) * (int32_t) some;
			c->heardClocks += (int32_t) some;
			c->samplePhase += AMI_SOUND_HZ * some;
			n -= some;
			if (c->samplePhase >= hz) {
				c->samplePhase -= hz;
				if (a->soundFrames < AMI_SOUND_MOST) {
					int32_t out[2] = { c->heard[0] * 3 / 2 / c->heardClocks, c->heard[1] * 3 / 2 / c->heardClocks };
					if (a->m.akiko.playing) {
						akikoSound(a, out);
						out[0] = out[0] < -32768 ? -32768 : out[0] > 32767 ? 32767 : out[0];
						out[1] = out[1] < -32768 ? -32768 : out[1] > 32767 ? 32767 : out[1];
					}
					a->samples[2 * a->soundFrames] = (int16_t) out[0];
					a->samples[2 * a->soundFrames + 1] = (int16_t) out[1];
					a->soundFrames++;
				}
				c->heard[0] = c->heard[1] = c->heardClocks = 0;
			}
		}
	}
	c->soundCheck = c->soundAt + soundQuiet(c);
}

// Before a change to what the sound depends on, which it looks at in the next clock
static void soundChange(struct Ami* a) {
	soundRun(a, a->m.chips.clock);
	a->m.chips.soundCheck = a->m.chips.clock;
}

// --- Denise

// Drawing can be done on a second core, from what it's told of every change it goes by, in order. It has the machine's
// drawing state for the length of a frame, in a copy of its own, and nothing else of the machine: what's drawn, and the
// state that's put back at the end, are the same as without it
enum { TELL_DRAW, TELL_LINE, TELL_BEAM, TELL_FIELD, TELL_CON0, TELL_FMODE, TELL_COLOR, TELL_WIDE, TELL_LATE, TELL_PLANES };
enum { TELL_WORDS = 1 << 15, TELL_MOST = 16, TELL_OFTEN = TELL_WORDS / 8, TELL_LINES = 16, TELL_READS = 8 };
static struct {
	bool on;                         // it has the drawing state
	bool started, failed;
	uint8_t reads;                   // how often this frame has had to wait for it
	struct Ami* ami;
	uint32_t put, given, room;       // the machine's: words written, those the other core may have, and where they must end
	pthread_t thread;
	pthread_mutex_t lock;
	pthread_cond_t work, back;
	uint32_t head, tail;             // under the lock, as is quit: words given and done
	bool quit;
	uint64_t words[TELL_WORDS];
	struct Ami copy;                 // (all but its chips, palette and model is never touched)
} behind = { .lock = PTHREAD_MUTEX_INITIALIZER, .work = PTHREAD_COND_INITIALIZER, .back = PTHREAD_COND_INITIALIZER };

static void behindGive(void) {
	pthread_mutex_lock(&behind.lock);
	behind.head = behind.given = behind.put;
	pthread_cond_signal(&behind.work);
	pthread_mutex_unlock(&behind.lock);
}

// Until no more than so many words are left to do
static void behindWait(uint32_t most) {
	behindGive();
	pthread_mutex_lock(&behind.lock);
	while (behind.head - behind.tail > most) {
		pthread_cond_wait(&behind.back, &behind.lock);
	}
	behind.room = behind.tail + TELL_WORDS;
	pthread_mutex_unlock(&behind.lock);
}

// A change that comes once the line's drawn as far as `to`
static void tellAt(uint32_t to, unsigned kind, unsigned which, uint64_t data) {
	// (Before it's written, as some have more words to come)
	if (behind.room - behind.put < TELL_MOST) {
		behindWait(TELL_WORDS / 2);
	} else if (behind.put - behind.given >= TELL_OFTEN) {
		behindGive();
	}
	behind.words[behind.put++ % TELL_WORDS] = kind | to << 8 | (uint64_t) which << 32;
	behind.words[behind.put++ % TELL_WORDS] = data;
}
static void tell(const struct AmiChips* c, unsigned kind, unsigned which, uint64_t data) {
	if (behind.on) {
		tellAt(c->drawTo, kind, which, data);
	}
}

static uint32_t rgb(uint16_t c) {
	return (uint32_t) ((c >> 8 & 15) * 0x11) << 16 | (uint32_t) ((c >> 4 & 15) * 0x11) << 8 | (uint32_t) ((c & 15) * 0x11);
}

static void collide(struct AmiChips* c, unsigned planes, unsigned sprites) {
	uint16_t const con = c->clxcon;
	unsigned const wrong = (planes ^ con) & con >> 6 & 0x3F;
	// (With a single playfield, the odd planes don't match where the even ones don't: vAmigaTS's sprcoll8, and
	// sprcoll8d for two)
	bool const even = !(wrong & 0x2A), odd = !(wrong & 0x15) && (even || c->mode & 0x400);
	unsigned pairs = 0;
	for (int i = 0; i < 4; i++) {
		pairs |= (sprites >> (2 * i) & 1 || (sprites >> (2 * i + 1) & 1 && con >> (12 + i) & 1)) ? 1u << i : 0;
	}
	c->clxdat |= (uint16_t) ((odd && even) | (odd ? pairs << 1 : 0) | (even ? pairs << 5 : 0));
	for (int i = 0, bit = 9; i < 4; i++) {
		for (int j = i + 1; j < 4; j++, bit++) {
			c->clxdat |= (uint16_t) ((pairs >> i & pairs >> j & 1) << bit);
		}
	}
}

// The ECS's Denise can have black outside the window and until the line's first bitplane word (vAmigaTS's spredge and
// sprgate), and do without half brightness. (What an older one hasn't got isn't written to it)
static bool borderBlack(const struct AmiChips* c) { return !(c->windowOn && c->planesSeen) && c->mode & 1 && c->con3 & 0x20; }
static bool halfBrite(const struct AmiChips* c) { return !(c->con2 & 0x200); }

// The next dot of every sprite that's being drawn: which of them have a colour there, the colour register of the one in
// front and its place, 8 for none
struct SpriteDot { unsigned those, color, front; };
static struct SpriteDot spriteDot(struct AmiChips* c) {
	unsigned sprites = 0, spriteColor = 0, front = 8;
	for (int n = 7; n >= 0; n--) {
		struct AmiSprite* const s = &c->sprite[n];
		if (!s->left) {
			continue;
		}
		unsigned const bits = (unsigned) (s->shiftA >> 15 | (s->shiftB >> 15) << 1);
		s->shiftA = (uint16_t) (s->shiftA << 1), s->shiftB = (uint16_t) (s->shiftB << 1);
		s->left--;
		if (!bits) {
			continue;
		}
		sprites |= 1u << n;
		if (n & 1 && s->attached) {
			spriteColor = 16 + (bits << 2);   // attached: the even one's two bits go below
			front = (unsigned) n >> 1;
		} else if (!(n & 1) && c->sprite[n + 1].attached) {
			spriteColor = (front == (unsigned) n >> 1 && sprites >> (n + 1) & 1 ? spriteColor : 16) + bits;
			front = (unsigned) n >> 1;
		} else {
			spriteColor = 16 + ((unsigned) n >> 1) * 4 + bits;
			front = (unsigned) n >> 1;
		}
	}
	return (struct SpriteDot) { sprites, spriteColor, front };
}

// How many low-resolution dots a word of a bitplane lasts, less one
static unsigned wordDots(uint16_t mode) { return mode & 0x40 ? 3 : mode & 0x8000 ? 7 : 15; }

// A low-resolution dot in super-high resolution, which has four pixels: two of the picture's, each with the colours of
// two. The first shares a colour register with the third and the second with the fourth, by the bits of both; the
// earlier one has the high two bits of each colour and the later one the low two (vAmigaTS's shspot and shramp, on an
// A500+. Which of them has the high ones is by the manual's table). A sprite's dots are half as wide as in the other
// resolutions, so there are two; those of the last four sprites don't show (spralign and diwclip1, where they are also
// the ones that start in the right half)
static uint32_t superColor(uint32_t one, uint32_t two) { return (one & two) + (((one ^ two) & 0xFEFEFE) >> 1); }
static uint32_t superHalf(uint16_t color, int shift) {
	unsigned const c = color >> shift;
	return (uint32_t) ((c >> 8 & 3) * 0x55) << 16 | (uint32_t) ((c >> 4 & 3) * 0x55) << 8 | (uint32_t) ((c & 3) * 0x55);
}
static unsigned superDot(struct AmiChips* c, const struct SpriteDot* sprite, uint32_t* out) {
	unsigned const count = c->mode >> 12 & 7;
	unsigned pixel[4], seen = 0;
	for (int i = 0; i < 4; i++) {
		pixel[i] = (unsigned) (c->shift[0] >> 15) | (unsigned) (c->shift[1] >> 15) << 1;
		pixel[i] &= c->windowOn ? count > 1 ? 3u : count : 0u;
		seen |= pixel[i];
		for (int p = 0; p < 6; p++) {
			c->shift[p] = (uint16_t) (c->shift[p] << 1);
		}
	}
	uint16_t color[2][2];   // of the first two pixels and the last two
	for (int i = 0; i < 4; i++) {
		const struct SpriteDot* const s = sprite ? &sprite[i >> 1] : NULL;
		bool const over = s && s->front < 2 && c->windowOn && c->planesSeen && (!pixel[i] || s->front < (c->con2 >> 3 & 7u));
		color[i >> 1][i & 1] = c->color[over ? 16 | (sprite[1].color & 3) << 2 | (sprite[0].color & 3) : pixel[i | 2] << 2 | pixel[i & 1]];
	}
	if (out) {
		bool const black = borderBlack(c);
		out[0] = black ? 0 : superColor(superHalf(color[0][0], 2), superHalf(color[0][1], 2));
		out[1] = black ? 0 : superColor(superHalf(color[1][0], 0), superHalf(color[1][1], 0));
	}
	return seen;
}

// One low-resolution dot: two of the picture's
static void dot(struct AmiChips* c, uint32_t x, uint32_t* out) {
	if (x == c->windowOpens) {
		c->windowOn = 1;
	}
	if (x == c->windowCloses) {
		c->windowOn = 0;
	}
	bool const high = c->mode & 0x8000;
	unsigned const late = wordDots(c->mode), at = (x - 1) & late;
	if (c->planesNew & 1 && at == (c->con1 & late)) {
		c->shift[0] = c->planesHeld[0], c->shift[2] = c->planesHeld[2], c->shift[4] = c->planesHeld[4];
		c->planesNew &= 2;
	}
	if (c->planesNew & 2 && at == (c->con1 >> 4 & late)) {
		c->shift[1] = c->planesHeld[1], c->shift[3] = c->planesHeld[3], c->shift[5] = c->planesHeld[5];
		c->planesNew &= 1;
	}
	for (int n = 0; n < 8; n++) {
		struct AmiSprite* const s = &c->sprite[n];
		if (s->armed && x == s->dot) {
			s->shiftA = s->dataA, s->shiftB = s->dataB;
			s->left = 16;
		}
	}
	struct SpriteDot const sprite = spriteDot(c);
	unsigned const spriteColor = sprite.color, front = sprite.front;
	unsigned sprites = sprite.those;
	unsigned const count = c->mode >> 12 & 7;
	unsigned seen = 0;
	if (c->mode & 0x40) {
		struct SpriteDot const both[2] = { sprite, spriteDot(c) };
		sprites |= both[1].those;
		seen = superDot(c, both, out);
	}
	for (int half = 0; half < 2 && !(c->mode & 0x40); half++) {
		unsigned planes = 0;
		if (high || !half) {
			for (unsigned p = 0; p < 6; p++) {
				planes |= (unsigned) (c->shift[p] >> 15) << p;
				c->shift[p] = (uint16_t) (c->shift[p] << 1);
			}
			planes &= c->windowOn ? (1u << (count < 6 ? count : 6)) - 1 : 0;
			seen |= planes;
		} else {
			planes = seen;
		}
		uint16_t color;
		bool shown;   // whether the sprite is in front
		if (c->mode & 0x400) {
			unsigned const one = (planes & 1) | (planes >> 1 & 2) | (planes >> 2 & 4), two = (planes >> 1 & 1) | (planes >> 2 & 2) | (planes >> 3 & 4);
			bool const twoFirst = c->con2 & 0x40;
			color = c->color[two && (twoFirst || !one) ? 8 + two : one];
			shown = !(one && front >= (c->con2 & 7u)) && !(two && front >= (c->con2 >> 3 & 7u));
		} else {
			if (c->mode & 0x800 && count >= 5) {
				unsigned const v = planes & 15;
				if (high || !half) {
					switch (planes >> 4) {
					case 0: c->held = c->color[v]; break;
					case 1: c->held = (uint16_t) ((c->held & 0xFF0) | v); break;
					case 2: c->held = (uint16_t) ((c->held & 0x0FF) | v << 8); break;
					default: c->held = (uint16_t) ((c->held & 0xF0F) | v << 4);
					}
				}
				color = c->held;
			} else {
				color = c->color[planes & 31];
				color = planes & 32 && halfBrite(c) ? color >> 1 & 0x777 : color;
			}
			shown = !planes || front < (c->con2 >> 3 & 7u);
		}
		if (sprites && shown && c->windowOn && c->planesSeen) {
			color = c->color[spriteColor & 31];
		}
		if (out) {
			out[half] = borderBlack(c) ? 0 : rgb(color);
		}
	}
	if (c->windowOn && c->planesSeen) {
		collide(c, seen, sprites);
	}
}

// The line of the picture that the beam draws, NULL when it's out of it
static uint32_t* pictureLine(struct Ami* a, uint32_t line) {
	uint32_t const first = chipsSixty(a) ? 21 : 25;
	uint32_t const y = (line - first) * 2 + (a->m.chips.con0 & 4 && !a->m.chips.longField);
	return line >= first && y < AMI_HEIGHT ? (a == &behind.copy ? behind.ami : a)->picture + y * AMI_WIDTH : NULL;
}

// A byte's bits, one to a byte, the first on the screen lowest; and the colour each value of two playfields has, with
// the first in front and with the second
static uint64_t spread[256];
static uint8_t playfields[2][64];

static void tables(void) {
	for (unsigned i = 0; i < 256; i++) {
		spread[i] = 0;
		for (unsigned b = 0; b < 8; b++) {
			spread[i] |= (uint64_t) (i >> (7 - b) & 1) << (8 * b);
		}
	}
	for (unsigned i = 0; i < 64; i++) {
		unsigned const one = (i & 1) | (i >> 1 & 2) | (i >> 2 & 4), two = (i >> 1 & 1) | (i >> 2 & 2) | (i >> 3 & 4);
		playfields[0][i] = (uint8_t) (one || !two ? one : 8 + two);
		playfields[1][i] = (uint8_t) (two ? 8 + two : one);
	}
}

static void paletteSet(struct Ami* a, unsigned n) {
	uint16_t const color = a->m.chips.color[n];
	a->palette[n] = rgb(color);
	a->palette[32 + n] = rgb(color >> 1 & 0x777);
}

// Dots with no sprite in them, up to 16 (8 in high resolution) unless nothing's left of the bitplanes
static void plain(struct Ami* a, unsigned dots, uint32_t* out) {
	struct AmiChips* const c = &a->m.chips;
	if (c->mode & 0x40) {
		for (unsigned i = 0; i < dots; i++) {
			unsigned const seen = superDot(c, NULL, out ? out + 2 * i : NULL);
			if (c->windowOn && c->planesSeen) {
				collide(c, seen, 0);
			}
		}
		return;
	}
	bool const high = c->mode & 0x8000;
	unsigned const count = c->mode >> 12 & 7, planes = count < 6 ? count : 6, mask = c->clxcon >> 6 & 0x3F;
	bool const hold = (c->mode & 0xC00) == 0x800 && count >= 5;
	uint64_t bits[2] = { 0, 0 };
	unsigned const step = high ? 2 * dots : dots;
	for (unsigned p = 0; p < 6; p++) {
		uint16_t const v = c->shift[p];
		if (v) {
			if (p < planes) {
				bits[0] |= spread[v >> 8] << p;
				bits[1] |= spread[v & 0xFF] << p;
			}
			c->shift[p] = (uint16_t) (step < 16 ? v << step : 0);
		}
	}
	if (!c->windowOn || !(bits[0] | bits[1])) {
		if (c->windowOn && c->planesSeen && !(c->clxcon & mask)) {
			c->clxdat |= 1;
		}
		c->held = hold ? c->color[0] : c->held;
		uint32_t const border = borderBlack(c) ? 0 : a->palette[0];
		for (unsigned i = 0; out && i < 2 * dots; i++) {
			out[i] = border;
		}
		return;
	}
	uint8_t at[16];
	memcpy(at, bits, sizeof(at));
#if __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
	for (unsigned i = 0; i < 16; i++) {
		at[i] = (uint8_t) (bits[i >> 3] >> (8 * (i & 7)));
	}
#endif
	if (!(c->clxdat & 1)) {
		for (unsigned i = 0; i < dots; i++) {
			unsigned const seen = high ? at[2 * i] | at[2 * i + 1] : at[i];
			c->clxdat |= !((seen ^ c->clxcon) & mask);
		}
	}
	if (hold) {
		for (unsigned i = 0; i < step; i++) {
			unsigned const v = at[i] & 15;
			switch (at[i] >> 4) {
			case 0: c->held = c->color[v]; break;
			case 1: c->held = (uint16_t) ((c->held & 0xFF0) | v); break;
			case 2: c->held = (uint16_t) ((c->held & 0x0FF) | v << 8); break;
			default: c->held = (uint16_t) ((c->held & 0xF0F) | v << 4);
			}
			if (out && high) {
				out[i] = rgb(c->held);
			} else if (out) {
				out[2 * i] = out[2 * i + 1] = rgb(c->held);
			}
		}
		return;
	}
	if (!out) {
		return;
	}
	if (c->mode & 0x400) {
		const uint8_t* const front = playfields[c->con2 >> 6 & 1];
		for (unsigned i = 0; i < step; i++) {
			at[i] = front[at[i]];
		}
	} else if (!halfBrite(c)) {
		for (unsigned i = 0; i < step; i++) {
			at[i] &= 31;
		}
	}
	if (high) {
		for (unsigned i = 0; i < step; i++) {
			out[i] = a->palette[at[i]];
		}
	} else {
		for (unsigned i = 0; i < step; i++) {
			out[2 * i] = out[2 * i + 1] = a->palette[at[i]];
		}
	}
}

static uint32_t sooner(uint32_t most, uint32_t x, uint32_t event) { return event > x && event - x < most ? event - x : most; }

// --- AGA's Denise, Lisa: a dot is four quarters, the pixels of super-high resolution

// How many words a fetch has, by FMODE's two bits for bitplanes or for sprites
static unsigned fetchWords(unsigned bits) { return (bits & 1) + (bits >> 1 & 1) + (bits & 3 ? (bits & 3) == 3 ? 2 : 1 : 1); }

static unsigned planeCount(uint16_t mode) { return mode & 0x10 ? mode & 0x7000 ? 0 : 8 : mode >> 12 & 7; }

struct LisaSprite { unsigned those, color, front; };
// A sprite's bits over those of the sprites after it
static inline void lisaOver(const struct AmiChips* c, int n, unsigned bits, struct LisaSprite* s) {
	unsigned const odd = c->lisa.con4 << 4 & 0xF0, even = c->lisa.con4 & 0xF0, pair = (unsigned) n >> 1;
	s->those |= 1u << n;
	if (n & 1 && c->sprite[n].attached) {
		s->color = odd | bits << 2;
	} else if (!(n & 1) && c->sprite[n + 1].attached) {
		s->color = (s->front == pair && s->those >> (n + 1) & 1 ? s->color : odd) | bits;
	} else {
		s->color = (n & 1 ? odd : even) | pair * 4 | bits;
	}
	s->front = pair;
}

static struct LisaSprite lisaSprites(struct AmiChips* c, uint32_t at, unsigned pixel, unsigned unit) {
	struct LisaSprite all = { 0, 0, 8 };
	bool const twice = c->lisa.fmode & 0x8000;   // (doubled lines: the top bit of its place isn't looked at)
	for (int n = 7; n >= 0; n--) {
		struct AmiSprite* const s = &c->sprite[n];
		struct AmiWide* const w = &c->lisa.sprite[n];
		if (s->armed && !((at ^ (s->dot * 4u + w->fine)) & (twice ? 0x3FF : 0x7FF))) {
			w->shiftA = w->dataA, w->shiftB = w->dataB;
			w->left = (uint16_t) (16 * fetchWords(c->lisa.fmode >> 2) * pixel);
		}
		if (!w->left) {
			continue;
		}
		unsigned const bits = (unsigned) (w->shiftA >> 63 | (w->shiftB >> 63) << 1);
		w->left = (uint16_t) (w->left - unit);
		if (!(w->left % pixel)) {
			w->shiftA <<= 1, w->shiftB <<= 1;
		}
		if (!bits) {
			continue;
		}
		lisaOver(c, n, bits, &all);
	}
	return all;
}

// The same for units in a row, at most 64, in which none starts: whether there's anything of them
static bool lisaSpriteRow(struct AmiChips* c, unsigned pixel, unsigned unit, uint32_t n, struct LisaSprite* row) {
	bool any = false;
	for (int i = 7; i >= 0; i--) {
		struct AmiWide* const w = &c->lisa.sprite[i];
		uint32_t const units = w->left / unit < n ? w->left / unit : n;
		if (!(w->shiftA | w->shiftB)) {
			w->left = (uint16_t) (w->left - units * unit);
			continue;
		}
		for (uint32_t at = 0; at < units; ) {
			uint32_t const rest = (w->left % pixel ? w->left % pixel : pixel) / unit, some = rest < units - at ? rest : units - at;
			unsigned const bits = (unsigned) (w->shiftA >> 63 | (w->shiftB >> 63) << 1);
			if (bits && !any) {
				any = true;
				for (uint32_t k = 0; k < n; k++) {
					row[k] = (struct LisaSprite) { 0, 0, 8 };
				}
			}
			for (uint32_t k = at; bits && k < at + some; k++) {
				lisaOver(c, i, bits, &row[k]);
			}
			w->left = (uint16_t) (w->left - some * unit);
			if (some == rest) {
				w->shiftA <<= 1, w->shiftB <<= 1;
			}
			at += some;
		}
	}
	return any;
}

static void lisaCollide(struct AmiChips* c, unsigned planes, unsigned sprites) {
	unsigned const value = (c->clxcon & 0x3F) | (c->lisa.clxcon2 & 3u) << 6, on = (c->clxcon >> 6 & 0x3F) | (c->lisa.clxcon2 & 0xC0u);
	unsigned const wrong = (planes ^ value) & on;
	bool const even = !(wrong & 0xAA), odd = !(wrong & 0x55) && (even || c->mode & 0x400);
	unsigned pairs = 0;
	for (int i = 0; i < 4; i++) {
		pairs |= (sprites >> (2 * i) & 1 || (sprites >> (2 * i + 1) & 1 && c->clxcon >> (12 + i) & 1)) ? 1u << i : 0;
	}
	c->clxdat |= (uint16_t) ((odd && even) | (odd ? pairs << 1 : 0) | (even ? pairs << 5 : 0));
	for (int i = 0, bit = 9; i < 4; i++) {
		for (int j = i + 1; j < 4; j++, bit++) {
			c->clxdat |= (uint16_t) ((pairs >> i & pairs >> j & 1) << bit);
		}
	}
}

// The colour of a pixel of the bitplanes, and whether a sprite with a place in front is before it
static uint32_t lisaColor(struct AmiChips* c, unsigned planes, unsigned count, bool fresh, unsigned front, bool* behind) {
	struct AmiLisa* const l = &c->lisa;
	unsigned const mask = l->con4 >> 8;
	*behind = !planes || front < (c->con2 >> 3 & 7u);
	if (c->mode & 0x400) {
		static const uint8_t offsets[8] = { 0, 2, 4, 8, 16, 32, 64, 128 };
		unsigned one = 0, two = 0;
		for (int i = 0; i < 4; i++) {
			one |= (planes >> (2 * i) & 1) << i;
			two |= (planes >> (2 * i + 1) & 1) << i;
		}
		*behind = !(one && front >= (c->con2 & 7u)) && !(two && front >= (c->con2 >> 3 & 7u));
		return l->color[(two && (c->con2 & 0x40 || !one) ? two + offsets[c->con3 >> 10 & 7] : one) ^ mask];
	}
	if (c->mode & 0x800 && count == 8) {
		unsigned const v = planes & 0xFC;
		if (fresh) {
			switch (planes & 3) {
			case 0: l->last = l->color[(planes >> 2) ^ mask]; break;
			case 1: l->last = (l->last & 0xFFFF03) | v; break;
			case 2: l->last = (l->last & 0x03FFFF) | v << 16; break;
			default: l->last = (l->last & 0xFF03FF) | v << 8;
			}
		}
		return l->last;
	}
	if (c->mode & 0x800 && count == 6) {
		unsigned const v = (planes & 15) * 0x11;
		if (fresh) {
			switch (planes >> 4) {
			case 0: l->last = l->color[(planes & 15) ^ mask]; break;
			case 1: l->last = (l->last & 0xFFFF00) | v; break;
			case 2: l->last = (l->last & 0x00FFFF) | v << 16; break;
			default: l->last = (l->last & 0xFF00FF) | v << 8;
			}
		}
		return l->last;
	}
	if (count == 6 && halfBrite(c)) {
		uint32_t const color = l->color[(planes & 31) ^ mask];
		return planes & 32 ? color >> 1 & 0x7F7F7F : color;
	}
	return l->color[planes ^ mask];
}

// What stays the same through a run of dots, places in quarters. They're drawn two at a time (unit), unless something
// happens between those
struct LisaRun {
	unsigned step, count, some, late, one, two, pixel, unit;   // step: how many quarters a pixel lasts
	uint32_t open, close;
	bool black, anywhere;
	unsigned sprites;   // those that are on or start in it, a bit each
};

// The window's edges and new words for the bitplanes, at their places
static void lisaEvents(struct AmiChips* c, const struct LisaRun* r, uint32_t at) {
	struct AmiLisa* const l = &c->lisa;
	c->windowOn = at == r->open ? 1 : at == r->close ? 0 : c->windowOn;
	if (!c->planesNew) {
		return;
	}
	unsigned const phase = at - 4;
	if (c->planesNew & 1 && !((phase ^ r->one) & r->late)) {
		for (int p = 0; p < 8; p += 2) {
			l->shift[p] = l->held[p];
		}
		c->planesNew &= 2;
	}
	if (c->planesNew & 2 && !((phase ^ r->two) & r->late)) {
		for (int p = 1; p < 8; p += 2) {
			l->shift[p] = l->held[p];
		}
		c->planesNew &= 1;
	}
}

// A unit with sprites, after its events
static uint32_t lisaUnit(struct AmiChips* c, const struct LisaRun* r, uint32_t at) {
	struct AmiLisa* const l = &c->lisa;
	unsigned const phase = at - 4;
	unsigned planes = 0;
	for (unsigned p = 0; p < 8; p++) {
		planes |= (unsigned) (l->shift[p] >> 63) << p;
	}
	// (Each half of the planes moves on by its own delay)
	if (!((phase - r->one + r->unit) % r->step)) {
		for (int p = 0; p < 8; p += 2) {
			l->shift[p] <<= 1;
		}
	}
	if (!((phase - r->two + r->unit) % r->step)) {
		for (int p = 1; p < 8; p += 2) {
			l->shift[p] <<= 1;
		}
	}
	struct LisaSprite const s = lisaSprites(c, at, r->pixel, r->unit);
	bool const inside = c->windowOn && c->planesSeen;
	planes &= c->windowOn ? r->some : 0;
	bool behind;
	uint32_t color = lisaColor(c, planes, r->count, !((phase - r->one) % r->step), s.front, &behind);
	// (The border doesn't have con4's mask: vAmigaTS's bplam1 and 5)
	color = inside ? color : r->black ? 0 : l->color[0];
	if (s.those && (inside ? behind : r->anywhere)) {
		color = l->color[s.color];
	}
	if (inside) {
		lisaCollide(c, planes, s.those);
	}
	return color;
}

// How many quarters from this one, whose events have been, only shifting happens in, up to a number; 0 as a sprite starts
static uint32_t lisaQuiet(const struct AmiChips* c, const struct LisaRun* r, uint32_t at, uint32_t most) {
	uint32_t n = most, next;
	next = r->open - at;
	n = next && next < n ? next : n;
	next = r->close - at;
	n = next && next < n ? next : n;
	if (c->planesNew & 1) {
		next = (r->one - (at - 4)) & r->late;
		n = next < n ? next : n;
	}
	if (c->planesNew & 2) {
		next = (r->two - (at - 4)) & r->late;
		n = next < n ? next : n;
	}
	uint32_t const around = c->lisa.fmode & 0x8000 ? 0x3FF : 0x7FF;
	for (unsigned rest = r->sprites; rest; rest &= rest - 1) {
		int const i = __builtin_ctz(rest);
		if (c->lisa.sprite[i].left && n > 64 * r->unit) {
			n = 64 * r->unit;
		}
		if (c->sprite[i].armed) {
			next = (c->sprite[i].dot * 4u + c->lisa.sprite[i].fine - at) & around;
			n = next < n ? next : n;
		}
	}
	return n;
}

// The numbers of whole pixels of all the planes
static void lisaWhole(struct AmiLisa* l, unsigned count, unsigned pixels, uint8_t* to) {
	for (unsigned b = 0; b * 8 < pixels; b++) {
		uint64_t v = 0;
		for (unsigned p = 0; p < count; p++) {
			v |= spread[l->shift[p] >> (56 - 8 * b) & 0xFF] << p;
		}
		memcpy(to + 8 * b, &v, 8);
	}
	for (int p = 0; p < 8; p++) {
		l->shift[p] = pixels < 64 ? l->shift[p] << pixels : 0;
	}
}

// The even or the odd planes' part of each unit's number
static void lisaShift(struct AmiLisa* l, int first, unsigned gone, unsigned step, uint32_t n, uint8_t* to) {
	uint8_t pixels[80];
	unsigned const here = step - gone % step, shifts = n < here ? 0 : 1 + (n - here) / step;
	for (unsigned b = 0; b * 8 <= shifts; b++) {
		uint64_t v = 0;
		for (int p = first; p < 8 && b < 8; p += 2) {
			v |= spread[l->shift[p] >> (56 - 8 * b) & 0xFF] << p;
		}
		memcpy(pixels + 8 * b, &v, 8);
	}
	for (int p = first; p < 8; p += 2) {
		l->shift[p] = shifts < 64 ? l->shift[p] << shifts : 0;
	}
	unsigned left = here;
	for (uint32_t i = 0, k = 0; i < n; i++) {
		to[i] |= pixels[k];
		if (!--left) {
			left = step, k++;
		}
	}
}

static void lisaFill(uint32_t* to, uint32_t n, uint32_t color) {
	for (uint32_t i = 0; i < n; i++) {
		to[i] = color;
	}
}

static bool lisaEmpty(const struct AmiLisa* l) {
	return !(l->shift[0] | l->shift[1] | l->shift[2] | l->shift[3] | l->shift[4] | l->shift[5] | l->shift[6] | l->shift[7]);
}

// Units in a row without their sprites, and the window as it is: at most 64, or any number when the planes are empty.
// How many units each of the planes' numbers is for; 0 when they're all 0 or it's the border
static unsigned lisaPlanes(struct AmiChips* c, const struct LisaRun* r, uint32_t at, uint32_t n, uint32_t* to, uint8_t* numbers) {
	struct AmiLisa* const l = &c->lisa;
	bool const inside = c->windowOn && c->planesSeen, holds = c->mode & 0x800 && !(c->mode & 0x400) && (r->count == 6 || r->count == 8);
	// (A unit is 1 or 2 quarters and a pixel 1, 2 or 4 units: shifts do for what are divisions)
	unsigned const half = r->unit >> 1, step = r->step >> half, gone = (at - 4 - r->one) >> half, gone2 = (at - 4 - r->two) >> half;
	uint32_t const border = r->black ? 0 : l->color[0];
	bool behind;
	if (lisaEmpty(l)) {
		// (Held colours come from colour 0 again with every pixel of no planes)
		uint32_t const from = holds ? (0u - gone) & (step - 1) : 0, before = l->last;
		uint32_t const color = lisaColor(c, 0, r->count, from < n, 8, &behind);
		if (from) {
			lisaFill(to, from < n ? from : n, inside ? before : border);
		}
		if (from < n) {
			lisaFill(to + from, n - from, inside ? color : border);
		}
		if (inside && !(c->clxdat & 1)) {
			lisaCollide(c, 0, 0);
		}
		return 0;
	}
	if (!inside && !holds) {
		unsigned const one = ((gone & (step - 1)) + n) >> (step >> 1), two = ((gone2 & (step - 1)) + n) >> (step >> 1);
		for (int p = 0; p < 8; p++) {
			unsigned const shifts = p & 1 ? two : one;
			l->shift[p] = shifts < 64 ? l->shift[p] << shifts : 0;
		}
		lisaFill(to, n, border);
		return 0;
	}
	// Whole pixels, as nearly always, or units
	bool const whole = !((gone | gone2 | n) & (step - 1));
	unsigned const each = whole ? step : 1, count = n >> (each >> 1);
	if (whole) {
		lisaWhole(l, r->count, count, numbers);
	} else {
		memset(numbers, 0, n);
		lisaShift(l, 0, gone, step, n, numbers);
		lisaShift(l, 1, gone2, step, n, numbers);
	}
	unsigned const some = c->windowOn ? r->some : 0, mask = l->con4 >> 8;
	uint32_t many[64];
	uint32_t* const colors = inside && each == 1 ? to : many;
	if (holds) {
		for (unsigned i = 0; i < count; i++) {
			colors[i] = lisaColor(c, numbers[i] & some, r->count, whole || !((gone + i) & (step - 1)), 8, &behind);
		}
	} else if (c->mode & 0x400 || (r->count == 6 && halfBrite(c))) {
		uint32_t color = 0;
		unsigned last = 256;
		for (unsigned i = 0; i < count; i++) {
			unsigned const v = numbers[i] & some;
			color = v == last ? color : lisaColor(c, v, r->count, true, 8, &behind);
			colors[i] = color, last = v;
		}
	} else {
		for (unsigned i = 0; i < count; i++) {
			colors[i] = l->color[(numbers[i] & some) ^ mask];
		}
	}
	if (!inside) {
		lisaFill(to, n, border);
		return 0;
	}
	for (unsigned i = 0; i < count && each > 1; i++) {
		for (unsigned k = 0; k < each; k++) {
			*to++ = colors[i];
		}
	}
	// (Without sprites, only the two halves of the planes can meet)
	for (unsigned i = 0, last = 256; i < count && !(c->clxdat & 1); i++) {
		unsigned const v = numbers[i] & some;
		if (v != last) {
			lisaCollide(c, v, 0);
		}
		last = v;
	}
	return each;
}

// Which of the planes' numbers a sprite in front of a playfield is behind: lisaColor's rule
static bool lisaBehind(const struct AmiChips* c, unsigned planes, unsigned front) {
	if (c->mode & 0x400) {
		return !(planes & 0x55 && front >= (c->con2 & 7u)) && !(planes & 0xAA && front >= (c->con2 >> 3 & 7u));
	}
	return !planes || front < (c->con2 >> 3 & 7u);
}

static void lisaUnits(struct AmiChips* c, const struct LisaRun* r, uint32_t at, uint32_t n, uint32_t* to) {
	struct LisaSprite row[64];
	uint8_t numbers[80];
	bool any = false;
	for (int i = 0; r->sprites && i < 8 && !any; i++) {
		any = c->lisa.sprite[i].left;
	}
	any = any && lisaSpriteRow(c, r->pixel, r->unit, n, row);
	unsigned const each = lisaPlanes(c, r, at, n, to, numbers), some = c->windowOn ? r->some : 0;
	bool const inside = c->windowOn && c->planesSeen;
	unsigned last = 0;
	for (uint32_t i = 0; any && i < n; i++) {
		if (!row[i].those) {
			continue;
		}
		unsigned const planes = each ? numbers[i >> (each >> 1)] & some : 0, now = row[i].those << 8 | planes;
		if (inside ? lisaBehind(c, planes, row[i].front) : r->anywhere) {
			to[i] = c->lisa.color[row[i].color];
		}
		if (inside && now != last) {
			lisaCollide(c, planes, row[i].those);
			last = now;
		}
	}
}

static void lisaDots(struct AmiChips* c, uint32_t x, uint32_t n, uint32_t* out) {
	unsigned const step = c->mode & 0x40 ? 1 : c->mode & 0x8000 ? 2 : 4, count = planeCount(c->mode), kind = c->con3 >> 6 & 3;
	bool const extra = c->mode & 1;
	struct LisaRun r = {
		.step = step, .count = count, .some = (1u << count) - 1, .late = 16 * fetchWords(c->lisa.fmode) * step - 1,
		.one = (c->con1 & 15u) << 2 | (c->con1 >> 8 & 3) | (c->con1 >> 10 & 3u) << 6,
		.two = (c->con1 >> 4 & 15u) << 2 | (c->con1 >> 12 & 3) | (c->con1 >> 14 & 3u) << 6,
		.pixel = kind == 3 ? 1 : kind == 2 || (!kind && step == 1) ? 2 : 4,
		.open = c->windowOpens * 4u + c->windowFine[0], .close = c->windowCloses * 4u + c->windowFine[1],
		.black = extra && c->con3 & 0x20, .anywhere = extra && c->con3 & 2,
	};
	uint32_t colors[64];
	uint32_t at = x * 4;
	unsigned odd = r.one | r.two | r.open | r.close | step;
	// (Of the sprites, those that are on or start in these dots)
	uint32_t const around = c->lisa.fmode & 0x8000 ? 0x3FF : 0x7FF;
	for (int i = 0; i < 8; i++) {
		uint32_t const start = c->sprite[i].dot * 4u + c->lisa.sprite[i].fine;
		if (c->lisa.sprite[i].left || (c->sprite[i].armed && ((start - at) & around) < n * 4)) {
			odd |= c->lisa.sprite[i].fine | c->lisa.sprite[i].left | r.pixel;
			r.sprites |= 1u << i;
		}
	}
	r.unit = odd & 1 ? 1 : 2;
	unsigned const half = r.unit >> 1;
	for (uint32_t const end = (x + n) * 4; at < end; ) {
		uint32_t const from = at, most = lisaEmpty(&c->lisa) && !c->planesNew && r.unit == 2 && out ? end - at : 64 * r.unit;
		uint32_t const to = end - at < most ? end : at + most;
		uint32_t* const line = r.unit == 2 && out ? out : colors;
		while (at < to) {
			lisaEvents(c, &r, at);
			uint32_t const quiet = lisaQuiet(c, &r, at, to - at);
			if (quiet) {
				lisaUnits(c, &r, at, quiet >> half, line + ((at - from) >> half));
				at += quiet;
			} else {
				line[(at - from) >> half] = lisaUnit(c, &r, at);
				at += r.unit;
			}
		}
		for (uint32_t i = 0; r.unit == 1 && out && i < to - from; i += 2) {
			out[i / 2] = superColor(colors[i], colors[i + 1]);
		}
		out = out ? out + (to - from) / 2 : NULL;
	}
}

// Dots in a row, from Denise's count x, with nothing written to it meanwhile
static void dots(struct Ami* a, uint32_t x, uint32_t n, uint32_t* out) {
	struct AmiChips* const c = &a->m.chips;
	if (aga(a)) {
		lisaDots(c, x, n, out);
		return;
	}
	uint32_t const open = c->windowOpens, close = c->windowCloses;
	unsigned const late = wordDots(c->mode);
	while (n) {
		// Where sprites are, one at a time
		bool sprites = false;
		uint32_t most = n;
		for (int i = 0; i < 8; i++) {
			const struct AmiSprite* const s = &c->sprite[i];
			sprites |= s->left || (s->armed && s->dot == x);
			most = s->armed ? sooner(most, x, s->dot) : most;
		}
		if (sprites) {
			dot(c, x, out);
			x++, n--;
			out = out ? out + 2 : NULL;
			continue;
		}
		// The rest up to the next sprite, in runs between what changes them
		n -= most;
		while (most) {
			c->windowOn = x == open ? 1 : c->windowOn;
			c->windowOn = x == close ? 0 : c->windowOn;
			uint32_t run = sooner(sooner(most, x, open), x, close);
			if (c->planesNew) {
				unsigned const at = x - 1, one = (c->con1 - at) & late, two = ((c->con1 >> 4) - at) & late;
				if (c->planesNew & 1 && !one) {
					c->shift[0] = c->planesHeld[0], c->shift[2] = c->planesHeld[2], c->shift[4] = c->planesHeld[4];
					c->planesNew &= 2;
				}
				if (c->planesNew & 2 && !two) {
					c->shift[1] = c->planesHeld[1], c->shift[3] = c->planesHeld[3], c->shift[5] = c->planesHeld[5];
					c->planesNew &= 1;
				}
				run = c->planesNew & 1 && one < run ? one : run;
				run = c->planesNew & 2 && two < run ? two : run;
			}
			if (run > late + 1u && c->shift[0] | c->shift[1] | c->shift[2] | c->shift[3] | c->shift[4] | c->shift[5]) {
				run = late + 1;
			}
			plain(a, run, out);
			x += run, most -= run;
			out = out ? out + 2 * run : NULL;
		}
	}
}

// What's written to Denise gets there two clocks after a colour would, for its colours are the last thing before the
// screen (vAmigaTS's diwtim1 and copbpl1, beside its waitmask1)
enum { LATE = 3 };

static void deniseWrite(struct AmiChips* c, uint32_t reg, uint64_t wide) {
	uint16_t const data = (uint16_t) wide;
	if (reg >= 0x140 && reg < 0x180) {
		struct AmiSprite* const s = &c->sprite[(reg - 0x140) >> 3 & 7];
		switch (reg >> 1 & 3) {
		case 0: s->dot = (uint16_t) ((data & 0xFF) << 1 | (s->dot & 1)); break;
		case 1: s->dot = (uint16_t) ((s->dot & 0x1FE) | (data & 1)); s->attached = data >> 7 & 1; s->armed = 0; break;
		case 2: s->dataA = data; s->armed = 1; break;
		default: s->dataB = data;
		}
		struct AmiWide* const w = &c->lisa.sprite[s - c->sprite];
		switch (reg >> 1 & 3) {
		case 1: w->fine = data >> 3 & 3; break;
		case 2: w->dataA = wide; break;
		case 3: w->dataB = wide; break;
		}
		return;
	}
	switch (reg) {
	case 0x08E:
		c->windowOpens = data & 0xFF;
		c->windowFine[0] = 0;
		break;
	case 0x090:
		c->windowCloses = (data & 0xFF) | 0x100;
		c->windowFine[1] = 0;
		break;
	case 0x1E4:
		c->windowOpens = (uint16_t) ((c->windowOpens & 0xFF) | (data & 0x20) << 3);
		c->windowCloses = (uint16_t) ((c->windowCloses & 0xFF) | (data & 0x2000) >> 5);
		c->windowFine[0] = data >> 3 & 3, c->windowFine[1] = data >> 11 & 3;
		break;
	case 0x106: c->con3 = data; break;
	case 0x10C: c->lisa.con4 = data; break;
	case 0x10E: c->lisa.clxcon2 = data; break;
	case 0x098: c->clxcon = data; break;
	case 0x100: c->mode = data; break;
	case 0x102: c->con1 = data; break;
	case 0x104: c->con2 = data; break;
	}
}

static void planesArrive(struct AmiChips* c) {
	if (c->planesTrip == 1) {
		c->planesTrip = 0;
		memcpy(c->planesHeld, c->planesOnWay, sizeof(c->planesHeld));
		memcpy(c->lisa.held, c->lisa.onWay, sizeof(c->lisa.held));
		c->planesNew = 3, c->planesSeen = 1;
	}
}

// Draws what the beam has gone by since the last time. That's put off until something Denise goes by is about to
// change, so it can be done in long runs; a line's end is the longest it waits
static void deniseDraw(struct Ami* a) {
	struct AmiChips* const c = &a->m.chips;
	uint32_t h = c->drawn, end = c->drawTo;
	c->drawn = c->drawTo;
	while (h < end) {
		uint32_t n = end - h;
		planesArrive(c);
		if (c->planesTrip && n > c->planesTrip - 1u) {
			n = c->planesTrip - 1u;
		}
		while (c->lates && c->late[0].left == 1) {
			deniseWrite(c, c->late[0].reg, c->late[0].data);
			c->lates--;
			memmove(c->late, c->late + 1, 3 * sizeof(*c->late));
			memset(&c->late[3], 0, sizeof(*c->late));
		}
		if (c->lates && n > c->late[0].left - 1u) {
			n = c->late[0].left - 1u;
		}
		bool const wrapped = h < WRAP_CLOCK;
		uint32_t const stop = h < COUNT_CLOCK ? COUNT_CLOCK : h == COUNT_CLOCK ? COUNT_CLOCK + 1 : wrapped ? WRAP_CLOCK : h < FIRST_CLOCK ? FIRST_CLOCK : AMI_LINE_CLOCKS;
		n = n < stop - h ? n : stop - h;
		c->planesTrip = (uint8_t) (c->planesTrip ? c->planesTrip - n : 0);
		for (int i = 0; i < c->lates; i++) {
			c->late[i].left = (uint16_t) (c->late[i].left - n);
		}
		if (h == WRAP_CLOCK) {
			c->planesSeen = 0;
			c->held = c->color[0];   // (the window stays as it is: with its stop never reached, it's open on the next line)
			for (int i = 0; i < 8; i++) {
				c->sprite[i].left = 0;
				c->lisa.sprite[i].left = 0;
			}
			c->lisa.last = c->lisa.color[0];
		}
		uint32_t* line = NULL;
		if (wrapped || h >= FIRST_CLOCK) {
			line = c->v || !wrapped ? pictureLine(a, wrapped ? c->v - 1u : c->v) : NULL;
			line = line ? line + (h + (wrapped ? AMI_LINE_CLOCKS : 0) - FIRST_CLOCK) * 4 : NULL;
		}
		// Denise's own counter goes on from $1C7 to 2, five dots into Agnus's line (vAmigaTS's steal1, waitmask1 and
		// skipmask3: what the copper writes to a colour, beside the bitplanes)
		if (h != COUNT_CLOCK) {
			dots(a, (h < COUNT_CLOCK ? h + AMI_LINE_CLOCKS : h) * 2 - 3, 2 * n, line);
		} else {
			dots(a, 0x1C7, 1, line);
			dots(a, 2, 1, line ? line + 2 : NULL);
		}
		if (line && !(c->con0 & 4)) {
			memcpy(line + AMI_WIDTH, line, 4 * n * sizeof(*line));
		}
		h += n;
	}
}


static void denise(struct Ami* a) {
	if (!behind.on) {
		deniseDraw(a);
	}
}

static void lateAdd(struct AmiChips* c, uint32_t reg, uint64_t data) {
	if (c->lates < 4) {   // (there's a write a clock at most, so never more than three)
		c->late[c->lates++] = (struct AmiLate) { data, (uint16_t) reg, LATE };
	}
}

static void deniseLate(struct Ami* a, uint32_t reg, uint64_t data) {
	struct AmiChips* const c = &a->m.chips;
	if (behind.on) {
		tell(c, TELL_LATE, reg, data);
		return;
	}
	deniseDraw(a);
	lateAdd(c, reg, data);
}

static void planesLeave(struct AmiChips* c) {
	planesArrive(c);   // (in super-high resolution there are some every two clocks)
	memcpy(c->planesOnWay, c->planes, sizeof(c->planesOnWay));
	memcpy(c->lisa.onWay, c->lisa.planes, sizeof(c->lisa.onWay));
	c->planesTrip = LATE;
}

static void deniseStart(struct Ami* a) {
	tables();
	for (unsigned i = 0; i < 32; i++) {
		paletteSet(a, i);
	}
}

static uint32_t behindDo(struct Ami* a, uint32_t at) {
	struct AmiChips* const c = &a->m.chips;
	uint64_t const head = behind.words[at++ % TELL_WORDS], data = behind.words[at++ % TELL_WORDS];
	uint32_t const which = (uint32_t) (head >> 32);
	c->drawTo = (uint16_t) (head >> 8);
	deniseDraw(a);
	switch (head & 0xFF) {
	case TELL_LINE: c->drawn = c->drawTo = 0; // fall through
	case TELL_BEAM: c->v = (uint16_t) data; c->longField = (uint8_t) which; break;
	case TELL_FIELD: c->beamcon = (uint16_t) data; break;
	case TELL_CON0: c->con0 = (uint16_t) data; break;
	case TELL_FMODE: c->lisa.fmode = (uint16_t) data; break;
	case TELL_COLOR: c->color[which] = (uint16_t) data; paletteSet(a, which); break;
	case TELL_WIDE: c->lisa.color[which] = (uint32_t) data; break;
	case TELL_LATE: lateAdd(c, which, data); break;
	case TELL_PLANES: {
		uint64_t const some[2] = { data, behind.words[at++ % TELL_WORDS] };
		memcpy(c->planes, some, sizeof(c->planes));
		for (int i = 0; i < 8; i++) {
			c->lisa.planes[i] = behind.words[at++ % TELL_WORDS];
		}
		planesLeave(c);
	}
	}
	return at;
}

static void* behindRun(void* unused) {
	(void) unused;
	pthread_mutex_lock(&behind.lock);
	for (;;) {
		while (behind.head == behind.tail && !behind.quit) {
			pthread_cond_wait(&behind.work, &behind.lock);
		}
		if (behind.quit) {
			break;
		}
		uint32_t const head = behind.head;
		uint32_t at = behind.tail;
		pthread_mutex_unlock(&behind.lock);
		while (at != head) {
			at = behindDo(&behind.copy, at);
		}
		pthread_mutex_lock(&behind.lock);
		behind.tail = at;
		pthread_cond_signal(&behind.back);
	}
	pthread_mutex_unlock(&behind.lock);
	return NULL;
}

// Hands the drawing state over, for a frame
void chipsBehind(struct Ami* a) {
	if (a->alone || behind.failed) {
		return;
	}
	if (!behind.started) {
		behind.quit = false;
		behind.head = behind.tail = behind.put = behind.given = 0;
		behind.room = TELL_WORDS;
		behind.failed = pthread_create(&behind.thread, NULL, behindRun, NULL);
		if (behind.failed) {
			return;
		}
		behind.started = true;
	}
	// (It has nothing to do now, so the copy is free to change)
	behind.ami = a;
	behind.copy.model = a->model;
	behind.copy.ntsc = a->ntsc;
	behind.copy.m.chips = a->m.chips;
	memcpy(behind.copy.palette, a->palette, sizeof(a->palette));
	behind.reads = 0;
	behind.on = true;
}

// And takes it back, all of it drawn
static void behindEnd(struct Ami* a) {
	if (!behind.on) {
		return;
	}
	struct AmiChips* const c = &a->m.chips;
	const struct AmiChips* const d = &behind.copy.m.chips;
	tell(c, TELL_DRAW, 0, 0);
	behindWait(0);
	behind.on = false;
	memcpy(a->palette, behind.copy.palette, sizeof(a->palette));
	memcpy(c->late, d->late, sizeof(c->late));
	c->lates = d->lates;
	c->mode = d->mode, c->con1 = d->con1, c->con2 = d->con2, c->con3 = d->con3;
	memcpy(c->shift, d->shift, sizeof(c->shift));
	c->windowOpens = d->windowOpens, c->windowCloses = d->windowCloses, c->windowOn = d->windowOn;
	memcpy(c->windowFine, d->windowFine, sizeof(c->windowFine));
	memcpy(c->planesOnWay, d->planesOnWay, sizeof(c->planesOnWay));
	memcpy(c->planesHeld, d->planesHeld, sizeof(c->planesHeld));
	c->planesNew = d->planesNew, c->planesTrip = d->planesTrip, c->planesSeen = d->planesSeen;
	c->drawn = d->drawn;
	c->held = d->held;
	c->clxcon = d->clxcon, c->clxdat = d->clxdat;
	for (int i = 0; i < 8; i++) {
		struct AmiSprite* const s = &c->sprite[i];
		const struct AmiSprite* const t = &d->sprite[i];
		s->dataA = t->dataA, s->dataB = t->dataB, s->shiftA = t->shiftA, s->shiftB = t->shiftB, s->dot = t->dot;
		s->armed = t->armed, s->left = t->left, s->attached = t->attached;
	}
	memcpy(c->lisa.onWay, d->lisa.onWay, sizeof(c->lisa.onWay));
	memcpy(c->lisa.held, d->lisa.held, sizeof(c->lisa.held));
	memcpy(c->lisa.shift, d->lisa.shift, sizeof(c->lisa.shift));
	c->lisa.last = d->lisa.last, c->lisa.con4 = d->lisa.con4, c->lisa.clxcon2 = d->lisa.clxcon2;
	memcpy(c->lisa.sprite, d->lisa.sprite, sizeof(c->lisa.sprite));
}

void amiEnd(void) {
	if (behind.started) {
		pthread_mutex_lock(&behind.lock);
		behind.quit = true;
		pthread_cond_signal(&behind.work);
		pthread_mutex_unlock(&behind.lock);
		pthread_join(behind.thread, NULL);
		behind.started = false;
	}
}

// --- Bitplanes and sprites

// Writing the first plane's word has Denise take all of them at once, so what's fetched next can't change them
static void planesFetched(struct Ami* a) {
	struct AmiChips* const c = &a->m.chips;
	if (!behind.on) {
		deniseDraw(a);
		planesLeave(c);
		return;
	}
	uint64_t some[2] = { 0, 0 };
	memcpy(some, c->planes, sizeof(c->planes));
	tell(c, TELL_PLANES, 0, some[0]);
	behind.words[behind.put++ % TELL_WORDS] = some[1];
	for (int i = 0; i < 8; i++) {
		behind.words[behind.put++ % TELL_WORDS] = c->lisa.planes[i];
	}
}

// fetchLast: this group of eight clocks is the last, or the stop has come and the next one will be
enum { FETCH_LAST = 1, FETCH_STOP = 2 };

// By vAmigaTS's fmode01 to 11o: 32 bits at an odd word are that word twice, and the second 32 of a page are where the
// address has a 4, even if the first were there too. A page of 16 bits is one word twice
static uint32_t fetchLong(struct Ami* a, uint32_t at) {
	uint16_t const first = fetch(a, at);
	return (uint32_t) first << 16 | (at & 2 ? first : fetch(a, at + 2));
}
static uint64_t fetchWide(struct Ami* a, uint32_t at, unsigned bits) {
	switch (bits & 3) {
	case 0: return (uint64_t) fetch(a, at) << 48;
	case 1: return (uint64_t) fetchLong(a, at) << 32;
	case 2: return (uint64_t) (fetch(a, at) * 0x10001u) << 32;
	default: {
		uint64_t const first = fetchLong(a, at);
		return first << 32 | fetchLong(a, at | 4);
	}
	}
}

// The state of the bitplanes' fetches goes on by a slot: the plane it's for, 0 for none, with PLANE_LAST in the line's
// last unit, when the modulo is added
enum { PLANE_LAST = 16 };
struct PlaneState { uint8_t fetching, last, at; };
static unsigned planeStep(const struct Ami* a, struct PlaneState* f, uint32_t h) {
	const struct AmiChips* const c = &a->m.chips;
	if (h == 0 || h == 0xE0) {
		f->fetching = f->last = 0;
	}
	if (!f->fetching) {
		uint16_t const start = c->fetchStart < 0x18 ? 0x18 : c->fetchStart & 0xFC;
		if (h != start || !c->windowOpen || !dma(c, DMA_PLANES)) {
			return 0;
		}
		f->fetching = 1;
		f->at = f->last = 0;
	} else if (h == (c->fetchStop & 0xFCu)) {
		f->last |= FETCH_STOP;   // (one at the start's own clock is missed)
	}
	if (h == 0xD8) {
		f->last |= FETCH_STOP;
	}
	if (!f->at && f->last & FETCH_STOP) {
		f->last = FETCH_LAST;
	}
	// AGA's fetches: a word, two or four at once, and then as much longer until the next. What there is of a unit
	// past its eight slots is free
	bool const wide = aga(a), shres = c->con0 & 0x40, hires = c->con0 & 0x8000 && !shres;
	unsigned const every = (wide ? fetchWords(c->lisa.fmode) : 1) * (shres ? 2 : hires ? 4 : 8), unit = every > 8 ? every : 8;
	static const uint8_t low[8] = { 0, 4, 6, 2, 0, 3, 5, 1 }, high[8] = { 4, 2, 3, 1, 4, 2, 3, 1 },
		super[8] = { 2, 1, 2, 1, 2, 1, 2, 1 }, eight[8] = { 8, 4, 6, 2, 7, 3, 5, 1 };
	unsigned const at = f->at, slots = every < 8 ? every : 8;
	bool const last = f->last & FETCH_LAST && at >= unit - every;
	f->at = (uint8_t) ((at + 1) % unit);
	if (!f->at && f->last & FETCH_LAST) {
		f->fetching = 0;
	}
	// (An ECS's seven planes fetch four. More than there are slots for fetch none: vAmigaTS's modes0 and shres00)
	unsigned const count = wide ? planeCount(c->con0) : c->con0 >> 12 & 7, most = !wide && count == 7 ? 4 : count;
	unsigned const plane = at >= 8 ? 0 : (slots == 8 ? wide ? eight : low : slots == 4 ? high : super)[at];
	if (!plane || plane > most || count > (slots == 8 && !wide ? 7 : slots) || !dma(c, DMA_PLANES)) {
		return 0;
	}
	return plane | (last ? PLANE_LAST : 0);
}

static void planeFetch(struct Ami* a, unsigned slot) {
	struct AmiChips* const c = &a->m.chips;
	unsigned const plane = slot & 15;
	uint32_t* const p = &c->planePointer[plane - 1];
	bool second = !(plane & 1);
	if (aga(a)) {
		c->lisa.planes[plane - 1] = fetchWide(a, *p, c->lisa.fmode);
		*p += 2 * fetchWords(c->lisa.fmode);
		// (FMODE's bit 14: the modulo is by the line, for lines doubled, not by the plane)
		second = c->lisa.fmode & 0x4000 ? (c->v ^ c->windowStart >> 8) & 1 : second;
	} else {
		c->planes[plane - 1] = fetch(a, *p);
		*p += 2;
	}
	if (slot & PLANE_LAST) {
		*p += (uint32_t) (int32_t) c->planeModulo[second];
	}
	if (plane == 1) {
		planesFetched(a);
	}
}

static bool planeSlot(struct Ami* a, uint16_t h) {
	struct AmiChips* const c = &a->m.chips;
	struct PlaneState f = { c->fetching, c->fetchLast, c->fetchAt };
	unsigned const slot = planeStep(a, &f, h);
	c->fetching = f.fetching, c->fetchLast = f.last, c->fetchAt = f.at;
	if (slot) {
		planeFetch(a, slot);
	}
	return slot;
}

// The line as the DMA sees it, LINE_AHEAD
static uint32_t lineAhead(const struct AmiChips* c) {
	uint32_t const v = c->v + (c->h + LINE_AHEAD >= AMI_LINE_CLOCKS);
	return v >= c->fieldLines + 256u ? 0 : v;
}

static uint32_t controlStop(uint16_t ctl) { return (uint32_t) (ctl >> 8 | (ctl & 2) << 7); }
static uint32_t spriteStop(const struct AmiSprite* s) { return controlStop(s->ctl); }

// A sprite's lines, like the display window's, are compared as a line starts and when they're written
static void spriteLines(struct AmiChips* c, struct AmiSprite* s) {
	uint32_t const v = lineAhead(c);
	if (v == (uint32_t) (s->pos >> 8 | (s->ctl & 4) << 6)) {
		s->on = 1;
	}
	if (v == spriteStop(s)) {
		s->on = 0;
	}
}

static void spriteWrite(struct Ami* a, struct AmiSprite* s, unsigned reg, uint16_t data) {
	struct AmiChips* const c = &a->m.chips;
	if (reg < 2) {
		*(reg ? &s->ctl : &s->pos) = data;
		spriteLines(c, s);
	}
	// (A word written is in all of AGA's wider registers)
	deniseLate(a, 0x140 + (uint32_t) (s - c->sprite) * 8 + reg * 2, reg < 2 ? data : data * UINT64_C(0x0001000100010001));
}

static bool spriteSlot(struct Ami* a, uint16_t h) {
	struct AmiChips* const c = &a->m.chips;
	unsigned const at = (h - 0x15u) >> 1, second = at & 1;
	struct AmiSprite* const s = &c->sprite[at >> 1];
	uint16_t const first = chipsSixty(a) ? 20 : 25;
	if (c->v <= first) {
		s->on = 0;
	}
	// Its position is fetched on the first line and on the one it stops at, as long as that's so when its slot comes
	// (By vAmigaTS's interfere1 to 3b: what a program writes to its control word isn't seen a clock later, and three
	// clocks later it is, but the word that's fetched then doesn't get to its register)
	uint64_t const since = c->clock - s->written;
	uint32_t const stop = since < 3 ? controlStop(s->before) : spriteStop(s);
	bool const position = c->v == first || (c->v > first && c->v == stop);
	if ((!position && !s->on) || !dma(c, DMA_SPRITE)) {
		return false;
	}
	if (aga(a)) {
		// (With its place's top bit and FMODE's, every line of it is there twice)
		unsigned const words = fetchWords(c->lisa.fmode >> 2);
		bool const again = !position && c->lisa.fmode & 0x8000 && s->pos & 0x80 && !((c->v ^ s->pos >> 8) & 1);
		uint64_t const wide = fetchWide(a, s->pointer, c->lisa.fmode >> 2);
		s->pointer += 2 * words;
		if (!position || since != 3) {
			if (position) {
				spriteWrite(a, s, second, (uint16_t) (wide >> 48));
			} else {
				deniseLate(a, 0x144 + (uint32_t) (s - c->sprite) * 8 + second * 2, wide);
			}
		}
		if (again && second) {
			s->pointer -= 4 * words;
		}
		return true;
	}
	uint16_t const data = fetch(a, s->pointer);
	s->pointer += 2;
	if (!position || since != 3) {
		spriteWrite(a, s, position ? second : second ? 3 : 2, data);
	}
	return true;
}

// --- The copper

// The beam as the registers and the copper have it: three clocks ahead of the slot, its line a further two behind
static uint32_t beamAt(const struct AmiChips* c, unsigned slot) {
	unsigned at = slot + 3, v = c->v;
	if (at >= AMI_LINE_CLOCKS) {
		at -= AMI_LINE_CLOCKS;
		v = at < 2 ? v : v + 1 >= c->fieldLines + 256u ? 0 : v + 1;
	}
	return v << 8 | at;
}

static uint16_t beam(const struct AmiChips* c, unsigned slot) { return (uint16_t) beamAt(c, slot); }

// And as the 68000 reads it, a slot having gone by, at the end of its cycle
static uint32_t beamRead(const struct AmiChips* c) { return beamAt(c, c->h + 1u); }

static bool copperReached(const struct AmiChips* c) {
	uint16_t const mask = c->copWord[1] | 0x8000;
	return (beam(c, c->h) & mask & 0xFFFE) >= (c->copWord[0] & mask & 0xFFFE) && (c->copWord[1] & 0x8000 || !c->blit.busy);
}

static void copperJump(struct AmiChips* c, int which) {
	// (Its place is read when it can next run, so one that's changed while its DMA is off counts)
	c->copState = which ? COP_JUMP2 : COP_JUMP1;
	c->copSkip = 0;
}

static void writeRegister(struct Ami* a, uint32_t reg, uint16_t data, uint64_t slot);

static bool copperSlot(struct Ami* a, bool taken) {
	struct AmiChips* const c = &a->m.chips;
	// A wait for $E0 isn't over in that slot when a bitplane had the one before (vAmigaTS's steal1 to steal3)
	if (c->h == 0xDC && taken && c->copState == COP_WAIT && !copperReached(c)) {
		c->copState = COP_LATE;
	} else if (c->copState == COP_LATE) {
		c->copState = COP_WAIT;
		return false;
	}
	// It has one of the last two even slots' worth at the end of a line, $E0 and $E1: $E0, unless it's there for an
	// instruction's second word, which it has at $E1 (vAmigaTS's vblrace7 to 9, copvbl1 to 4, dasdma1 and coptim3)
	if (c->h == 0xE0 && c->copState == COP_SECOND) {
		c->copState = COP_HELD;
		return false;
	}
	if (c->h == 0xE1 && c->copState != COP_HELD) {
		return false;
	}
	// Every step of it needs the slot free, whether or not it uses the bus
	if (!dma(c, DMA_COPPER) || taken) {
		return false;
	}
	if (c->copState == COP_HELD) {
		c->copState = COP_SECOND;
	}
	if (c->copState >= COP_JUMP1) {
		c->copPointer = c->copStart[c->copState - COP_JUMP1];
		c->copState = COP_FIRST;
	}
	switch (c->copState) {
	case COP_FIRST:
	case COP_SECOND:
		// (A skip looks at the beam as the next instruction's first word is fetched: vAmigaTS's skipmask1 to 8)
		if (c->copSkip == SKIP_ASKED) {
			c->copSkip = copperReached(c);
		}
		c->copWord[c->copState - COP_FIRST] = fetch(a, c->copPointer);
		c->copPointer += 2;
		if (c->copState == COP_FIRST) {
			c->copState = COP_SECOND;
		} else if (c->copWord[0] & 1) {
			c->copState = COP_IDLE;
			c->copSkip = 0;
		} else {
			uint16_t const reg = c->copWord[0] & 0x1FE;
			bool const skip = c->copSkip;
			c->copState = COP_FIRST;
			c->copSkip = 0;
			if (skip) {
				break;
			}
			if (reg < (!c->copDanger ? 0x80u : ecs(a) ? 0 : 0x40u)) {
				c->copState = COP_OFF;
			} else {
				writeRegister(a, reg, c->copWord[1], c->clock + 1);   // (Paula has it a clock after the 68000 would give it)
			}
		}
		return true;
	case COP_IDLE:
		c->copState = c->copWord[1] & 1 ? COP_SKIP : COP_WAIT;
		break;
	case COP_WAIT:
		c->copState = copperReached(c) ? COP_FIRST : COP_WAIT;
		break;
	case COP_SKIP:
		c->copSkip = SKIP_ASKED;
		c->copState = COP_FIRST;
		break;
	}
	return false;
}

// --- The blitter

// The slots of a word, by the channels in use (table 6-2): D's is for the word before
static const char* const sequences[16] = { "--", "-D", "C-", "C-D", "B--", "B-D", "BC-", "BC-D", "A-", "AD", "AC", "ACD", "AB-", "ABD", "ABC", "ABCD" };

static uint16_t minterms(uint8_t which, uint16_t x, uint16_t y, uint16_t z) {
	uint16_t r = 0;
	for (int i = 0; i < 8; i++) {
		if (which >> i & 1) {
			r |= (uint16_t) ((i & 4 ? x : ~x) & (i & 2 ? y : ~y) & (i & 1 ? z : ~z));
		}
	}
	return r;
}

static uint16_t barrel(uint16_t old, uint16_t now, unsigned shift, bool down) {
	return down ? (uint16_t) (((uint32_t) now << 16 | old) >> (16 - shift)) : (uint16_t) (((uint32_t) old << 16 | now) >> shift);
}

static void loadB(struct AmiBlitter* b, uint16_t data) {
	b->data[1] = data;
	b->holdB = barrel(b->oldB, data, b->con1 >> 12, b->con1 & 2);
	b->oldB = data;
}

// A copy that uses A, or only D, starts a clock sooner than others, and takes one more before its last word goes out
static bool blitEarly(const struct AmiBlitter* b) { return b->con0 & 0x800 || !(b->con0 & 0x600); }

static void blitStart(struct AmiChips* c, unsigned width, unsigned height) {
	struct AmiBlitter* const b = &c->blit;
	b->width = (uint16_t) width;
	b->height = (uint16_t) height;
	b->x = b->y = b->step = b->hasResult = b->ending = b->starved = 0;
	b->oldA = b->oldB = 0;
	b->busy = b->zero = 1;
	b->wait = b->con1 & 1 || !blitEarly(b) ? 2 : 1;
	b->dot = 0;
	b->fillCarry = b->con1 >> 2 & 1;
}

static uint16_t filled(struct AmiBlitter* b, uint16_t d) {
	uint16_t r = 0;
	for (int i = 0; i < 16; i++) {
		unsigned const bit = d >> i & 1;
		unsigned const out = b->con1 & 0x10 ? bit ^ b->fillCarry : bit | b->fillCarry;
		b->fillCarry ^= bit;
		r |= (uint16_t) (out << i);
	}
	return r;
}

static void blitMove(struct AmiBlitter* b, int channel, bool rowEnds) {
	int32_t const by = 2 + (rowEnds ? b->modulo[channel] : 0);
	b->pointer[channel] += (uint32_t) (b->con1 & 2 ? -by : by);
}

// The word's sources are in: works out D
static void blitWord(struct AmiBlitter* b) {
	uint16_t v = b->data[0];
	v &= b->x ? 0xFFFF : b->firstMask;
	v &= b->x + 1 == b->width ? b->lastMask : 0xFFFF;
	uint16_t const x = barrel(b->oldA, v, b->con0 >> 12, b->con1 & 2);
	b->oldA = v;
	uint16_t d = minterms((uint8_t) b->con0, x, b->holdB, b->data[2]);
	if (b->con1 & 0x18) {
		d = filled(b, d);
	}
	b->zero &= !d;
	if (b->con0 & 0x100) {
		b->result = d;
		b->resultAt = b->pointer[3];
		b->hasResult = 1;
		blitMove(b, 3, b->x + 1 == b->width);
	}
	if (++b->x == b->width) {
		b->x = 0;
		b->fillCarry = b->con1 >> 2 & 1;
		b->ending = ++b->y < b->height ? 0 : blitEarly(b) ? 1 : 2;
	}
}

static void lineStep(struct AmiBlitter* b) {
	uint16_t const con = b->con1;
	bool const minus = con & 0x40;
	int across = 0, down = 0;
	// The way it always goes, and the one it sometimes does
	*(con & 0x10 ? &across : &down) = con & 4 ? -1 : 1;
	if (!minus) {
		*(con & 0x10 ? &down : &across) = con & 8 ? -1 : 1;
	}
	unsigned const shift = b->con0 >> 12;
	if (across > 0 && shift == 15) {
		b->pointer[2] += 2;
	} else if (across < 0 && !shift) {
		b->pointer[2] -= 2;
	}
	b->con0 = (uint16_t) ((b->con0 & 0xFFF) | ((shift + (unsigned) across) & 15) << 12);
	if (down) {
		b->pointer[2] += (uint32_t) (int32_t) (down * b->modulo[2]);
		b->dot = 0;
	}
	// (Without A the sum isn't kept up, and the line goes on as it was)
	unsigned sign = con & 0x40;
	if (b->con0 & 0x800) {
		b->pointer[0] = (b->pointer[0] & 0xFFFF0000) | (uint16_t) (b->pointer[0] + (uint32_t) (int32_t) b->modulo[minus ? 1 : 0]);
		sign = b->pointer[0] & 0x8000 ? 0x40 : 0;
	}
	b->con1 = (uint16_t) ((con & 0x0FBF) | sign | ((con & 0xF000) - 0x1000));
}

// A dot takes two clocks a word, three with B, and lines are drawn with two words: C comes in in the first and D goes
// out in the second. No slot is taken for a channel that's off, D goes with C, and A never needs one. As in a copy, a
// clock that needs no slot still waits for one the DMA has left. (The slots, and lines of other widths, are as long as
// an A500's pictures have them.) What B fetches takes the pattern's place
static bool lineSlot(struct Ami* a, struct AmiBlitter* b, bool taken) {
	if (taken) {
		return false;
	}
	bool const useB = b->con0 & 0x400, useC = b->con0 & 0x200;
	const char* const sequence = b->x ? useB ? "BD-" : "D-" : useB ? "BC-" : "C-";
	char const slot = sequence[b->step];
	bool used = false;
	if (slot == 'B') {
		used = true;
		loadB(b, fetch(a, b->pointer[1]));
		b->pointer[1] += b->x + 1 == b->width ? (uint32_t) (int32_t) b->modulo[1] : 0;
	} else if (slot == 'C') {
		used = useC;
		b->data[2] = useC ? fetch(a, b->pointer[2]) : b->data[2];
		uint16_t const x = (uint16_t) ((b->data[0] & b->firstMask) >> (b->con0 >> 12));
		uint16_t const y = b->data[1] >> (b->con1 >> 12) & 1 ? 0xFFFF : 0;
		b->result = minterms((uint8_t) b->con0, x, y, b->data[2]);
		b->zero &= !b->result;
	} else if (slot == 'D') {
		used = useC;
		// (With one dot a row the others aren't written, but still count as not zero)
		if (useC && !(b->con1 & 2 && b->dot)) {
			store(a, b->y ? b->pointer[2] : b->pointer[3], b->result);
		}
	}
	if (!sequence[++b->step]) {
		b->step = 0;
		if (++b->x == b->width) {
			b->x = 0;
			b->dot = 1;
			lineStep(b);
			b->pointer[3] = b->pointer[2];
			b->busy = ++b->y < b->height;
		}
	}
	return used;
}

static void blitStore(struct Ami* a) {
	const struct AmiBlitter* const b = &a->m.chips.blit;
	if (!ecs(a) || !(b->con1 & 0x80)) {   // (the ECS's can do without)
		store(a, b->resultAt, b->result);
	}
}

static bool blitSlot(struct Ami* a, bool taken) {
	struct AmiChips* const c = &a->m.chips;
	struct AmiBlitter* const b = &c->blit;
	if (b->told && !--b->told) {
		raise(a, INT_BLIT);
	}
	if (!b->busy || !dma(c, DMA_BLIT)) {
		return false;
	}
	if (b->wait) {
		b->wait -= !taken;
		return false;
	}
	bool used = false;
	if (b->con1 & 1) {
		used = lineSlot(a, b, taken);
	} else if (b->ending) {
		// The last word's way out
		if (b->ending == 1) {
			b->ending = 2;
		} else if (!b->hasResult) {
			b->busy = 0;
		} else if (!taken) {
			blitStore(a);
			b->busy = b->hasResult = 0;
			used = true;
		}
	} else {
		unsigned const use = b->con0 >> 8 & 15;
		const char* const sequence = sequences[use];
		// (Filling takes a clock more where C leaves none for it)
		bool const more = b->con1 & 0x18 && (use & 3) == 1;
		char const slot = sequence[b->step] ? sequence[b->step] : '-';
		if (taken) {
			return false;   // (even a clock that needs no slot waits for one the DMA has left)
		}
		if (slot != '-' && !(slot == 'D' && !b->hasResult)) {
			used = true;
			if (slot == 'D') {
				blitStore(a);
				b->hasResult = 0;
			} else {
				int const n = slot - 'A';
				uint16_t const data = fetch(a, b->pointer[n]);
				blitMove(b, n, b->x + 1 == b->width);
				if (n == 1) {
					loadB(b, data);
				} else {
					b->data[n] = data;
				}
			}
		}
		b->step++;
		if (b->step >= strlen(sequence) + more) {
			b->step = 0;
			blitWord(b);
		}
	}
	if (!b->busy) {
		b->told = 2;
	}
	return used;
}

// --- A colour clock

// When the CIAs' event counters go up: a line's, and a field's whose sync ends with a line's or half a line on
enum { TOD_LINE = 82, TOD_WHOLE = TOD_LINE - 17, TOD_HALF = TOD_LINE + 97 };

static void lineStart(struct Ami* a) {
	struct AmiChips* const c = &a->m.chips;
	denise(a);
	uint32_t const drawn = c->drawTo;
	c->h = c->drawTo = 0;
	c->drawn = 0;
	if (++c->v >= c->fieldLines + 256u) {
		c->v = 0;
		c->longField = c->con0 & 4 ? !c->longField : c->longField;
		c->fieldLines = (uint8_t) ((chipsSixty(a) ? AMI_LINES_NTSC : AMI_LINES_PAL) - 256 - !c->longField);
		copperJump(c, 0);
		raise(a, INT_VBLANK);
	}
	if (behind.on) {
		tellAt(drawn, TELL_LINE, c->longField, c->v);
		if (c->v % TELL_LINES == 0) {
			behindGive();
		}
	}
	ideLine(a);
	ciasNext(a);
	levels(a, a->m.chips.clock);
	for (int i = 0; i < 4; i++) {
		c->drive[i].speed += c->drive[i].motor && c->drive[i].speed < SPIN_UP ? AMI_LINE_CLOCKS : 0;
	}
}

// The CIAs count the ends of the sync pulses, some time after them: CIA B the lines', CIA A the fields'. vAmigaTS's
// todcntA1, todcntB1 and toddelay1 to 3 show it for a long PAL field. The others follow from how long the pulse is, two
// lines and a half or NTSC's three, and from a short field's starting half a line sooner
static void eventCount(struct Ami* a, uint16_t h) {
	const struct AmiChips* const c = &a->m.chips;
	int const n = h == TOD_LINE;
	bool const sixty = chipsSixty(a);
	if (!n) {
		bool const half = c->longField != sixty;
		if (c->v != (sixty && c->longField ? 6 : 5) || h != (half ? TOD_HALF : TOD_WHOLE)) {
			return;
		}
	}
	ciasRun(a);
	ciaTod(&a->m.cia[n]);
	ciasNext(a);
	levels(a, c->clock);
}

// The display window's lines are compared all the time, so they matter as a line starts and when they're written. Like
// the rest of the DMA, this sees the beam two clocks sooner
static void windowLines(struct AmiChips* c) {
	uint32_t const v = lineAhead(c);
	// (A field starts with it closed, but it may open on its first line: vAmigaTS's diwv3)
	c->windowOpen = c->windowOpen && v;
	if (v == (uint32_t) (c->windowStart >> 8 | (c->windowHigh & 7) << 8)) {
		c->windowOpen = 1;
	}
	if (v == (uint32_t) (c->windowStop >> 8 | (c->windowHigh & 0x700))) {
		c->windowOpen = 0;
	}
}

// The slots with an owner: whether it took this one
static inline bool dmaSlot(struct Ami* a, uint16_t h) {
	struct AmiChips* const c = &a->m.chips;
	bool const low = h & 1 && h < 0x35;
	bool taken = false;
	if (low) {
		if (h <= 0x0B) {
			taken = h <= 5 || diskSlot(a);   // refresh, whose first is at the end of the line before
		} else if (h >= 0x0D && h <= 0x13) {
			int const n = (h - 0x0D) >> 1;
			struct AmiSound* const s = &c->sound[n];
			if (s->request && dma(c, 0)) {
				s->request = 0;
				uint16_t const data = fetch(a, s->pointer);
				s->pointer += 2;
				soundChange(a);
				soundData(a, n, data);
				taken = true;
			}
		}
	}
	taken |= planeSlot(a, h);
	return !taken && low && h >= 0x15 ? spriteSlot(a, h) : taken;
}

// True when the CPU, wanting the bus, got it
static bool clockRun(struct Ami* a, bool cpu) {
	struct AmiChips* const c = &a->m.chips;
	if (c->clock >= c->ciaCheck) {
		ciasRun(a);
	}
	c->drawTo = c->h + 1;
	uint16_t const h = c->h;
	if (h == AMI_LINE_CLOCKS - LINE_AHEAD) {
		windowLines(c);
		for (int i = 0; i < 8; i++) {
			spriteLines(c, &c->sprite[i]);
		}
	}
	bool taken = dmaSlot(a, h);
	if (h == 0xE1 || (!(h & 1) && h != 0xE2)) {
		taken |= copperSlot(a, taken);
	}
	taken |= h == 0xE2;
	// The blitter lets the CPU by when it has waited for three clocks, unless it's told to be nasty
	struct AmiBlitter* const b = &c->blit;
	bool const yields = cpu && !(c->dmacon & DMA_NASTY) && b->starved >= 3 && !taken;
	bool const blit = blitSlot(a, taken || yields);
	b->starved = !cpu || yields ? 0 : (uint8_t) (b->starved + (blit && b->starved < 3));
	bool const granted = cpu && !taken && !blit;
	if (c->clock >= c->soundCheck) {
		soundRun(a, c->clock + 1);
	}
	if (c->clock >= c->turnCheck) {
		disksTurn(a, c->clock + 1);
	}
	c->clock++;
	if (++c->h == AMI_LINE_CLOCKS) {
		lineStart(a);
	} else if (c->h == TOD_LINE || c->h == TOD_WHOLE || c->h == TOD_HALF) {
		eventCount(a, c->h);
	}
	return granted;
}

// How many colour clocks from this one the copper does nothing in, at most those that are left of the line
static uint32_t copperIdle(const struct AmiChips* c) {
	uint32_t const line = AMI_LINE_CLOCKS - c->h;
	if (c->copState == COP_OFF) {
		return line;
	}
	if (c->copState != COP_WAIT) {
		return 0;
	}
	if (!dma(c, DMA_COPPER) || (c->blit.busy && !(c->copWord[1] & 0x8000))) {
		return line;
	}
	uint16_t const mask = c->copWord[1] | 0x8000, now = beam(c, c->h) & mask, wait = c->copWord[0] & mask;
	if (now >> 8 != wait >> 8) {
		return now >> 8 < wait >> 8 ? line : 0;
	}
	if ((mask & 0xFE) != 0xFE || (now & 0xFE) >= (wait & 0xFE)) {
		return 0;
	}
	uint32_t const until = (wait & 0xFEu) - (now & 0xFEu);
	return until < line ? until : line;
}

// How many from this one only the slots with an owner and the blitter do anything in
static uint32_t clocksPlain(const struct Ami* a) {
	const struct AmiChips* const c = &a->m.chips;
	uint32_t const h = c->h;
	if (h >= 0xD8) {
		return 0;
	}
	uint32_t const stop = h < TOD_WHOLE ? TOD_WHOLE - 1 : h < TOD_LINE ? TOD_LINE - 1 : h < TOD_HALF ? TOD_HALF - 1 : 0xD8;
	uint32_t const copper = copperIdle(c), most = copper < stop - h ? copper : stop - h;
	uint64_t next = c->ciaCheck < c->soundCheck ? c->ciaCheck : c->soundCheck;
	next = c->turnCheck < next ? c->turnCheck : next;
	return next <= c->clock ? 0 : next - c->clock < most ? (uint32_t) (next - c->clock) : most;
}

// The bitplanes' slots from one of a line on, worked out once and good for the next lines too, as long as the registers
// and the state they start from are the same. It's worked out again after a state is loaded, so it isn't in one
enum { PLAN_FROM = 0x35, PLAN_TO = 0xD8 };
static struct {
	const struct Ami* ami;
	uint16_t start, stop, con0, fmode;
	uint8_t open, on, from, model;
	uint8_t slot[PLAN_TO + 1], next[PLAN_TO + 1];   // next: the first from here on with a plane
	struct PlaneState state[PLAN_TO + 1];           // before each
} plan;

static bool planSame(const struct Ami* a) {
	const struct AmiChips* const c = &a->m.chips;
	const struct PlaneState* const f = &plan.state[c->h];
	return plan.ami == a && plan.model == a->model && c->h >= plan.from && plan.start == c->fetchStart && plan.stop == c->fetchStop && plan.con0 == c->con0 && plan.fmode == c->lisa.fmode &&
		plan.open == c->windowOpen && plan.on == dma(c, DMA_PLANES) && f->fetching == c->fetching && f->last == c->fetchLast && f->at == c->fetchAt;
}

static void planMake(const struct Ami* a) {
	const struct AmiChips* const c = &a->m.chips;
	plan.ami = a, plan.model = (uint8_t) a->model;
	plan.start = c->fetchStart, plan.stop = c->fetchStop, plan.con0 = c->con0, plan.fmode = c->lisa.fmode;
	plan.open = c->windowOpen, plan.on = dma(c, DMA_PLANES), plan.from = (uint8_t) c->h;
	struct PlaneState f = { c->fetching, c->fetchLast, c->fetchAt };
	for (uint32_t h = c->h; h < PLAN_TO; h++) {
		plan.state[h] = f;
		plan.slot[h] = (uint8_t) planeStep(a, &f, h);
	}
	plan.state[PLAN_TO] = f;
	plan.slot[PLAN_TO] = 0;
	plan.next[PLAN_TO] = PLAN_TO;
	for (uint32_t h = PLAN_TO; h-- > c->h; ) {
		plan.next[h] = plan.slot[h] ? (uint8_t) h : plan.next[h + 1];
	}
}

// Whether the clocks from this one on only have the bitplanes' slots, for plainTo's sake
static bool clocksPlanned(struct Ami* a) {
	const struct AmiChips* const c = &a->m.chips;
	if (c->clock < a->plainTo) {
		return true;
	}
	if (c->h < PLAN_FROM || c->h >= PLAN_TO || c->blit.busy || c->blit.told) {
		return false;
	}
	uint32_t const n = clocksPlain(a);
	if (!n) {
		return false;
	}
	if (!planSame(a)) {
		planMake(a);
	}
	a->plainTo = c->clock + n;
	return true;
}

// To a place in the line, by the plan
static void planRun(struct Ami* a, uint32_t end) {
	struct AmiChips* const c = &a->m.chips;
	uint64_t const line = c->clock - c->h;
	for (uint32_t h = plan.next[c->h]; h < end; h = plan.next[h + 1]) {
		c->h = (uint16_t) h;
		c->clock = line + h;
		c->drawTo = (uint16_t) (h + 1);
		planeFetch(a, plan.slot[h]);
	}
	c->h = c->drawTo = (uint16_t) end;
	c->clock = line + end;
	c->fetching = plan.state[end].fetching, c->fetchLast = plan.state[end].last, c->fetchAt = plan.state[end].at;
}

// And the others, with the blitter and the slots of the other owners
static void clocksRun(struct Ami* a, uint32_t n) {
	struct AmiChips* const c = &a->m.chips;
	struct AmiBlitter* const b = &c->blit;
	b->starved = 0;
	while (n--) {
		uint16_t const h = c->h;
		c->drawTo = h + 1;
		bool const taken = dmaSlot(a, h), busy = b->busy;
		if (busy || b->told) {
			blitSlot(a, taken);
		}
		c->h++;
		c->clock++;
		// (The copper may have been waiting for it)
		if (busy && !b->busy) {
			return;
		}
	}
}

void chipsRun(struct Ami* a, uint64_t clock) {
	struct AmiChips* const c = &a->m.chips;
	while (c->clock < clock) {
		uint64_t const left = clock - c->clock;
		if (clocksPlanned(a)) {
			uint64_t const n = a->plainTo - c->clock;
			planRun(a, c->h + (uint32_t) (left < n ? left : n));
			c->blit.starved = 0;
			continue;
		}
		uint32_t const n = left > 2 ? clocksPlain(a) : 0;
		if (n) {
			uint32_t const plans = c->h < PLAN_FROM && !c->blit.busy && !c->blit.told ? (uint32_t) PLAN_FROM - c->h : n, most = plans < n ? plans : n;
			clocksRun(a, left < most ? (uint32_t) left : most);
		} else {
			clockRun(a, false);
		}
	}
}

// The first colour clock that may ask for an interrupt, as long as the CPU only uses memory until then
uint64_t chipsQuiet(const struct Ami* a) {
	const struct AmiChips* const c = &a->m.chips;
	const struct AmiBlitter* const b = &c->blit;
	if (b->told || (c->diskOn && (c->diskLength & 0x3FFF) <= 3) || c->sound[0].request || c->sound[1].request || c->sound[2].request || c->sound[3].request) {
		return c->clock;
	}
	// (The clocks at the lines' start, the CIAs' counts of them and the copper; the blitter has two or more a word)
	uint32_t const h = c->h, count = c->v < 8 && h < TOD_WHOLE ? TOD_WHOLE : h < TOD_LINE ? TOD_LINE : c->v < 8 && h < TOD_HALF ? TOD_HALF : AMI_LINE_CLOCKS;
	uint32_t n = copperIdle(c);
	n = count - 1 - h < n ? count - 1 - h : n;
	if (b->busy) {
		uint32_t const rows = b->height > b->y ? (uint32_t) (b->height - b->y) : 0, words = b->con1 & 1 ? rows : rows * b->width - b->x;
		n = b->ending || words < 2 || !rows ? 0 : words - 1 < n ? words - 1 : n;
	}
	uint64_t next = c->ciaCheck < c->soundCheck ? c->ciaCheck : c->soundCheck;
	next = c->turnCheck < next ? c->turnCheck : next;
	return next < c->clock ? c->clock : next < c->clock + n ? next : c->clock + n;
}

void chipsGrant(struct Ami* a, uint64_t clock) {
	struct AmiChips* const c = &a->m.chips;
	chipsRun(a, clock);
	for (;;) {
		if (clocksPlanned(a)) {
			// The first slot the bitplanes leave
			uint32_t const end = c->h + (uint32_t) (a->plainTo - c->clock);
			uint32_t h = c->h;
			while (h < end && plan.slot[h]) {
				h++;
			}
			planRun(a, h < end ? h + 1 : h);
			if (h < end) {
				return;
			}
		} else if (clockRun(a, true)) {
			return;
		}
	}
}

// --- The registers

static uint16_t setClear(uint16_t was, uint16_t data, uint16_t mask) {
	return data & 0x8000 ? was | (data & mask) : was & (uint16_t) ~(data & mask);
}

static void setHigh(uint32_t* p, uint16_t data) { *p = (*p & 0xFFFF) | (uint32_t) (data & 31) << 16; }
static void setLow(uint32_t* p, uint16_t data) { *p = (*p & 0xFFFF0000) | (data & 0xFFFE); }
static void setHalf(uint32_t* p, uint32_t reg, uint16_t data) {
	if (reg & 2) {
		setLow(p, data);
	} else {
		setHigh(p, data);
	}
}

// A CD32 pad sends its buttons one by one on the second button's pin while the third's is driven low, the next for
// each clock on the first's: blue, red, yellow, green, the two at its shoulders and play, then a 1 and zeros after it,
// by which it's known
static bool padSends(const struct Ami* a, int port) {
	return a->input.pads && (a->m.chips.potgo >> 4 * port & 0x300) == 0x200;
}
static bool padLow(const struct Ami* a, int port) {
	uint8_t const l = a->input.lines[port], at = a->m.chips.padAt[port];
	unsigned const held = (l & AMI_SECOND ? 1u : 0) | (l & AMI_FIRE ? 2u : 0) | (a->input.pad[port] & 31u) << 2;
	return at < 7 ? held >> at & 1 : at > 7;
}

// A joystick's switches are on the wires the mouse turns its counters with, whose low two bits show them
static uint16_t portCount(const struct Ami* a, int port) {
	const struct AmiChips* const c = &a->m.chips;
	if (!port && !c->stick) {
		return c->mouse[0];
	}
	uint8_t const l = a->input.lines[port];
	unsigned const x = (l & AMI_RIGHT ? 3u : 0) ^ (l & AMI_DOWN ? 1u : 0), y = (l & AMI_LEFT ? 3u : 0) ^ (l & AMI_UP ? 1u : 0);
	return (uint16_t) ((c->mouse[port] & 0xFCFC) | y << 8 | x);
}

static int within(int v, int most) { return v < -most ? -most : v > most ? most : v; }

void chipsInput(struct Ami* a) {
	struct AmiChips* const c = &a->m.chips;
	const struct AmiInput* const in = &a->input;
	if (in->port != AMI_PORT_AUTO) {
		c->stick = in->port == AMI_PORT_JOYSTICK;
	} else if (in->mouseX || in->mouseY) {
		c->stick = 0;
	} else if (in->lines[0] & 15) {
		c->stick = 1;
	}
	// (More than 127 between two looks reads as a move the other way)
	c->mouse[0] = (uint16_t) ((((c->mouse[0] >> 8) + within(in->mouseY, 100)) & 0xFF) << 8 | ((c->mouse[0] + within(in->mouseX, 100)) & 0xFF));
	keyboardFrame(a);
}

uint16_t chipsRead(struct Ami* a, uint32_t reg) {
	a->plainTo = 0;
	struct AmiChips* const c = &a->m.chips;
	if (reg >= 0x180 && reg < 0x1C0 && aga(a) && c->lisa.reads & 0x100) {
		uint32_t const color = c->lisa.color[(c->lisa.bank >> 13) * 32u + ((reg - 0x180) >> 1)] >> (c->lisa.bank & 0x200 ? 0 : 4);
		return (uint16_t) ((color >> 8 & 0xF00) | (color >> 4 & 0xF0) | (color & 15));
	}
	switch (reg) {
	case 0x002: return (uint16_t) ((c->dmacon & 0x7FF) | c->blit.busy << 14 | c->blit.zero << 13);
	case 0x004: return (uint16_t) (c->longField << 15 | (a->ntsc ? 0x1000 : 0) | (aga(a) ? 0x2300 : ecs(a) ? 0x2000 : 0) | beamRead(c) >> 16);
	case 0x006: return (uint16_t) beamRead(c);
	case 0x00A: return portCount(a, 0);
	case 0x00C: return portCount(a, 1);
	case 0x00E: {
		if (behind.on && ++behind.reads < TELL_READS) {
			struct AmiChips* const d = &behind.copy.m.chips;
			tell(c, TELL_DRAW, 0, 0);
			behindWait(0);
			uint16_t const v = d->clxdat;
			d->clxdat = 0;
			return v | 0x8000;
		}
		behindEnd(a);   // (a program that looks all the time waits less without it)
		denise(a);
		uint16_t const v = c->clxdat;
		c->clxdat = 0;
		return v | 0x8000;
	}
	case 0x010: return c->adkcon;
	case 0x012: case 0x014: return 0;
	case 0x016: {   // a pin that isn't driven is pulled up, and a button pulls it down
		uint16_t pins = (uint16_t) ((c->potgo | ~c->potgo >> 1) & 0x5500);
		for (int i = 0; i < 2; i++) {
			bool const second = padSends(a, i) ? padLow(a, i) : a->input.lines[i] & AMI_SECOND;
			pins &= (uint16_t) ~((second ? 0x400 : 0) << 4 * i | (a->input.lines[i] & AMI_THIRD ? 0x100 : 0) << 4 * i);
		}
		return pins;
	}
	case 0x018: soundChange(a); return (uint16_t) (0x0800 | (c->intreq & INT_RBF) << 3 | (c->serialFull ? 0 : 0x2000) | (c->serialFull || c->serialLeft ? 0 : 0x1000));
	case 0x01A: {
		uint16_t const v = (uint16_t) (c->diskByte | (c->diskOn && dma(c, DMA_DISK) ? 0x4000 : 0) | (c->diskLength & 0x4000) >> 1 |
			(c->diskShift == c->diskSync) << 12);
		c->diskByte &= 0xFF;
		return v;
	}
	case 0x01C: return c->intena;
	case 0x01E: return c->intreq;
	case 0x07C:   // (the ECS's Denise only has the low half; the high one is what's on the bus)
		if (ecs(a)) {
			// (Lisa's has zeros there on an A1200, by which Kickstart knows how wide the memory is: vAmigaTS's deniseid)
			return aga(a) ? 0x00F8 : (uint16_t) ((a->m.busDma ? a->m.bus & 0xFF00 : 0xFF00) | 0xFC);
		}
		break;
	}
	// One that's only for writing is written, with the word left on the chip bus: many programs start a copper list by
	// reading its strobe. The 68000 reads that word when DMA left it, and nothing when it was its own
	// (vAmigaTS's CPU/Timing, NOT1w and ADD1l)
	uint16_t const left = a->m.busDma ? a->m.bus : 0xFFFF;
	writeRegister(a, reg, a->m.bus, c->clock - 1);
	return left;
}

static void writeRegister(struct Ami* a, uint32_t reg, uint16_t data, uint64_t slot) {
	struct AmiChips* const c = &a->m.chips;
	struct AmiBlitter* const b = &c->blit;
	if (reg >= 0x180) {
		if (reg < 0x1C0) {
			unsigned const n = (reg - 0x180) >> 1;
			if (aga(a) && c->lisa.reads & 0x100) {
				return;   // (they're for reading then: see chipsRead)
			}
			if (aga(a)) {
				// (A bank of 32 at a time. The high four bits of each of a colour's parts are written to the low ones too)
				uint32_t* const wide = &c->lisa.color[(c->lisa.bank >> 13) * 32u + n];
				uint32_t const parts = (uint32_t) (data & 0xF00) << 8 | (uint32_t) (data & 0xF0) << 4 | (data & 15u);
				denise(a);
				*wide = c->lisa.bank & 0x200 ? (*wide & 0xF0F0F0) | parts : parts * 0x11;
				tell(c, TELL_WIDE, (unsigned) (wide - c->lisa.color), *wide);
			}
			if (c->color[n] != (data & 0xFFF)) {
				denise(a);
				c->color[n] = data & 0xFFF;
				if (behind.on) {
					tell(c, TELL_COLOR, n, c->color[n]);
				} else {
					paletteSet(a, n);
				}
			}
		} else if (reg == 0x1DC && ecs(a)) {
			// (Only the number of lines, from this field on. Its programmable timings aren't done)
			denise(a);
			c->beamcon = data;
			tell(c, TELL_FIELD, 0, data);
			c->fieldLines = (uint8_t) ((chipsSixty(a) ? AMI_LINES_NTSC : AMI_LINES_PAL) - 256 - !c->longField);
		} else if (reg == 0x1FC && aga(a)) {
			denise(a);
			c->lisa.fmode = data;
			tell(c, TELL_FMODE, 0, data);
		} else if (reg == 0x1E4 && ecs(a)) {
			deniseLate(a, reg, data);
			c->windowHigh = data;
			windowLines(c);
		}
		return;
	}
	if (reg >= 0x140) {
		struct AmiSprite* const s = &c->sprite[(reg - 0x140) >> 3];
		if ((reg >> 1 & 3) == 1) {
			s->before = s->ctl, s->written = c->clock;
		}
		spriteWrite(a, s, reg >> 1 & 3, data);
		return;
	}
	if (reg >= 0x120) {
		setHalf(&c->sprite[(reg - 0x120) >> 2].pointer, reg, data);
		return;
	}
	if (reg >= 0x110 && aga(a)) {
		c->lisa.planes[(reg - 0x110) >> 1 & 7] = data * UINT64_C(0x0001000100010001);
	}
	if (reg >= 0x110) {
		if (reg < 0x11C) {
			c->planes[(reg - 0x110) >> 1] = data;
		}
		if (reg == 0x110) {
			planesFetched(a);
		}
		return;
	}
	if (reg >= 0x0E0 && reg < (aga(a) ? 0x100u : 0x0F8u)) {
		setHalf(&c->planePointer[(reg - 0x0E0) >> 2], reg, data);
		return;
	}
	if (reg >= 0x0A0 && reg < 0x0E0) {
		int const n = (int) (reg - 0x0A0) >> 4;
		struct AmiSound* const s = &c->sound[n];
		soundChange(a);
		switch (reg & 14) {
		case 0: setHigh(&s->start, data); break;
		case 2: setLow(&s->start, data); break;
		case 4: s->length = data; break;
		case 6: s->period = data; break;
		case 8: s->volume = data & 0x40 ? 64 : data & 0x3F; break;
		case 10: soundData(a, n, data); break;
		}
		return;
	}
	if (reg >= 0x048 && reg < 0x058) {
		static const uint8_t channel[] = { 2, 1, 0, 3 };
		setHalf(&b->pointer[channel[(reg - 0x048) >> 2]], reg, data);
		return;
	}
	switch (reg) {
	case 0x020: case 0x022: setHalf(&c->diskPointer, reg, data); break;
	case 0x024: diskLength(a, data); break;
	case 0x02A:
		denise(a);
		c->longField = data >> 15;
		c->fieldLines = (uint8_t) ((chipsSixty(a) ? AMI_LINES_NTSC : AMI_LINES_PAL) - 256 - !c->longField);   // this field's too
		c->v = (uint16_t) ((c->v & 0xFF) | (data & 1) << 8);
		tell(c, TELL_BEAM, c->longField, c->v);
		break;
	case 0x02E: c->copDanger = data >> 1 & 1; break;
	case 0x030: soundChange(a); c->serdat = data; c->serialFull = 1; c->serialWait = 1; break;
	case 0x032: c->serper = data; break;
	case 0x034:
		c->potgo = data;
		for (int i = 0; i < 2; i++) {
			c->padAt[i] = padSends(a, i) ? c->padAt[i] : 0;
		}
		break;
	case 0x036: c->mouse[0] = c->mouse[1] = (uint16_t) ((c->mouse[0] & 0x0303) | (data & 0xFCFC)); break;
	case 0x040: b->con0 = data; break;
	case 0x042: b->con1 = data; break;
	case 0x044: b->firstMask = data; break;
	case 0x046: b->lastMask = data; break;
	case 0x058: blitStart(c, data & 63 ? data & 63 : 64, data >> 6 ? data >> 6 : 1024); break;
	case 0x05A: b->con0 = ecs(a) ? (uint16_t) ((b->con0 & 0xFF00) | (data & 0xFF)) : b->con0; break;
	case 0x05C: b->lines = data & 0x7FFF; break;
	case 0x05E:
		if (ecs(a)) {
			blitStart(c, data & 0x7FF ? data & 0x7FF : 0x800, b->lines ? b->lines : 0x8000);
		}
		break;
	case 0x060: b->modulo[2] = (int16_t) (data & 0xFFFE); break;
	case 0x062: b->modulo[1] = (int16_t) (data & 0xFFFE); break;
	case 0x064: b->modulo[0] = (int16_t) (data & 0xFFFE); break;
	case 0x066: b->modulo[3] = (int16_t) (data & 0xFFFE); break;
	case 0x070: b->data[2] = data; break;
	case 0x072: loadB(b, data); break;
	case 0x074: b->data[0] = data; break;
	case 0x07E: c->diskSync = data; break;
	case 0x080: case 0x082: setHalf(&c->copStart[0], reg, data); break;
	case 0x084: case 0x086: setHalf(&c->copStart[1], reg, data); break;
	case 0x088: copperJump(c, 0); break;
	case 0x08A: copperJump(c, 1); break;
	case 0x08E: case 0x090:
		deniseLate(a, reg, data);
		// (Each edge goes back to what it is without the ECS's register, and leaves the other: vAmigaTS's diwswitch1)
		if (reg == 0x08E) {
			c->windowStart = data;
			c->windowHigh &= 0x700;
		} else {
			c->windowStop = data;
			c->windowHigh = (uint16_t) ((c->windowHigh & 7) | (~data >> 7 & 0x100));
		}
		windowLines(c);
		break;
	case 0x092: c->fetchStart = data & 0xFC; break;
	case 0x094: c->fetchStop = data & 0xFC; break;
	case 0x096: soundChange(a); c->dmacon = setClear(c->dmacon, data, 0x7FF); break;
	case 0x098: case 0x102: deniseLate(a, reg, data); break;
	case 0x104:
		c->lisa.reads = data;
		deniseLate(a, reg, ecs(a) ? data : data & 0x7F);
		break;
	case 0x09A: c->intena = setClear(c->intena, data, 0x7FFF); levels(a, slot); break;
	case 0x09C: c->intreq = setClear(c->intreq, data, 0x3FFF); levels(a, slot); break;
	case 0x09E: c->adkcon = setClear(c->adkcon, data, 0x7FFF); break;
	case 0x100:
		data &= ecs(a) ? 0xFFFF : 0xFF0E;   // (super-high resolution and what turns on con3 are the ECS's)
		deniseLate(a, reg, data);
		if ((c->con0 ^ data) & 4) {
			tell(c, TELL_CON0, 0, data);
		}
		c->con0 = data;
		break;
	case 0x106:
		if (ecs(a)) {
			c->lisa.bank = data;
			deniseLate(a, reg, data);
		}
		break;
	case 0x10C: case 0x10E:
		if (aga(a)) {
			deniseLate(a, reg, data);
		}
		break;
	case 0x108: c->planeModulo[0] = (int16_t) (data & 0xFFFE); break;
	case 0x10A: c->planeModulo[1] = (int16_t) (data & 0xFFFE); break;
	}
}

// (the 68000's, whose slot has gone by)
void chipsWrite(struct Ami* a, uint32_t reg, uint16_t data) {
	a->plainTo = 0;
	writeRegister(a, reg, data, a->m.chips.clock - 1);
}

// --- The CIAs' registers and pins

// The board joins the second CIA's serial pins to its own port A: SP to PA0 (the printer's BUSY), CNT to PA1 (POUT)
static void serialPins(struct Ami* a) {
	struct Cia* const c = &a->m.cia[1];
	bool const output = c->cra & 0x40;
	bool const cnt = (!(c->ddra & 2) || c->pra & 2) && (!output || c->cntOut);
	bool const sp = (!(c->ddra & 1) || c->pra & 1) && (!output || c->spOut);
	c->inA = (uint8_t) (0xFC | cnt << 1 | sp);
	ciaSp(c, sp);
	if (cnt != c->cnt) {
		ciaCnt(c, cnt);
	}
}

uint8_t ciasRead(struct Ami* a, int which, unsigned reg) {
	a->plainTo = 0;
	ciasRun(a);
	struct Cia* const c = &a->m.cia[which];
	if (!which) {
		c->inA = (uint8_t) ((0xC3 | driveLines(a)) & ~((a->input.lines[0] & AMI_FIRE ? 0x40 : 0) | (a->input.lines[1] & AMI_FIRE ? 0x80 : 0)));
	} else {
		serialPins(a);
	}
	uint8_t const v = ciaRead(c, reg);
	ciasNext(a);
	levels(a, a->m.chips.clock);
	return v;
}

void ciasWrite(struct Ami* a, int which, unsigned reg, uint8_t data) {
	a->plainTo = 0;
	ciasRun(a);
	struct Cia* const c = &a->m.cia[which];
	uint8_t const was = ciaPortB(c), wasA = ciaPortA(c);
	if (!which && a->m.akiko.playing) {
		chipsSound(a);
	}
	ciaWrite(c, reg, data);
	if (!which) {
		uint8_t const now = ciaPortA(c);
		a->m.akiko.uncovered |= !(now & 1);
		for (int i = 0; i < 2; i++) {
			// (Nothing here tells which edge it goes on)
			a->m.chips.padAt[i] += padSends(a, i) && wasA & ~now & 0x40 << i && a->m.chips.padAt[i] < 8;
		}
	}
	if (which && ciaPortB(c) != was) {
		drivePort(a, was, ciaPortB(c));
	}
	if (!which) {
		keyboardLine(a);
	} else {
		serialPins(a);
	}
	ciasNext(a);
	levels(a, a->m.chips.clock);
}

// --- Power

void chipsSound(struct Ami* a) { soundChange(a); }
void chipsLevels(struct Ami* a) { levels(a, a->m.chips.clock); }

void chipsFinish(struct Ami* a) {
	behindEnd(a);
	denise(a);
	soundRun(a, a->m.chips.clock);
	disksTurn(a, a->m.chips.clock);
}

void chipsReset(struct Ami* a) {
	struct AmiChips* const c = &a->m.chips;
	behindEnd(a);
	denise(a);
	soundChange(a);
	c->dmacon = c->intena = c->intreq = c->adkcon = 0;
	c->con0 = c->mode = 0;
	c->lates = 0;
	memset(c->late, 0, sizeof(c->late));
	c->con3 = c->lisa.bank = aga(a) ? 0x0C00 : 0;
	c->lisa.con4 = 0x0011;
	c->lisa.clxcon2 = c->lisa.fmode = c->lisa.reads = 0;
	c->copState = COP_OFF;
	c->blit.busy = 0;
	c->diskOn = 0;
	ciasRun(a);
	akikoReset(a);
	cdtvReset(a);
	ciaReset(&a->m.cia[0]);
	ciaReset(&a->m.cia[1]);
	// (The A500's late carry passes 0 at line 4,096, where the system leaves an alarm. A game made to start on the
	// A1200, which never clears that, couldn't run if its chips did the same)
	a->m.cia[0].carryAtOnce = a->m.cia[1].carryAtOnce = aga(a);
	for (int i = 0; i < 4; i++) {
		c->drive[i].motor = 0;
	}
	diskSeek(a, false);
	ciasNext(a);
	levels(a, a->m.chips.clock);
}

void chipsPower(struct Ami* a) {
	struct AmiChips* const c = &a->m.chips;
	memset(c, 0, sizeof(*c));
	deniseStart(a);
	c->beamcon = a->ntsc ? 0 : 0x20;
	c->windowHigh = c->windowCloses = 0x100;
	c->longField = 1;
	c->fieldLines = (uint8_t) ((chipsSixty(a) ? AMI_LINES_NTSC : AMI_LINES_PAL) - 256);
	c->diskAt.random = 1;
	c->diskSync = 0x4489;
	c->writeCell = 7;
	ciaPower(&a->m.cia[0], CIA_8520);
	ciaPower(&a->m.cia[1], CIA_8520);
	keyboardPower(a);
	chipsReset(a);
}

void chipsLoaded(struct Ami* a) {
	struct AmiChips* const c = &a->m.chips;
	a->m.irq &= 7;
	a->m.irqWaiting = a->m.irqWaiting <= AMI_IRQ_MOST ? a->m.irqWaiting : 0;
	for (int i = 0; i < AMI_IRQ_MOST; i++) {
		a->m.irqLevel[i] &= 7;
	}
	c->h %= AMI_LINE_CLOCKS;
	c->v &= 511;
	c->longField &= 1;
	c->padAt[0] = c->padAt[0] > 8 ? 8 : c->padAt[0];
	c->padAt[1] = c->padAt[1] > 8 ? 8 : c->padAt[1];
	c->fieldLines = (uint8_t) ((chipsSixty(a) ? AMI_LINES_NTSC : AMI_LINES_PAL) - 256 - !c->longField);
	c->fetchAt &= aga(a) ? 31 : 7;
	c->copState = c->copState > COP_JUMP2 ? COP_OFF : c->copState;
	// (The chips are up to a wait for the bus away from the 68000, and the CIAs a line behind)
	uint64_t const now = a->m.clock / 2;
	c->clock = c->clock + 1000 > now && c->clock < now + 1000 ? c->clock : now;
	c->ciaAt = c->ciaAt <= c->clock / 5 && c->ciaAt + 1000 > c->clock / 5 ? c->ciaAt : c->clock / 5;
	keyboardLoaded(a);
	c->diskCount = c->diskCount > 4 ? 0 : c->diskCount;
	uint32_t const hz = colorHz(a);
	c->turn %= ARQ_DISK_TURN;
	c->diskEnds %= ARQ_DISK_TURN + 1;
	deniseStart(a);
	// (What's put off may be behind, by less than a frame)
	c->soundAt = c->soundAt <= c->clock && c->soundAt + 100000 > c->clock ? c->soundAt : c->clock;
	c->turnAt = c->turnAt <= c->clock && c->turnAt + 100000 > c->clock ? c->turnAt : c->clock;
	c->soundCheck = c->soundAt;
	c->turnCheck = c->turnAt;
	c->writing &= 1;
	c->writeAt %= ARQ_DISK_TURN;
	c->writeCell = c->writeCell == 14 ? 14 : 7;
	c->writeLeft %= 16 * 14 + 1;
	c->writeCount = c->writing && c->writeCount <= AMI_WRITTEN_MOST ? c->writeCount : 0;
	c->turnRest %= hz;
	c->samplePhase %= hz;
	c->heardClocks = c->heardClocks < 0 || c->heardClocks > 255 ? 0 : c->heardClocks;
	c->heard[0] %= 1 << 24;
	c->heard[1] %= 1 << 24;
	struct AmiBlitter* const b = &c->blit;
	b->busy &= 1, b->zero &= 1, b->fillCarry &= 1;
	b->step &= 3;
	unsigned const words = (unsigned) strlen(sequences[b->con0 >> 8 & 15]);
	b->step = b->con1 & 1 || b->step < words ? b->step : 0;
	if (b->busy) {   // (starting one sets these)
		b->width = b->width && b->width <= 64 ? b->width : 1;
		b->height = b->height && b->height <= 1024 ? b->height : 1;
		b->x %= b->width;
		b->y %= b->height;
	}
	for (int i = 0; i < 4; i++) {
		c->drive[i].cylinder = c->drive[i].cylinder > 83 ? 83 : c->drive[i].cylinder;
		c->sound[i].volume = c->sound[i].volume > 64 ? 64 : c->sound[i].volume;
		c->sound[i].wait = c->sound[i].wait > 65536 ? 65536 : c->sound[i].wait;
		c->sound[i].state = c->sound[i].state > SOUND_LOW ? SOUND_OFF : c->sound[i].state;
	}
	c->drawTo = c->h;
	c->drawn = c->drawn < c->h ? c->drawn : c->h;
	for (int i = 0; i < 8; i++) {
		c->sprite[i].left = c->sprite[i].left > 16 ? 0 : c->sprite[i].left;
		c->sprite[i].dot &= 0x1FF;
		c->sprite[i].attached &= 1;
		c->lisa.sprite[i].left = c->lisa.sprite[i].left > 256 ? 0 : c->lisa.sprite[i].left;
		c->lisa.sprite[i].fine &= 3;
	}
	c->planesTrip = c->planesTrip > LATE ? 0 : c->planesTrip;
	c->lates = c->lates > 4 ? 0 : c->lates;
	for (int i = 0; i < c->lates; i++) {
		uint16_t const least = i ? c->late[i - 1].left : 1;
		c->late[i].left = c->late[i].left < least ? least : c->late[i].left > LATE ? LATE : c->late[i].left;
	}
	for (int i = 0; i < 2; i++) {
		a->m.cia[i].kind = CIA_8520;
		a->m.cia[i].carryAtOnce = aga(a);
		a->m.cia[i].irq &= 1;
	}
	c->selected = c->selected < a->drives && a->disks[c->selected] ? c->selected : NO_DRIVE;
	c->headCylinder = c->headCylinder > 83 ? 0 : c->headCylinder;
	c->headSide &= 1;
	struct ArqDiskAt const at = c->diskAt;
	uint32_t const ends = c->diskEnds;
	diskSeek(a, true);
	if (c->selected < NO_DRIVE) {
		const struct ArqDiskTrack* const t = arqDiskTrack(a->disks[c->selected], c->headCylinder, c->headSide);
		struct ArqDiskAt was = at;
		arqDiskLoaded(t, &was);
		uint32_t const start = arqDiskTime(t, was.zone, was.cell);
		if (was.cell == at.cell && was.zone == at.zone && ends % ARQ_DISK_TURN == start) {
			c->diskAt = was;
			c->diskEnds = ends;
		}
	}
	ciasNext(a);
	levels(a, a->m.chips.clock);
}
