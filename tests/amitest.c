/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// amitest: the machine on a small ROM made here: the ROM at address 0 until CIA A's port moves it, memory, the
// background colour, a frame's length, and save states, good and spoilt.
#define M68K_FAULTS
#include "m68k.h"
#include "ami/ami.h"
#include "ami/whdload.h"

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int checks, failures;

static void check(const char* what, long long got, long long want) {
	checks++;
	if (got != want) {
		printf("%s: %lld, not %lld\n", what, got, want);
		failures++;
	}
}

static struct Ami ami;

// Frames until CIA A has a byte from the keyboard, which is returned as the key's code; -1 for none in a second.
// The line is pulled low for an answer unless it's told not to.
static int keyboard(bool answer) {
	for (int i = 0; i < 80; i++) {
		amiRunFrame(&ami);
		if (amiRead(&ami, 0xBFED00, 0, 1) & 8) {
			unsigned const v = ~amiRead(&ami, 0xBFEC00, 0, 1) & 0xFF;
			if (answer) {
				amiWrite(&ami, 0xBFEE00, 0x40, 0, 1);
				ami.m.clock += 700;
				amiWrite(&ami, 0xBFEE00, 0, 0, 1);
			}
			return (int) ((v >> 1 | v << 7) & 0xFF);
		}
	}
	return -1;
}

static void hold(int key, bool down) {
	uint8_t const bit = (uint8_t) (1u << (key & 7));
	ami.input.keys[key >> 3] = (uint8_t) (down ? ami.input.keys[key >> 3] | bit : ami.input.keys[key >> 3] & ~bit);
}

static void input(void) {
	amiPower(&ami);
	hold(0x35, true);
	check("the keyboard's 1s until it's answered", keyboard(true), 0xFF);
	check("then its start", keyboard(true), 0xFD);
	check("a key held since power", keyboard(true), 0x35);
	check("and the end of them", keyboard(true), 0xFE);
	check("nothing more", keyboard(true), -1);
	hold(0x35, false);
	check("the key let go", keyboard(true), 0xB5);
	hold(0x20, true);
	hold(0x60, true);
	check("shift goes first", keyboard(true), 0x60);
	check("and the letter next", keyboard(false), 0x20);
	// Not answered, it sends 1s until it is: eight of them make a byte
	check("an answer missed", keyboard(true), 0xFF);
	check("it says so", keyboard(true), 0xF9);
	check("and says the letter again", keyboard(true), 0x20);
	hold(0x20, false);
	hold(0x60, false);
	keyboard(true), keyboard(true);
	hold(0x62, true);
	check("Caps Lock on", keyboard(true), 0x62);
	hold(0x62, false);
	check("which says nothing when let go", keyboard(true), -1);
	hold(0x62, true);
	check("Caps Lock off", keyboard(true), 0xE2);
	hold(0x62, false);

	static const struct { uint8_t lines; uint16_t count; } sticks[] = {
		{ 0, 0 }, { AMI_UP, 0x100 }, { AMI_DOWN, 1 }, { AMI_LEFT, 0x300 }, { AMI_RIGHT, 3 },
		{ AMI_UP | AMI_LEFT, 0x200 }, { AMI_DOWN | AMI_RIGHT, 2 },
	};
	for (size_t i = 0; i < sizeof(sticks) / sizeof(*sticks); i++) {
		ami.input.lines[1] = sticks[i].lines;
		check("the joystick", amiRead(&ami, 0xDFF00C, 1, 1), sticks[i].count);
	}
	amiWrite(&ami, 0xDFF034, 0xFF00, 1, 1);
	ami.input.lines[0] = AMI_SECOND;
	ami.input.lines[1] = AMI_FIRE | AMI_THIRD;
	check("the fire buttons", amiRead(&ami, 0xBFE000, 0, 1) & 0xC0, 0x40);
	check("the others", amiRead(&ami, 0xDFF016, 1, 1) & 0x5500, 0x4100);
	ami.input.lines[0] = ami.input.lines[1] = 0;
	ami.input.mouseX = -3;
	ami.input.mouseY = 5;
	amiRunFrame(&ami);
	amiRunFrame(&ami);
	check("the mouse", amiRead(&ami, 0xDFF00A, 1, 1), 0x0AFA);
	ami.input.mouseX = ami.input.mouseY = 0;
	ami.input.lines[0] = AMI_LEFT;
	amiRunFrame(&ami);
	check("a joystick in the mouse's port", amiRead(&ami, 0xDFF00A, 1, 1) & 0x303, 0x300);
	ami.input.lines[0] = 0;
}

// The trace bit: an exception after the instruction, but none after one the 68000 refuses
static void trace(void) {
	static const uint16_t program[] = { 0x007C, 0x8000, 0x7001, 0x4AFC };   // ori #$8000,sr; moveq #1,d0; illegal
	for (int i = 0; i < 4; i++) {
		amiWrite(&ami, 0x400 + 2 * (uint32_t) i, program[i], 1, 1);
	}
	static const uint32_t vectors[2][2] = { { 0x24, 0x480 }, { 0x10, 0x500 } };
	for (int i = 0; i < 2; i++) {
		amiWrite(&ami, vectors[i][0], 0, 1, 1);
		amiWrite(&ami, vectors[i][0] + 2, (uint16_t) vectors[i][1], 1, 1);
	}
	amiWrite(&ami, 0x480, 0x5281, 1, 1);   // addq.l #1,d1
	amiWrite(&ami, 0x482, 0x4E73, 1, 1);   // rte
	amiWrite(&ami, 0x500, 0x60FE, 1, 1);   // bra to itself
	struct M68000 cpu;
	memset(&cpu, 0, sizeof(cpu));
	cpu.r.s = 1;
	cpu.r.i = 7;
	cpu.r.a[7] = 0x1000;
	cpu.r.ir = program[0];
	cpu.r.irc = program[1];
	cpu.r.pc = 0x404;
	amiCpuStateLoad((const uint8_t*) &cpu.r);
	amiRunFrame(&ami);
	amiCpuStateSave((uint8_t*) &cpu.r);
	check("a traced program goes on", cpu.r.d[0], 1);
	check("and is traced once", cpu.r.d[1], 1);
	check("up to an instruction that's refused", cpu.r.pc >= 0x500 && cpu.r.pc < 0x508, 1);
}

// What an address error saves: the kind of access, the address, the instruction and the program counter, as a 68000
// was seen to save them
static void addressErrors(void) {
	static const struct { uint16_t program[3], saved[4], a4; const char* name; } cases[] = {
		{ { 0x301C, 0x4E71, 0x4E71 }, { 0x3015, 0x2001, 0x301C, 0x402 }, 0x2001, "an address error of move.w (a4)+,d0" },
		{ { 0x3024, 0x4E71, 0x4E71 }, { 0x3035, 0x1FFF, 0x3024, 0x404 }, 0x1FFF, "of move.w -(a4),d0" },
		{ { 0x2900, 0x4E71, 0x4E71 }, { 0x2905, 0x1FFF, 0x2900, 0x404 }, 0x2001, "of move.l d0,-(a4)" },
		{ { 0x393C, 0x0068, 0x4E71 }, { 0x4E65, 0x1FFF, 0x4E71, 0x406 }, 0x2001, "of move.w #$68,-(a4)" },
		{ { 0x4ED4, 0x4E71, 0x4E71 }, { 0x4ED6, 0x2001, 0x4ED4, 0x402 }, 0x2001, "of jmp (a4)" },
	};
	for (size_t n = 0; n < sizeof(cases) / sizeof(cases[0]); n++) {
		for (uint32_t i = 0; i < 6; i++) {
			amiWrite(&ami, 0x400 + 2 * i, i < 3 ? cases[n].program[i] : 0x4E71, 1, 1);
		}
		amiWrite(&ami, 0x0C, 0, 1, 1);
		amiWrite(&ami, 0x0E, 0x500, 1, 1);
		amiWrite(&ami, 0x500, 0x60FE, 1, 1);
		struct M68000 cpu;
		memset(&cpu, 0, sizeof(cpu));
		cpu.r.s = 1;
		cpu.r.i = 7;
		cpu.r.a[4] = 0x2001;
		cpu.r.a[7] = 0x1000;
		cpu.r.ir = cases[n].program[0];
		cpu.r.irc = cases[n].program[1];
		cpu.r.pc = 0x404;
		amiCpuStateLoad((const uint8_t*) &cpu.r);
		amiRunFrame(&ami);
		amiCpuStateSave((uint8_t*) &cpu.r);
		uint16_t const* const e = cases[n].saved;
		bool const same = amiRead(&ami, 0xFF2, 1, 1) == e[0] && amiRead(&ami, 0xFF6, 1, 1) == e[1] && amiRead(&ami, 0xFF8, 1, 1) == e[2] &&
			amiRead(&ami, 0xFFE, 1, 1) == e[3] && cpu.r.a[4] == cases[n].a4;
		check(cases[n].name, same, 1);
	}
}

static void frames(int n) {
	for (int i = 0; i < n; i++) {
		amiRunFrame(&ami);
	}
}

static void diskDma(uint32_t at, uint16_t length) {
	amiWrite(&ami, 0xDFF020, (uint16_t) (at >> 16), 1, 1);
	amiWrite(&ami, 0xDFF022, (uint16_t) at, 1, 1);
	amiWrite(&ami, 0xDFF09C, 2, 1, 1);
	amiWrite(&ami, 0xDFF024, length, 1, 1);
	amiWrite(&ami, 0xDFF024, length, 1, 1);
}

// Writes words after a sync mark on a track, and reads them back
static void disk(void) {
	enum { WORDS = 3000, FROM = 0x10000, TO = 0x20000 };
	uint8_t* const image = calloc(1, 901120);
	amiPower(&ami);
	struct ArqDisk* const made = arqDiskOpen(image, 901120);
	amiInsert(&ami, 0, made);
	free(image);
	frames(2);
	amiWrite(&ami, 0xBFD300, 0xFF00, 1, 0);   // (port B's pins are outputs)
	amiWrite(&ami, 0xBFD100, 0xFF00, 1, 0);
	amiWrite(&ami, 0xBFD100, 0x7F00, 1, 0);   // the motor on
	amiWrite(&ami, 0xBFD100, 0x7700, 1, 0);   // for drive 0, its head on side 0
	frames(40);
	check("the drive is ready", amiRead(&ami, 0xBFE000, 0, 1) & 0x20, 0);
	check("and the disk isn't protected", amiRead(&ami, 0xBFE000, 0, 1) & 8, 8);
	for (int i = 0; i < WORDS; i++) {
		amiWrite(&ami, FROM + 2 * (uint32_t) i, i < 20 ? 0xAAAA : i < 22 ? 0x4489 : (uint16_t) (0x2A2A ^ (i & 0xFF) << 6), 1, 1);
	}
	amiWrite(&ami, 0xDFF096, 0x8210, 1, 1);
	amiWrite(&ami, 0xDFF09E, 0x7FFF, 1, 1);
	amiWrite(&ami, 0xDFF09E, 0x9500, 1, 1);   // MFM, by the sync word, 2 microseconds
	amiWrite(&ami, 0xDFF07E, 0x4489, 1, 1);
	size_t const size = amiStateSize(&ami);
	uint8_t* const state = malloc(size);
	diskDma(FROM, 0xC000 | WORDS);
	frames(1);
	// (A state in the middle of it)
	amiSaveState(&ami, state);
	check("a state while it writes", amiLoadState(&ami, state, size), 1);
	frames(8);
	check("the words are written", amiRead(&ami, 0xDFF01E, 1, 1) & 2, 2);
	check("on the disk", arqDiskChanged(made), 1);
	amiWrite(&ami, 0xDFF024, 0x4000, 1, 1);
	// The old track has marks of its own, so what comes after each is looked at
	int best = 0;
	for (int t = 0; t < 12 && best < WORDS - 22; t++) {
		frames(1);
		diskDma(TO, 0x8000 | WORDS);
		frames(18);
		int same = 0, from = amiRead(&ami, TO, 1, 1) == 0x4489;
		while (same < WORDS - 22 && amiRead(&ami, TO + 2 * (uint32_t) (from + same), 1, 1) == amiRead(&ami, FROM + 2 * (uint32_t) (22 + same), 1, 1)) {
			same++;
		}
		best = same > best ? same : best;
	}
	check("and read back the same", best, WORDS - 22);
	// Two bits too many before a mark: the word they're in is stored, and the next one starts after the mark
	static const uint16_t after[] = { 0x4489, 0x4489, 0x5512, 0x2AAA, 0x5554 };
	for (uint32_t i = 0, last = 2; i < 5; last = after[i++]) {
		amiWrite(&ami, FROM + 2 * (1500 + i), (uint16_t) (last << 14 | after[i] >> 2), 1, 1);
	}
	diskDma(FROM, 0xC000 | WORDS);
	frames(9);
	amiWrite(&ami, 0xDFF024, 0x4000, 1, 1);
	uint32_t at = 0;
	for (int t = 0; t < 12 && !at; t++) {
		frames(1);
		diskDma(TO, 0x8000 | WORDS);
		frames(18);
		for (uint32_t i = 0; i < WORDS - 4 && !at; i++) {
			at = amiRead(&ami, TO + 2 * i, 1, 1) == 0x9122 ? TO + 2 * i : 0;
		}
	}
	check("a mark in the middle of a word", at && amiRead(&ami, at + 2, 1, 1) == 0x4489 && amiRead(&ami, at + 4, 1, 1) == 0x5512, 1);
	amiInsert(&ami, 0, NULL);
	arqDiskClose(made);
	frames(2);
	check("no disk, and it says it was changed", amiRead(&ami, 0xBFE000, 0, 1) & 4, 0);
	amiWrite(&ami, 0xDFF09E, 0x0400, 1, 1);
	diskDma(TO, 0x8000);
	check("a read of no words is done at once", amiRead(&ami, 0xDFF01E, 1, 1) & 2, 2);
	amiWrite(&ami, 0xDFF024, 0x4000, 1, 1);
	diskDma(TO, 0x8000 | 48);
	check("a read with no disk isn't", amiRead(&ami, 0xDFF01E, 1, 1) & 2, 0);
	frames(1);
	check("and reads nothing, up to its end", amiRead(&ami, 0xDFF01E, 1, 1) & 2 && !amiRead(&ami, TO, 1, 1) && !amiRead(&ami, TO + 94, 1, 1), 1);
	// Another drive, with its motor off, says what it is by the ready line; one that isn't there doesn't
	ami.drives = 2;
	amiWrite(&ami, 0xBFD100, 0xFF00, 1, 0);
	amiWrite(&ami, 0xBFD100, 0xEF00, 1, 0);
	check("the second drive is there", amiRead(&ami, 0xBFE000, 0, 1) & 0x20, 0);
	amiWrite(&ami, 0xBFD100, 0xFF00, 1, 0);
	amiWrite(&ami, 0xBFD100, 0xDF00, 1, 0);
	check("a third isn't", amiRead(&ami, 0xBFE000, 0, 1) & 0x20, 0x20);
	ami.drives = 1;
	free(state);
}

// A read of COPJMP1 starts the list, in the middle of a frame
static void copperRead(void) {
	static const uint16_t list[] = { 0x0180, 0x0F00, 0xFFFF, 0xFFFE };
	amiPower(&ami);
	frames(2);
	for (uint32_t i = 0; i < 4; i++) {
		amiWrite(&ami, 0x10000 + 2 * i, list[i], 1, 1);
	}
	amiWrite(&ami, 0xDFF080, 1, 1, 1);
	amiWrite(&ami, 0xDFF082, 0, 1, 1);
	amiWrite(&ami, 0xDFF096, 0x8280, 1, 1);
	amiWrite(&ami, 0xDFF180, 0, 1, 1);
	amiRead(&ami, 0xDFF088, 1, 1);
	for (int i = 0; i < 8; i++) {
		amiRead(&ami, 0xDFF006, 1, 1);
	}
	check("the copper's list, started by a read", ami.m.chips.color[0], 0xF00);
	// Started while its DMA is off, it's the list that's set when that comes back
	static const uint16_t other[] = { 0x0180, 0x00F0, 0xFFFF, 0xFFFE };
	for (uint32_t i = 0; i < 4; i++) {
		amiWrite(&ami, 0x10100 + 2 * i, other[i], 1, 1);
	}
	amiWrite(&ami, 0xDFF096, 0x0080, 1, 1);
	amiWrite(&ami, 0xDFF088, 0, 1, 1);
	amiWrite(&ami, 0xDFF082, 0x0100, 1, 1);
	amiWrite(&ami, 0xDFF096, 0x8080, 1, 1);
	for (int i = 0; i < 8; i++) {
		amiRead(&ami, 0xDFF006, 1, 1);
	}
	check("the copper's list, set after it was started", ami.m.chips.color[0], 0x0F0);
}

// The last slot on a line and the first two on the next that a CPU reading without a break has: refresh is in its
// way, and so is the copper when its moves go on over the end of the line, by which of their words it's at
static void lineEnd(void) {
	static const uint16_t waits[] = { 0xFFFF, 0x90C1, 0x90C3 };
	static const int first[] = { 0x10203, 0x1030C, 0x1020C };
	for (int n = 0; n < 3; n++) {
		amiPower(&ami);
		frames(2);
		amiWrite(&ami, 0x10000, waits[n], 1, 1);
		amiWrite(&ami, 0x10002, 0xFFFE, 1, 1);
		for (uint32_t i = 0; i < 40; i++) {
			amiWrite(&ami, 0x10004 + 4 * i, 0x0180, 1, 1);
			amiWrite(&ami, 0x10006 + 4 * i, 0, 1, 1);
		}
		amiWrite(&ami, 0x100A4, 0xFFFF, 1, 1);
		amiWrite(&ami, 0x100A6, 0xFFFE, 1, 1);
		amiWrite(&ami, 0xDFF080, 1, 1, 1);
		amiWrite(&ami, 0xDFF082, 0, 1, 1);
		amiWrite(&ami, 0xDFF096, 0x8280, 1, 1);
		frames(2);
		while (amiRead(&ami, 0xDFF006, 1, 1) >> 8 != 0x8F) {
		}
		int before = 0, at;
		while ((at = amiRead(&ami, 0xDFF006, 1, 1)) >> 8 != 0x91) {
			before = at;
		}
		int const next = amiRead(&ami, 0xDFF006, 1, 1);
		at = (before & 0xFF) << 16 | (at & 0xFF) << 8 | (next & 0xFF);
		check("the CPU's slots past the end of a line", at, first[n]);
	}
}

// A display window from the first line, whose last is never reached
static void windowWhole(void) {
	amiPower(&ami);
	amiWrite(&ami, 0xDFF08E, 0x0081, 1, 1);
	amiWrite(&ami, 0xDFF090, 0x70C1, 1, 1);
	frames(2);
	while (ami.m.chips.v != 40) {
		amiRead(&ami, 0xDFF006, 1, 1);
	}
	check("the window, open from line 0", ami.m.chips.windowOpen, 1);
	amiWrite(&ami, 0xDFF08E, 0x5081, 1, 1);
	frames(1);
	while (ami.m.chips.v != 40) {
		amiRead(&ami, 0xDFF006, 1, 1);
	}
	check("and closed before a later one", ami.m.chips.windowOpen, 0);
}

static void copperList(const uint16_t* list, uint32_t words) {
	amiPower(&ami);
	frames(2);
	for (uint32_t i = 0; i < words; i++) {
		amiWrite(&ami, 0x10000 + 2 * i, list[i], 1, 1);
	}
	amiWrite(&ami, 0x10000 + 2 * words, 0xFFFF, 1, 1);
	amiWrite(&ami, 0x10002 + 2 * words, 0xFFFE, 1, 1);
	amiWrite(&ami, 0xDFF080, 1, 1, 1);
	amiWrite(&ami, 0xDFF082, 0, 1, 1);
}

// Reading a register that's only for writing writes it, with the word left on the chip bus
static void busWord(void) {
	amiPower(&ami);
	frames(2);
	amiWrite(&ami, 0x10000, 0x33FC, 1, 1);
	check("a read of a colour after the 68000's own word", amiRead(&ami, 0xDFF180, 1, 1), 0xFFFF);
	check("which the colour gets", ami.m.chips.color[0], 0x3FC);
	ami.m.bus = 0x0123;
	ami.m.busDma = 1;
	check("and after a word of DMA's", amiRead(&ami, 0xDFF180, 1, 1), 0x0123);
	check("which the colour gets too", ami.m.chips.color[0], 0x123);
}

// The first two slots one bitplane takes from a CPU that reads without a break, by the beam, which it reads five on
static void planeSlots(void) {
	amiPower(&ami);
	frames(2);
	static const uint16_t set[][2] = { { 0x08E, 0x2C81 }, { 0x090, 0x2CC1 }, { 0x092, 0x38 }, { 0x094, 0xD0 }, { 0x100, 0x1000 }, { 0x096, 0x8300 } };
	for (unsigned i = 0; i < sizeof(set) / sizeof(*set); i++) {
		amiWrite(&ami, 0xDFF000 + set[i][0], set[i][1], 1, 1);
	}
	frames(1);
	while (amiRead(&ami, 0xDFF006, 1, 1) != 0x9030) {
	}
	int gaps[2] = { 0, 0 }, n = 0;
	for (int at = 0x31; at < 0x60 && n < 2; at++) {
		if ((amiRead(&ami, 0xDFF006, 1, 1) & 0xFF) != at) {
			gaps[n++] = at++ - 5;
		}
	}
	check("a bitplane's first slot", gaps[0], 0x3F);
	check("and its second", gaps[1], 0x47);
}

// A skip looks at the beam at $3A after a wait for $30, so by one bit of it at a time
static void copperSkip(void) {
	for (uint16_t bit = 2; bit < 0x80; bit = (uint16_t) (bit << 1)) {
		uint16_t const list[] = { 0x9031, 0xFFFE, 0x90FF, (uint16_t) (0xFF01 | bit), 0x0180, 0x0F00 };
		copperList(list, 6);
		amiWrite(&ami, 0xDFF180, 0, 1, 1);
		amiWrite(&ami, 0xDFF096, 0x8280, 1, 1);
		frames(2);
		check("a skip, by the beam", !ami.m.chips.color[0], !!(0x3A & bit));
	}
}

// Where a bitplane's word and a colour change the picture when the copper writes one after the other: the colour, four
// clocks later, is there first
static void deniseWrites(void) {
	static const uint16_t list[] = { 0x9051, 0xFFFE, 0x0110, 0xFFFF, 0x0180, 0x0F00, 0x9101, 0xFFFE, 0x0180, 0 };
	copperList(list, 10);
	static const uint16_t set[][2] = { { 0x08E, 0x2C81 }, { 0x090, 0x2CC1 }, { 0x100, 0x1000 }, { 0x182, 0x00F }, { 0x180, 0 }, { 0x096, 0x8280 } };
	for (unsigned i = 0; i < sizeof(set) / sizeof(*set); i++) {
		amiWrite(&ami, 0xDFF000 + set[i][0], set[i][1], 1, 1);
	}
	frames(3);
	const uint32_t* const line = ami.picture + (0x90 - 25) * 2 * AMI_WIDTH;
	int red = 0, blue = 0;
	while (red < AMI_WIDTH && !(line[red] & 0xFF0000)) {
		red++;
	}
	while (blue < AMI_WIDTH && !(line[blue] & 0xFF)) {
		blue++;
	}
	check("a colour on the screen", red, 136);
	check("and a bitplane's word", blue, 148);
}

// The beam's position as each CIA's event counter goes up, which the frames of the 68000's polling blur a little
// How long before or after an instruction's end the interrupt level it sees is, in colour clocks: two after for most,
// as they look while making their last fetch
static void looks(void) {
	static const struct { uint16_t op[3]; int at; const char* name; } cases[] = {
		{ { 0x3A84 }, 2, "move.w d4,(a5) sees interrupts" },
		{ { 0xB94C }, 0, "cmpm.w (a4)+,(a4)+" },
		{ { 0xB98C }, -2, "cmpm.l (a4)+,(a4)+" },
		{ { 0x3AC4 }, 0, "move.w d4,(a5)+" },
		{ { 0x2ADC }, 0, "move.l (a4)+,(a5)+" },
		{ { 0x2A84 }, 0, "move.l d4,(a5)" },
		{ { 0x2A94 }, 2, "move.l (a4),(a5)" },
		{ { 0x2B44, 0x0010 }, 0, "move.l d4,$10(a5)" },
		{ { 0xDB4C }, -2, "addx.w -(a4),-(a5)" },
		{ { 0x4181 }, 3, "chk d1,d0" },
		{ { 0x8AC4 }, 3, "divu d4,d5" },
	};
	for (size_t n = 0; n < sizeof(cases) / sizeof(cases[0]); n++) {
		amiPower(&ami);
		frames(1);
		for (uint32_t i = 0; i < 6; i++) {
			amiWrite(&ami, 0x400 + 2 * i, i < 3 && cases[n].op[i] ? cases[n].op[i] : 0x4E71, 1, 1);
		}
		struct M68000 cpu;
		memset(&cpu, 0, sizeof(cpu));
		cpu.r.s = 1;
		cpu.r.i = 7;
		cpu.r.d[0] = 1;
		cpu.r.d[1] = cpu.r.d[4] = cpu.r.d[5] = 9;
		cpu.r.a[4] = 0x2000;
		cpu.r.a[5] = 0x3000;
		cpu.r.a[7] = 0x1000;
		cpu.r.ir = cases[n].op[0];
		cpu.r.irc = cases[n].op[1] ? cases[n].op[1] : 0x4E71;
		cpu.r.pc = 0x404;
		amiCpuStateLoad((const uint8_t*) &cpu.r);
		ami.m.clock += ami.m.clock & 2;
		ami.m.frameEnd = ami.m.clock + 1;
		amiCpuRun();
		check(cases[n].name, (long long) ami.m.lookedAt - (long long) (ami.m.clock / 2), cases[n].at);
	}
}

// Sprites against bitplanes: the odd planes' own collisions, where the even ones don't match, are for two playfields
static void collisions(void) {
	static const uint16_t list[] = { 0x9001, 0xFFFE, 0x0140, 0x9060, 0x0142, 0x9100, 0x0144, 0xFFFF, 0x9101, 0xFFFE, 0x0142, 0 };
	for (int two = 0; two < 2; two++) {
		copperList(list, 12);
		const uint16_t set[][2] = { { 0x08E, 0x2C81 }, { 0x090, 0x2CC1 }, { 0x092, 0x38 }, { 0x094, 0xD0 }, { 0x100, (uint16_t) (0x2000 | two << 10) },
			{ 0x098, 0x00C0 | 2 }, { 0x0E0, 4 }, { 0x0E4, 4 }, { 0x096, 0x8380 } };   // (empty planes, for there's none without)
		for (unsigned i = 0; i < sizeof(set) / sizeof(*set); i++) {
			amiWrite(&ami, 0xDFF000 + set[i][0], set[i][1], 1, 1);
		}
		frames(2);
		amiRead(&ami, 0xDFF00E, 1, 1);
		frames(2);
		check(two ? "a sprite on the odd planes of two playfields" : "and of one, the even ones not matching", amiRead(&ami, 0xDFF00E, 1, 1), two ? 0x8002 : 0x8000);
	}
}

// A sprite's control word written about when it's fetched on the line it stops at: vAmigaTS's interfere1 to 3b, where
// the copper's write comes a clock before sprite 3's word, and three before sprite 4's first or second
static void spriteControl(void) {
	static const struct {
		int sprite;
		uint16_t at, data, pos, ctl, words;
		const char* what;
	} cases[] = {
		{ 3, 0x4721, 0x0000, 0x6880, 0x7F00, 2, "a control word written a clock before" },
		{ 4, 0x4721, 0x4700, 0x3080, 0x7F00, 2, "the same one written three before the first" },
		{ 4, 0x4721, 0x0000, 0x3080, 0x0000, 0, "another then" },
		{ 4, 0x4723, 0x4700, 0x6880, 0x4700, 2, "the same one three before the second" },
		{ 4, 0x4723, 0x0000, 0x6880, 0x0000, 1, "another then" },
		{ 5, 0x4723, 0x4700, 0x6880, 0x7F00, 2, "and seven before" },
	};
	for (unsigned i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
		uint16_t const list[] = { cases[i].at, 0xFFFE, (uint16_t) (0x142 + 8 * cases[i].sprite), cases[i].data,
			0x5001, 0xFFFE, 0x0096, 0x0020 };
		copperList(list, 8);
		uint32_t const from = 0x20000, next = from + 4 + (0x47 - 0x30) * 4;
		amiWrite(&ami, from, 0x3080, 1, 1);
		amiWrite(&ami, from + 2, 0x4700, 1, 1);
		amiWrite(&ami, next, 0x6880, 1, 1);
		amiWrite(&ami, next + 2, 0x7F00, 1, 1);
		amiWrite(&ami, 0xDFF120 + 4 * (uint32_t) cases[i].sprite, 2, 1, 1);
		amiWrite(&ami, 0xDFF122 + 4 * (uint32_t) cases[i].sprite, 0, 1, 1);
		amiWrite(&ami, 0xDFF096, 0x82A0, 1, 1);
		frames(1);
		const struct AmiSprite* const s = &ami.m.chips.sprite[cases[i].sprite];
		check(cases[i].what, (long long) s->pos << 16 | s->ctl, (long long) cases[i].pos << 16 | cases[i].ctl);
		check("and the words fetched", s->pointer, next + 2u * cases[i].words);
	}
}

// The serial port: a word waits in its buffer while the one before is sent, a bit at a time until its last one
static void serial(void) {
	amiPower(&ami);
	frames(1);
	amiWrite(&ami, 0xDFF032, 99, 1, 1);
	amiWrite(&ami, 0xDFF09C, 1, 1, 1);
	check("an idle serial port", amiRead(&ami, 0xDFF018, 1, 1) & 0x3000, 0x3000);
	amiWrite(&ami, 0xDFF030, 0x0107, 1, 1);
	ami.m.clock += 16;
	check("a word on its way", amiRead(&ami, 0xDFF018, 1, 1) & 0x3000, 0x2000);
	check("which has left the buffer", amiRead(&ami, 0xDFF01E, 1, 1) & 1, 1);
	amiWrite(&ami, 0xDFF09C, 1, 1, 1);
	amiWrite(&ami, 0xDFF030, 1, 1, 1);
	ami.m.clock += 2 * 900;
	check("another waits", amiRead(&ami, 0xDFF018, 1, 1) & 0x3000, 0);
	check("without an interrupt", amiRead(&ami, 0xDFF01E, 1, 1) & 1, 0);
	ami.m.clock += 2 * 100;
	check("until ten bits have gone", amiRead(&ami, 0xDFF018, 1, 1) & 0x3000, 0x2000);
	check("and then has one", amiRead(&ami, 0xDFF01E, 1, 1) & 1, 1);
	ami.m.clock += 2 * 200;
	check("the last is shorter", amiRead(&ami, 0xDFF018, 1, 1) & 0x3000, 0x3000);
}

// What the ECS adds, on an A500+, and that an A500 doesn't have it
static void ecs(void) {
	for (int plus = 0; plus < 2; plus++) {
		ami.model = plus ? AMI_A500PLUS : AMI_A500;
		amiPower(&ami);
		frames(1);
		check("Agnus's number", amiRead(&ami, 0xDFF004, 1, 1) & 0x7F00, plus ? 0x2000 : 0);
		check("Denise's", (amiRead(&ami, 0xDFF07C, 1, 1) & 0xFF) == 0xFC, plus);
		amiWrite(&ami, 0x100000, 0x1234, 1, 1);
		amiWrite(&ami, 0x080000, 0x4321, 1, 1);
		check("a megabyte of chip memory", amiRead(&ami, 0, 1, 1), plus ? 0x1234 : 0x4321);

		amiWrite(&ami, 0xDFF096, 0x8240, 1, 1);
		amiWrite(&ami, 0xDFF040, 0x01F0, 1, 1);
		amiWrite(&ami, 0xDFF05A, 0x00FF, 1, 1);   // the low half: all ones
		amiWrite(&ami, 0xDFF042, 0, 1, 1);
		amiWrite(&ami, 0xDFF054, 1, 1, 1);
		amiWrite(&ami, 0xDFF056, 0, 1, 1);
		amiWrite(&ami, 0xDFF066, 0, 1, 1);
		amiWrite(&ami, 0xDFF074, 0x5555, 1, 1);
		amiWrite(&ami, 0x10000, 0, 1, 1);
		amiWrite(&ami, 0x10000 + 2 * 99, 0, 1, 1);
		amiWrite(&ami, 0x10000 + 2 * 100, 0, 1, 1);
		amiWrite(&ami, 0xDFF05C, 1, 1, 1);
		amiWrite(&ami, 0xDFF05E, 100, 1, 1);      // a line of 100 words
		frames(1);
		check("a wide blit's end", amiRead(&ami, 0x10000 + 2 * 99, 1, 1), plus ? 0xFFFF : 0);
		check("and no further", amiRead(&ami, 0x10000 + 2 * 100, 1, 1), 0);

		static const uint16_t list[] = { 0x4001, 0xFFFE, 0x0032, 0x0007, 0x0180, 0x0300, 0x0100, 0x0240 };
		copperList(list, 8);
		amiWrite(&ami, 0xDFF096, 0x8280, 1, 1);
		amiWrite(&ami, 0xDFF180, 0, 1, 1);
		amiWrite(&ami, 0xDFF02E, 2, 1, 1);        // the copper's danger bit
		frames(2);
		check("the copper at the serial port", ami.m.chips.serper, plus ? 7 : 0);
		check("a colour's high bits", ami.picture[AMI_WIDTH * 300 + 50], 0);
		check("and low bits, in super-high resolution", ami.picture[AMI_WIDTH * 300 + 51], plus ? 0xFF0000 : 0);

		amiWrite(&ami, 0xDC0180, 0x0123, 1, 1);
		check("no registers at the clock's place", ami.m.chips.color[0] != 0x0123, 1);
		amiWrite(&ami, 0xD70180, 0x0123, 1, 1);
		check("but beside it", ami.m.chips.color[0], 0x0123);
		check("the ROM at $E00000", amiRead(&ami, 0xE00002, 1, 1), amiRead(&ami, 0xF80002, 1, 1));
		static const uint16_t border[] = { 0x4001, 0xFFFE, 0x0180, 0x0F00 };
		copperList(border, 4);
		amiWrite(&ami, 0xDFF096, 0x8280, 1, 1);
		amiWrite(&ami, 0xDFF100, 0x0201, 1, 1);
		amiWrite(&ami, 0xDFF106, 0x0020, 1, 1);
		frames(2);
		check("a black border", ami.picture[AMI_WIDTH * 300 + 50], plus ? 0 : 0xFF0000);

		amiWrite(&ami, 0xDFF08E, 0x2C81, 1, 1);
		amiWrite(&ami, 0xDFF090, 0x40C1, 1, 1);
		check("a window's end, line 320", ami.m.chips.windowHigh, 0x100);
		amiWrite(&ami, 0xDFF1E4, 0x2000, 1, 1);   // line 64
		check("and line 64", ami.m.chips.windowHigh, plus ? 0x2000 : 0x100);
		amiWrite(&ami, 0xDFF1E4, 0x0121, 1, 1);
		frames(1);
		check("its left edge in the right half", ami.m.chips.windowOpens, plus ? 0x181 : 0x81);
		check("and its right edge in the left", ami.m.chips.windowCloses, plus ? 0xC1 : 0x1C1);
		amiWrite(&ami, 0xDFF090, 0x40C1, 1, 1);
		frames(1);
		check("one edge doesn't put the other back", ami.m.chips.windowOpens, plus ? 0x181 : 0x81);
	}
	ami.model = AMI_A500PLUS;
	amiPower(&ami);
	frames(1);
	check("50 Hz's fields", ami.m.chips.fieldLines, AMI_LINES_PAL - 256);
	amiWrite(&ami, 0xDFF1DC, 0, 1, 1);
	uint64_t const from = ami.m.frameEnd;
	frames(2);
	uint64_t const between = ami.m.frameEnd;
	frames(1);
	check("60 Hz's", (long long) (ami.m.frameEnd - between), 2 * 227 * AMI_LINES_NTSC);
	check("from the field it's asked for in", (long long) (between - from), 2 * 2 * 227 * AMI_LINES_NTSC);
	ami.model = AMI_A500;
	amiPower(&ami);
	frames(1);
}

// --- The CD32: a disc of a data track and one of sound, and a driver as its own is

static bool testSector(void* with, int32_t lba, uint8_t* sector, uint8_t* subcode) {
	(void) with;
	for (int i = 0; sector && i < CD_SECTOR; i++) {
		sector[i] = lba < 1000 ? (uint8_t) (lba + i) : i & 1 ? 0x10 : 0;
	}
	if (subcode) {
		memset(subcode, lba & 0x3F, CD_SUBCODE);
	}
	return true;
}

static void akikoPut(uint32_t reg, uint32_t data, uint32_t mask) { akikoWrite(&ami, reg, data, mask); }
enum { TALK = 0x40000, SECTORS = 0x50000 };
static uint8_t cdSent, cdSeen;

static void cdSay(const uint8_t* command, unsigned size) {
	uint8_t sum = 0xFF;
	for (unsigned i = 0; i < size; i++) {
		ami.chip[TALK + 0x200 + cdSent++] = command[i];
		sum = (uint8_t) (sum - command[i]);
	}
	ami.chip[TALK + 0x200 + cdSent++] = sum;
	akikoPut(0x1C, (uint32_t) cdSent << 16, 0xFF0000);
}

// The answer, once it's all there: its bytes add up to 255
static bool cdHear(uint8_t* answer, unsigned size) {
	uint8_t const to = (uint8_t) (cdSeen + size);
	for (int i = 0; i < 100 && (int8_t) ((akikoRead(&ami, 0x18) >> 8 & 0xFF) - to) < 0; i++) {
		amiRunFrame(&ami);
	}
	uint8_t sum = 0;
	for (unsigned i = 0; i < size; i++) {
		sum = (uint8_t) (sum + (answer[i] = ami.chip[TALK + cdSeen++]));
	}
	return sum == 0xFF;
}

static void eepromLines(int scl, int sda) { akikoPut(0x30, (uint32_t) scl << 31 | (uint32_t) (sda != 0) << 30 | 0x8000 | (sda < 0 ? 0 : 0x4000), 0xFFFFFFFF); }
static bool eepromSend(uint8_t v) {
	for (int i = 7; i >= 0; i--) {
		eepromLines(0, v >> i & 1), eepromLines(1, v >> i & 1), eepromLines(0, v >> i & 1);
	}
	eepromLines(0, -1), eepromLines(1, -1);
	bool const taken = !(akikoRead(&ami, 0x30) >> 30 & 1);
	eepromLines(0, -1);
	return taken;
}
static uint8_t eepromTake(bool more) {
	uint8_t v = 0;
	for (int i = 0; i < 8; i++) {
		eepromLines(0, -1), eepromLines(1, -1);
		v = (uint8_t) (v << 1 | (akikoRead(&ami, 0x30) >> 30 & 1));
	}
	eepromLines(0, -1), eepromLines(0, !more), eepromLines(1, !more), eepromLines(0, !more);
	return v;
}
static void eepromStart(void) { eepromLines(0, 1), eepromLines(1, 1), eepromLines(1, 0), eepromLines(0, 0); }
static void eepromStop(void) { eepromLines(0, 0), eepromLines(1, 0), eepromLines(1, 1); }

// The CDTV's board, once the system has given it a place
enum { BOARD = 0xE90000 };
static uint8_t boardByte(uint32_t reg) { return (uint8_t) amiRead(&ami, BOARD + (reg & ~1u), !(reg & 1), reg & 1); }
static void boardPut(uint32_t reg, uint8_t v) { amiWrite(&ami, BOARD + (reg & ~1u), (uint16_t) (v << 8 | v), !(reg & 1), reg & 1); }
static bool boardWaits(uint8_t line) {   // for one of the drive's lines
	for (int i = 0; i < 100; i++) {
		if (boardByte(0xBF) & line) {
			return true;
		}
		amiRunFrame(&ami);
	}
	return false;
}
static void driveSay(const uint8_t* command, unsigned size) {
	for (unsigned i = 0; i < size; i++) {
		boardPut(0xA1, command[i]);
	}
}
static bool driveHear(uint8_t* answer, unsigned size) {
	for (unsigned i = 0; i < size; i++) {
		uint8_t seen = 0;
		for (int k = 0; k < 100 && !(seen & 8); k++) {
			seen = boardByte(0xBF);
			if (!(seen & 8)) {
				amiRunFrame(&ami);
			}
		}
		if (!(seen & 8)) {
			return false;
		}
		answer[i] = boardByte(0xA1);
	}
	return true;
}

static void cdtv(void) {
	static struct AmiDisc disc = { .toc = { .first_track = 1, .last_track = 2 }, .read = testSector };
	disc.toc.tracks[1] = (struct TocTrack) { 1, 4, 0, true };
	disc.toc.tracks[2] = (struct TocTrack) { 1, 0, 1000, true };
	disc.toc.tracks[100] = (struct TocTrack) { 1, 0, 1020, true };
	ami.model = AMI_CDTV;
	amiPower(&ami);
	amiDisc(&ami, &disc);
	check("the board's kind", amiRead(&ami, 0xE80000, 1, 1) >> 12 << 4 | amiRead(&ami, 0xE80002, 1, 1) >> 12, 0xC1);
	check("its product, the other way round", amiRead(&ami, 0xE80006, 1, 1) >> 12, 3 ^ 15);
	amiWrite(&ami, 0xE8004A, 0x9000, 1, 0);
	amiWrite(&ami, 0xE80048, 0xE000, 1, 0);
	check("gone from there once it has a place", amiRead(&ami, 0xE80000, 1, 1), 0xFFFF);
	uint8_t p[16] = { 0 };
	boardPut(0xB9, 0xFF), boardPut(0xBB, 0x2E), boardPut(0xBD, 0xF1), boardPut(0xB5, 0);
	driveSay((uint8_t[]) { 0x81 }, 1);
	check("no disc before the drive has found it", driveHear(p, 1) ? p[0] : 0, 0x01);
	for (int i = 0; i < 500 && ami.m.cdtv.foundAt; i++) {
		amiRunFrame(&ami);
	}
	driveSay((uint8_t[]) { 0x81 }, 1);
	check("a disc, and it's ready", driveHear(p, 1) ? p[0] : 0, 0x61);
	driveSay((uint8_t[]) { 0x89, 0, 0, 0, 0, 0, 0 }, 7);
	check("the disc's tracks", driveHear(p, 5) && p[0] == 1 && p[1] == 2, 1);
	check("and where they end", p[2] << 16 | p[3] << 8 | p[4], 0x000F2D);
	driveSay((uint8_t[]) { 0x8A, 0, 2, 0, 0, 0, 0 }, 7);
	check("a track", driveHear(p, 8) && p[1] == 0x10 && p[2] == 2, 1);
	check("and its sector", p[5] << 16 | p[6] << 8 | p[7], 1000);
	// A sector to memory
	driveSay((uint8_t[]) { 0x84, 2, 8, 0, 0, 15, 0 }, 7);
	check("a command that's done says so", boardWaits(4), 1);
	driveSay((uint8_t[]) { 0x02, 0, 0, 20, 0, 1, 0 }, 7);
	memset(ami.chip + 0x20000, 0, 4096);
	amiWrite(&ami, BOARD + 0x80, 0, 1, 1), amiWrite(&ami, BOARD + 0x82, 1024, 1, 1);
	amiWrite(&ami, BOARD + 0x84, 2, 1, 1), amiWrite(&ami, BOARD + 0x86, 0, 1, 1);
	boardPut(0xB3, 1), boardPut(0x43, 0x90);
	amiWrite(&ami, BOARD + 0xE0, 0, 1, 1);
	for (int i = 0; i < 100 && (boardByte(0x41) & 0x30) != 0x30; i++) {
		amiRunFrame(&ami);
	}
	check("DMA's end", boardByte(0x41) & 0x30, 0x30);
	uint8_t raw[CD_SECTOR];
	testSector(NULL, 20, raw, NULL);
	check("what's read", memcmp(ami.chip + 0x20000, raw + (raw[15] == 2 ? 24 : 16), 2048), 0);
	check("and no more", ami.chip[0x20800], 0);
	amiWrite(&ami, BOARD + 0xE4, 0, 1, 1);
	check("its interrupt let go", boardByte(0x41) & 0x30, 0);
	// Its sound
	boardPut(0xB3, 3);
	for (int i = 0; i < 16; i++) {
		uint8_t const bit = 0x3FF0 >> i & 1 ? 0x20 : 0;
		boardPut(0xB3, bit | 3), boardPut(0xB3, bit | 0x43);
	}
	boardPut(0xB3, 3), boardPut(0xB3, 0x83);
	check("the loudest", (uint64_t) cdtvVolume(&ami), 256);
	driveSay((uint8_t[]) { 0x0B, 2, 1, 3, 1, 0, 0 }, 7);
	bool heard = false, played = false;
	for (int i = 0; i < 100; i++) {
		amiRunFrame(&ami);
		played |= ami.m.akiko.playing;
		for (int k = 0; k < ami.soundFrames * 2; k++) {
			heard |= ami.samples[k] != 0;
		}
	}
	check("a track plays", played && heard, 1);
	check("and stops at its end", ami.m.akiko.playing, 0);
	driveSay((uint8_t[]) { 0x87, 2, 0, 0, 0, 0, 0 }, 7);
	check("as it says", driveHear(p, 13) ? p[0] : 0, 0x13);
	// The memory with a battery
	amiWrite(&ami, 0xDC8010, 0x1234, 1, 1);
	amiReset(&ami);
	check("kept through a reset", amiRead(&ami, 0xDC8010, 1, 1), 0x1234);
	amiDisc(&ami, NULL);
}

static void cd32(void) {
	static struct AmiDisc disc = { .toc = { .first_track = 1, .last_track = 2 }, .read = testSector };
	disc.toc.tracks[1] = (struct TocTrack) { 1, 4, 0, true };
	disc.toc.tracks[2] = (struct TocTrack) { 1, 0, 1000, true };
	disc.toc.tracks[100] = (struct TocTrack) { 1, 0, 1020, true };
	ami.model = AMI_CD32;
	amiPower(&ami);
	amiDisc(&ami, &disc);
	check("the ROM over the memory at power", amiOverlaid(&ami), 1);
	amiWrite(&ami, 0xBFE200, 3, 0, 1);
	amiWrite(&ami, 0xBFE000, 0, 0, 1);
	amiWrite(&ami, 0xBFE000, 1, 0, 1);
	check("gone for good, whatever the sound's pin does", amiOverlaid(&ami), 0);
	check("Akiko's number", akikoRead(&ami, 0), 0xCAFE);
	// Kickstart's own test
	for (int i = 0; i < 8; i++) {
		akikoPut(0x38, 0x55550000, 0xFFFFFFFF);
	}
	for (int i = 0; i < 8; i++) {
		check("bytes to planes", akikoRead(&ami, 0x38), i & 1 ? 0 : 0xCCCCCCCC);
	}
	akikoPut(0x38, 0x80000000, 0xFFFFFFFF);
	for (int i = 1; i < 8; i++) {
		akikoPut(0x38, i == 7, 0xFFFFFFFF);
	}
	check("the first plane has the last dot at its end", akikoRead(&ami, 0x38), 1);
	for (int i = 1; i < 7; i++) {
		akikoRead(&ami, 0x38);
	}
	check("and the last the first one at its start", akikoRead(&ami, 0x38), 0x80000000);
	// The saved memory
	eepromStart();
	check("the EEPROM is there", eepromSend(0xA4), 1);
	check("takes a place", eepromSend(0x1F), 1);
	check("and bytes", eepromSend(0x5A) && eepromSend(0xC3), 1);
	eepromStop();
	check("within a page", ami.m.akiko.nvram[0x21F] << 8 | ami.m.akiko.nvram[0x210], 0x5AC3);
	ami.m.akiko.nvram[0x220] = 0x99;
	eepromStart(), eepromSend(0xA4), eepromSend(0x1F), eepromStart();
	check("it reads", eepromSend(0xA5), 1);
	check("a byte", eepromTake(true), 0x5A);
	check("and the next, past the page", eepromTake(false), 0x99);
	eepromStop();
	eepromStart();
	check("another device isn't there", eepromSend(0x50), 0);
	eepromStop();
	// The drive
	uint8_t p[32];
	cdSent = cdSeen = 0;
	akikoPut(0x10, SECTORS, 0xFFFFFFFF);
	akikoPut(0x14, TALK, 0xFFFFFFFF);
	cdSay((uint8_t[]) { 0x17 }, 1);
	check("whether there's a disc", cdHear(p, 21) && p[0] == 0x17 && p[1] == 1, 1);
	cdSay((uint8_t[]) { 0x24, 0, 0, 0, 0, 0, 0, 3, 0, 0, 0, 0 }, 12);
	check("to the lead-in", cdHear(p, 3) && p[0] == 0x24 && !(p[1] & 0x80), 1);
	static const uint64_t want[] = { 0x41A0010000, 0x01A1020000, 0x01A2001545, 0x4101000200, 0x0102001525 };
	unsigned found = 0;
	for (int i = 0; i < 15; i++) {
		check("a line of the contents", cdHear(p, 16) && p[0] == 6, 1);
		uint32_t const v = (uint32_t) p[5] << 24 | (uint32_t) p[10] << 16 | (uint32_t) p[11] << 8 | p[12];
		found += v == (uint32_t) want[i / 3] && p[3] == want[i / 3] >> 32;
	}
	check("each three times", found, 15);
	cdSay((uint8_t[]) { 0x32 }, 1);
	do {
		check("an answer", cdHear(p, 1) || true, 1);
	} while (p[0] != 0x32);
	cdHear(p, 2);
	akikoPut(0x20, 0x00030000, 0xFFFF0000);
	akikoPut(0x24, 0x04000000, 0xFFFFFFFF);
	cdSay((uint8_t[]) { 0x44, 0, 2, 0x10, 0, 0x15, 0x45, 0x80, 0x40, 0, 4, 0 }, 12);
	check("to read from sector 10", cdHear(p, 3) && p[0] == 0x44 && p[1] == 2, 1);
	for (int i = 0; i < 100 && !(akikoRead(&ami, 4) >> 25 & 1); i++) {
		amiRunFrame(&ami);
	}
	check("two buffers full, and then no room", akikoRead(&ami, 0x20) >> 16, 0);
	check("numbered", ami.chip[SECTORS + 3] << 8 | ami.chip[SECTORS + 0x1003], 1);
	check("with what's on the disc", ami.chip[SECTORS + 16] << 8 | ami.chip[SECTORS + 0x1000 + 2351], 26 << 8 | (uint8_t) (11 + 2351));
	akikoPut(0x20, 0x00040000, 0xFFFF0000);
	check("a buffer more", akikoRead(&ami, 0x20) >> 16, 4);
	check("the interrupt let go", akikoRead(&ami, 4) >> 25 & 3, 0);
	// Sound, from two sectors before its end
	akikoPut(0x24, 0x80000000, 0xFFFFFFFF);
	cdSay((uint8_t[]) { 0x54, 0, 0x15, 0x43, 0, 0x15, 0x45, 0, 0, 0, 4, 0 }, 12);
	check("to play", cdHear(p, 3) && p[0] == 0x54 && p[1] & 8, 1);
	int loudest = 0;
	amiWrite(&ami, 0xBFE200, 3, 0, 1);
	amiWrite(&ami, 0xBFE000, 1, 0, 1);   // (the ROM here has put it low)
	akikoPut(0x1C, (uint8_t) (cdSeen + 3), 0xFF);
	for (int i = 0; i < 100 && !(akikoRead(&ami, 4) >> 28 & 1); i++) {
		amiRunFrame(&ami);
		for (int n = 0; n < ami.soundFrames * 2; n++) {
			loudest = ami.samples[n] > loudest ? ami.samples[n] : loudest;
		}
	}
	check("it's heard", loudest, 0x1000 * 3 / 4);
	check("with its subcode", akikoRead(&ami, 4) >> 31, 1);
	check("and told of at its end", cdHear(p, 3) && p[0] == 4 && !(p[1] & 0x78), 1);
	// Another driver takes over
	akikoPut(0x1C, 0, 0xFF00FF);
	akikoPut(0x14, TALK, 0xFFFFFFFF);
	check("a new place to talk, from its start", akikoRead(&ami, 0x18) & 0xFFFF00, 0);
	cdSent = cdSeen = 0;
	ami.chip[TALK + 0x200] = 0;
	frames(1);
	cdSay((uint8_t[]) { 0x17 }, 1);
	check("and nothing from before goes to the drive", cdHear(p, 21) && p[0] == 0x17, 1);
	// The pads
	ami.input.pads = true;
	ami.input.lines[1] = AMI_FIRE;
	ami.input.pad[1] = AMI_PLAY;
	amiWrite(&ami, 0xBFE200, 0x83, 0, 1);
	amiWrite(&ami, 0xBFE000, 0x81, 0, 1);
	amiWrite(&ami, 0xDFF034, 0x2000, 1, 1);
	unsigned sent = 0;
	for (int i = 0; i < 9; i++) {
		sent = sent << 1 | (amiRead(&ami, 0xDFF016, 1, 1) >> 14 & 1);
		amiWrite(&ami, 0xBFE000, 0x01, 0, 1);
		amiWrite(&ami, 0xBFE000, 0x81, 0, 1);
	}
	check("a pad's buttons, red and play down", sent, 0x17A & 0x1FF);
	ami.input = (struct AmiInput) { 0 };
	amiDisc(&ami, NULL);
	check("the lid opened", cdHear(p, 3) && p[0] == 0x0A && !p[1], 1);
	ami.model = AMI_A500;
	amiPower(&ami);
	frames(1);
}

// AGA: the A1200's chips. The fetches' words are vAmigaTS's fmode01 to 11o, by its photos of one
static void aga(void) {
	amiPower(&ami);
	check("the A500's CIAs carry late", ami.m.cia[0].carryAtOnce | ami.m.cia[1].carryAtOnce, 0);
	ami.model = AMI_A1200;
	amiPower(&ami);
	check("the A1200's don't", ami.m.cia[0].carryAtOnce & ami.m.cia[1].carryAtOnce, 1);
	amiPower(&ami);
	frames(1);
	check("Alice's number, which some games want", amiRead(&ami, 0xDFF004, 1, 1) & 0x7F00, 0x2300);
	check("Lisa's number", amiRead(&ami, 0xDFF07C, 1, 1), 0x00F8);
	static const uint16_t set[][2] = { { 0x08E, 0x2C81 }, { 0x090, 0x2CC1 }, { 0x092, 0x38 }, { 0x094, 0xD0 }, { 0x108, 0 }, { 0x10A, 0 }, { 0x102, 0 } };
	// (Each is a line's last: 40 bytes from its start, less the fetch's own)
	static const struct { uint16_t mode, from; uint64_t want; } fetches[] = {
		{ 0, 2, UINT64_C(0x1111000000000000) }, { 1, 0, UINT64_C(0x3333444400000000) }, { 1, 2, UINT64_C(0x4444444400000000) },
		{ 2, 0, UINT64_C(0x3333333300000000) }, { 3, 0, UINT64_C(0x1111222233334444) }, { 3, 2, UINT64_C(0x2222222244444444) },
		{ 3, 4, UINT64_C(0x3333444433334444) }, { 3, 6, UINT64_C(0x4444444444444444) },
	};
	for (unsigned i = 0; i < sizeof(fetches) / sizeof(*fetches); i++) {
		uint16_t const list[] = { 0x00E0, 2, 0x00E2, fetches[i].from };
		copperList(list, 4);
		for (uint32_t n = 0; n < 0x8000; n += 2) {
			amiWrite(&ami, 0x20000 + n, (n >> 1 & 3) * 0x1111 + 0x1111, 1, 1);
		}
		for (unsigned n = 0; n < sizeof(set) / sizeof(*set); n++) {
			amiWrite(&ami, 0xDFF000 + set[n][0], set[n][1], 1, 1);
		}
		amiWrite(&ami, 0xDFF1FC, fetches[i].mode, 1, 1);
		amiWrite(&ami, 0xDFF100, 0x1200, 1, 1);
		amiWrite(&ami, 0xDFF096, 0x8380, 1, 1);
		frames(2);
		char what[48];
		snprintf(what, sizeof(what), "a fetch, FMODE %d from %d", fetches[i].mode, fetches[i].from);
		check(what, (long long) ami.m.chips.lisa.planes[0], (long long) fetches[i].want);
	}
	// Colours: bank 2's fourth, first all of it and then the low halves
	amiWrite(&ami, 0xDFF106, 0x4000, 1, 1);
	amiWrite(&ami, 0xDFF186, 0x0123, 1, 1);
	check("a colour's high halves are its low ones too", ami.m.chips.lisa.color[67], 0x112233);
	amiWrite(&ami, 0xDFF106, 0x4200, 1, 1);
	amiWrite(&ami, 0xDFF186, 0x0456, 1, 1);
	check("until those are written", ami.m.chips.lisa.color[67], 0x142536);
	amiWrite(&ami, 0xDFF104, 0x0100, 1, 1);
	check("a colour read, its low halves", amiRead(&ami, 0xDFF186, 1, 1), 0x456);
	amiWrite(&ami, 0xDFF106, 0x4000, 1, 1);
	check("and its high ones", amiRead(&ami, 0xDFF186, 1, 1), 0x123);
	amiWrite(&ami, 0xDFF186, 0x0FFF, 1, 1);
	amiWrite(&ami, 0xDFF104, 0, 1, 1);
	check("and not written meanwhile", ami.m.chips.lisa.color[67], 0x142536);
	// The mask on the colours' numbers: in the window, not in the border
	static const uint16_t masked[] = { 0x0106, 0, 0x0180, 0x0F00, 0x0184, 0x000F, 0x010C, 0x0211, 0x0100, 0x1200, 0x00E0, 3, 0x00E2, 0 };
	copperList(masked, 14);
	for (unsigned n = 0; n < sizeof(set) / sizeof(*set); n++) {
		amiWrite(&ami, 0xDFF000 + set[n][0], set[n][1], 1, 1);
	}
	amiWrite(&ami, 0xDFF096, 0x8380, 1, 1);
	frames(2);
	const uint32_t* const line = ami.picture + (0x90 - 25) * 2 * AMI_WIDTH;
	check("the border without BPLCON4's mask", line[4], 0xFF0000);
	check("and the window with it", line[AMI_WIDTH / 2], 0x0000FF);
	amiWrite(&ami, 0xDFF096, 0x0380, 1, 1);
	ami.model = AMI_A500;
	amiPower(&ami);
	frames(1);
}

// The battery clock: a register every four bytes, on the low half of the bus
static int battery(int n) { return amiRead(&ami, 0xDC0000 + 4 * (uint32_t) n, 0, 1) & 15; }
static void batteryClock(void) {
	ami.startTime = INT64_C(9854) * 86400 + 86399;   // the last second of 2026-12-24
	ami.model = AMI_A500PLUS;
	amiPower(&ami);
	check("the battery clock's day", battery(7) * 10 + battery(6), 24);
	frames(49);
	check("not yet a second later", battery(0), 9);
	frames(1);
	check("a second later", battery(1) * 10 + battery(0), 0);
	check("the next day", battery(7) * 10 + battery(6), 25);
	amiWrite(&ami, 0xDC0028, 7, 0, 1);
	check("its year set", battery(10), 7);
	amiReset(&ami);
	check("and kept in a reset", battery(10), 7);
	ami.model = AMI_A500;
	amiPower(&ami);
	check("the memory expansion's", battery(7) * 10 + battery(6), 24);
	ami.unexpanded = true;
	amiPower(&ami);
	check("none without it", battery(7) * 10 + battery(6), 165);
	ami.unexpanded = false;
	ami.model = AMI_A600;
	amiPower(&ami);
	check("nor in an A600", battery(7) * 10 + battery(6), 165);
	ami.model = AMI_A500;
	ami.startTime = 0;
	amiPower(&ami);
	frames(1);
}

static void eventCounts(void) {
	amiPower(&ami);
	frames(2);
	uint32_t const counters[2] = { 0xBFE801, 0xBFD800 };
	for (int n = 0; n < 2; n++) {
		while ((amiRead(&ami, 0xDFF004, 1, 1) & 1) || amiRead(&ami, 0xDFF006, 1, 1) >> 8 != (n ? 0x40 : 2)) {
		}
		uint16_t const was = amiRead(&ami, counters[n], n, !n);
		while (amiRead(&ami, counters[n], n, !n) == was) {
		}
		uint16_t const at = amiRead(&ami, 0xDFF006, 1, 1);
		check(n ? "the line CIA B counts in" : "the line CIA A counts in", at >> 8, n ? 0x40 : 5);
		check("and where", (at & 0xFF) >= (n ? 82 : 179) && (at & 0xFF) < (n ? 82 : 179) + 20, 1);
	}
}

// The motor's line as a drive is selected: low before the write, after it, both or neither
static void motorLine(void) {
	static const struct { uint8_t before, with; bool on; } cases[] = { { 0x7F, 0x77, 1 }, { 0x7F, 0xF7, 1 }, { 0xFF, 0x77, 1 }, { 0xFF, 0xF7, 0 } };
	for (int i = 0; i < 4; i++) {
		amiPower(&ami);
		amiWrite(&ami, 0xBFD300, 0xFF00, 1, 0);
		amiWrite(&ami, 0xBFD100, 0xFF00, 1, 0);
		amiWrite(&ami, 0xBFD100, (uint16_t) (cases[i].before << 8), 1, 0);
		amiWrite(&ami, 0xBFD100, (uint16_t) (cases[i].with << 8), 1, 0);
		check("the motor", ami.m.chips.drive[0].motor, cases[i].on);
	}
}

// --- Hard disks

static uint8_t ideGet(int reg) { return (uint8_t) (amiRead(&ami, 0xDA0000 + 4 * reg, 1, 0) >> 8); }
static void idePut(int reg, uint8_t v) { amiWrite(&ami, 0xDA0000 + 4 * reg, (uint16_t) (v << 8), 1, 0); }
static void ideWait(void) {
	for (int i = 0; i < 1000 && ideGet(7) & 0x80; i++) {
		ami.m.clock += 454;
	}
}
static void ideSet(uint32_t sector, int count) {
	idePut(2, (uint8_t) count);
	idePut(3, (uint8_t) sector);
	idePut(4, (uint8_t) (sector >> 8));
	idePut(5, (uint8_t) (sector >> 16));
	idePut(6, 0x40);
}
static void ideSectorPut(uint32_t sector, const uint8_t* data) {
	ideSet(sector, 1);
	idePut(7, 0x30);
	for (int i = 0; i < 512; i += 2) {
		amiWrite(&ami, 0xDA0000, (uint16_t) (data[i] << 8 | data[i + 1]), 1, 1);
	}
	ideWait();
}

static uint8_t lhaData[1 << 18];
static size_t lhaSize;
static void lhaAdd(const char* folder, const char* name, const uint8_t* data, size_t size) {
	uint8_t* const p = lhaData + lhaSize;
	size_t const n = strlen(name), f = strlen(folder);
	unsigned crc = 0, sum = 0;
	for (size_t i = 0; i < size; i++) {
		crc ^= data[i];
		for (int b = 0; b < 8; b++) {
			crc = crc >> 1 ^ (crc & 1 ? 0xA001 : 0);
		}
	}
	size_t const extra = f + 3, all = size + extra;
	memset(p, 0, 27 + n);
	p[0] = (uint8_t) (25 + n);
	memcpy(p + 2, "-lh0-", 5);
	for (int i = 0; i < 4; i++) {
		p[7 + i] = (uint8_t) (all >> 8 * i);
		p[11 + i] = (uint8_t) (size >> 8 * i);
	}
	p[19] = 0x20, p[20] = 1, p[21] = (uint8_t) n;
	memcpy(p + 22, name, n);
	p[22 + n] = (uint8_t) crc, p[23 + n] = (uint8_t) (crc >> 8), p[24 + n] = 'A';
	p[25 + n] = (uint8_t) extra, p[26 + n] = (uint8_t) (extra >> 8);
	for (size_t i = 2; i < 27 + n; i++) {
		sum += p[i];
	}
	p[1] = (uint8_t) sum;
	uint8_t* q = p + 27 + n;
	*q++ = 2;
	for (size_t i = 0; i < f; i++) {
		*q++ = (uint8_t) (folder[i] == '/' ? 0xFF : folder[i]);
	}
	*q++ = 0, *q++ = 0;
	memcpy(q, data, size);
	lhaSize = (size_t) (q - lhaData) + size;
	lhaData[lhaSize] = 0;
}

static bool newer;
static uint8_t* testSystem(void* with, const char* name, size_t* size) {
	(void) with;
	if (strcmp(name, "WHDLoad")) {
		return NULL;
	}
	uint8_t* const p = calloc(1, 2000);
	p[2] = 0x03, p[3] = 0xF3, p[100] = newer;
	*size = newer ? 2000 : 1000;
	return p;
}

struct Look { const char* path; uint32_t header, size; int files; };
static void look(void* with, const char* path, uint32_t header, uint32_t size) {
	struct Look* const l = with;
	l->files++;
	if (!strcmp(path, l->path)) {
		l->header = header, l->size = size;
	}
}
static const uint8_t* sectorNow(const void* with, uint32_t sector) { return ideSector(with, sector); }
// What a file on the machine's disk has, -1 for none: its first byte and its size
static long long fileNow(const struct WhdGame* g, const char* path, uint32_t* block) {
	struct HardView const v = { sectorNow, &ami, g->disk.volume, g->disk.blocks, g->disk.root, g->touched };
	struct Look l = { .path = path };
	hardFiles(&v, look, &l);
	if (!l.header) {
		return -1;
	}
	uint8_t* const data = malloc(l.size + 1);
	long long const v0 = hardRead(&v, l.header, data, l.size) ? (long long) data[l.size - 1] << 32 | l.size : -2;
	free(data);
	if (block) {
		const uint8_t* const b = ideSector(&ami, g->disk.volume + l.header);
		*block = g->disk.volume + ((uint32_t) b[308] << 24 | (uint32_t) b[309] << 16 | (uint32_t) b[310] << 8 | b[311]);
	}
	return v0;
}

static size_t iconPut(uint8_t* p, size_t at, const char* text) {
	size_t const n = strlen(text) + 1;
	p[at] = p[at + 1] = 0, p[at + 2] = (uint8_t) (n >> 8), p[at + 3] = (uint8_t) n;
	memcpy(p + at + 4, text, n);
	return at + 4 + n;
}

static void hardGames(void) {
	static uint8_t big[60001], icon[1000];
	static const char* const types[] = { "Slave=a name of more than thirty letters.slave", "(PAL)", "NTSC", "Custom1=$10", "QuitKey=$45", "Data=in \"it\"" };
	memset(big, 7, sizeof(big));
	// An icon with a window, a picture of 17 by 3 in two planes, and a program to open
	icon[0] = 0xE3, icon[1] = 0x10;
	icon[25] = icon[53] = icon[57] = icon[69] = 1;
	size_t at = 78 + 56;
	icon[at + 5] = 17, icon[at + 7] = 3, icon[at + 9] = 2, icon[at + 13] = 1;
	at = iconPut(icon, at + 20 + 4 * 3 * 2, "C:WHDLoad");
	icon[at + 3] = 4 * 7;
	at += 4;
	for (int i = 0; i < 6; i++) {
		at = iconPut(icon, at, types[i]);
	}
	lhaSize = 0;
	lhaAdd("Game/", "another.slave", big, 10);
	lhaAdd("Game/", "Game.info", icon, at);
	lhaAdd("Game/", "a name of more than thirty letters.slave", big, 20);
	lhaAdd("Game/data/", "big", big, sizeof(big));
	static struct WhdGame g;
	check("a hard-disk game", whdMake(&g, lhaData, lhaSize, testSystem, NULL, NULL, 0), 1);
	check("its slave", strcmp(g.slave, "Game/a name of more than thirty letters.slave"), 0);
	check("its options", strcmp(g.options, " NTSC Custom1=\"16\" Data=\"in *\"it*\"\""), 0);
	check("its machine", g.region, WHD_NTSC);
	check("nothing's stored yet", g.stored, 0);

	int const model = ami.model;
	ami.model = AMI_A600;
	ami.fastSize = 1 << 20;
	whdStart(&g, &ami);
	amiPower(&ami);
	check("a file on its disk", fileNow(&g, "Game/data/big", NULL), 7ll << 32 | sizeof(big));
	check("a name cut to thirty", fileNow(&g, "Game/a name of more than thirty lett", NULL), -1);
	check("and what's left of it", fileNow(&g, "Game/a name of more than thirty let", NULL), 7ll << 32 | 20);
	size_t size = 0;
	check("no saves with nothing written", whdSaves(&g, &ami, &size) == NULL, 1);

	// The disk through its registers
	idePut(2, 1);
	idePut(6, 0);
	idePut(7, 0xEC);
	ideWait();
	check("the disk has something", ideGet(7), 0x58);
	uint16_t words[256];
	for (int i = 0; i < 256; i++) {
		words[i] = amiRead(&ami, 0xDA0000, 1, 1);
	}
	check("and then no more", ideGet(7), 0x50);
	check("its size", (words[60] >> 8 | (words[60] & 0xFF) << 8) | (words[61] >> 8 | (words[61] & 0xFF) << 8) << 16, g.disk.sectors);
	ideSet(0, 1);
	idePut(7, 0x20);
	ideWait();
	check("its first sector", amiRead(&ami, 0xDA0000, 1, 1) << 16 | amiRead(&ami, 0xDA0000, 1, 1), 0x5244534B);
	ideSet(g.disk.sectors, 1);
	idePut(7, 0x20);
	ideWait();
	check("one past its end", ideGet(7) << 8 | ideGet(1), 0x5110);
	int number = 0;
	amiWrite(&ami, 0xDE1000, 0, 1, 0);
	for (int i = 0; i < 8; i++) {
		number = number << 1 | amiRead(&ami, 0xDE1000, 1, 0) >> 15;
	}
	check("Gayle's number", number, 0xD0);

	// The board of memory
	check("the board", amiRead(&ami, 0xE80000, 1, 1) >> 12, 0xE);
	check("its size", amiRead(&ami, 0xE80002, 1, 1) >> 12, 5);
	amiWrite(&ami, 0xE8004A, 0x0000, 1, 0);
	amiWrite(&ami, 0xE80048, 0x2000, 1, 0);
	amiWrite(&ami, 0x2FFFFE, 0x5678, 1, 1);
	check("its memory", amiRead(&ami, 0x2FFFFE, 1, 1), 0x5678);
	check("and none after it", amiRead(&ami, 0x300000, 1, 1) != 0x5678, 1);

	// Writing over a file's first block, a state from before that, and what's kept
	size_t const all = amiStateSize(&ami);
	uint8_t* const state = malloc(all);
	amiSaveState(&ami, state);
	uint32_t block = 0;
	fileNow(&g, "Game/data/big", &block);
	uint8_t sector[512];
	memset(sector, 9, sizeof(sector));
	ideSectorPut(block, sector);
	check("a sector written", ideSector(&ami, block)[511], 9);
	uint8_t* const saves = whdSaves(&g, &ami, &size);
	check("is kept, with its file", (long long) size, 24 + 516 + 8 + 13 + (long long) sizeof(big));
	uint8_t* const later = malloc(all);
	amiSaveState(&ami, later);
	check("the state from before", amiLoadState(&ami, state, all), 1);
	check("takes it back", ideSector(&ami, block)[511], 7);
	uint64_t const id = g.id;
	amiHard(&ami, NULL, 0, NULL, 0);
	whdFree(&g);

	check("the game again", whdMake(&g, lhaData, lhaSize, testSystem, NULL, saves, size), 1);
	check("on the same disk", g.id == id, 1);
	whdStart(&g, &ami);
	amiPower(&ami);
	check("with what was written", ideSector(&ami, block)[511], 9);
	check("a state from the time before", amiLoadState(&ami, later, all), 1);
	check("still with it", ideSector(&ami, block)[511], 9);
	size_t again = 0;
	uint8_t* const same = whdSaves(&g, &ami, &again);
	check("which is kept the same", again == size && !memcmp(same, saves, size), 1);
	free(same);
	// More than the states have room for
	for (uint32_t i = 0; i < IDE_KEPT + 10; i++) {
		sector[0] = (uint8_t) i;
		ideStore(&ami, 1000 + i, sector);
	}
	check("what's too much goes on the disk", ideSector(&ami, 1000 + IDE_KEPT + 9)[0] == (uint8_t) (IDE_KEPT + 9) && ami.kept.count == IDE_KEPT, 1);
	amiHard(&ami, NULL, 0, NULL, 0);
	whdFree(&g);

	newer = true;
	check("with another WHDLoad", whdMake(&g, lhaData, lhaSize, testSystem, NULL, saves, size), 1);
	check("it's another disk", g.id != id, 1);
	whdStart(&g, &ami);
	amiPower(&ami);
	fileNow(&g, "Game/data/big", &block);
	check("with the file as it was saved", ideSector(&ami, block)[511], 9);
	check("and no state of the other's", amiLoadState(&ami, later, all), 0);
	amiHard(&ami, NULL, 0, NULL, 0);
	whdFree(&g);
	newer = false;

	// An archive with an intro, the game and its setup: the game first, one disk for all, and another one chosen
	static uint8_t icons[3][300];
	static const char* const named[] = { "Intro.info", "GameSetup.info", "Game.info" };
	static const char* const theirs[] = { "NTSC", "Custom1=1", "Custom1=2" };
	static uint8_t other[sizeof(lhaData)];
	size_t const kept = lhaSize;
	memcpy(other, lhaData, sizeof(other));
	lhaSize = 0;
	for (int i = 0; i < 3; i++) {
		memcpy(icons[i], icon, 78 + 56);
		size_t to = iconPut(icons[i], 78 + 56 + 20 + 4 * 3 * 2, "C:WHDLoad");
		memcpy(icons[i] + 78 + 56, icon + 78 + 56, 20);
		icons[i][to + 3] = 4 * 3;
		to = iconPut(icons[i], to + 4, "Slave=game.slave");
		to = iconPut(icons[i], to, theirs[i]);
		lhaAdd("Game/", named[i], icons[i], to);
	}
	lhaAdd("Game/", "Game.slave", big, 20);
	check("a game with more programs", whdMake(&g, lhaData, lhaSize, testSystem, NULL, NULL, 0) && g.programCount == 3, 1);
	if (g.programCount == 3) {
		check("the game's own first", !strcmp(g.programs[0].name, "Game") && !strcmp(g.programs[1].name, "Intro") && !strcmp(g.programs[2].name, "GameSetup"), 1);
		check("starts with it", strcmp(g.options, " Custom1=\"2\""), 0);
		uint8_t* const says = g.disk.data + (size_t) g.startAt * 512;
		static const char wanted[] = "CD \"DH0:Game\"\nC:WHDLoad \"Game.slave\" PRELOAD Custom1=\"1\"\n\n";
		check("what starts it", g.startAt && !memcmp(says, g.programs[0].start, strlen(g.programs[0].start)), 1);
		whdChoose(&g, 2);
		check("the setup's", memcmp(says, wanted, sizeof(wanted) - 1), 0);
		whdChoose(&g, 1);
		check("the intro's machine", g.region, WHD_NTSC);
		whdChoose(&g, 3);
		check("there's no fourth", g.region, WHD_NTSC);
	}
	whdFree(&g);
	// A file packed with XPK, which WHDLoad would stop at when it reads them all before the start
	static const uint8_t packed[] = "XPKF and so on";
	lhaAdd("Game/", "packed", packed, sizeof(packed));
	check("a game with a packed file", whdMake(&g, lhaData, lhaSize, testSystem, NULL, NULL, 0), 1);
	whdChoose(&g, 1);
	check("isn't read before the start", g.startAt && !strstr((const char*) g.disk.data + (size_t) g.startAt * 512, "PRELOAD") && strstr(g.programs[0].start, ".slave\"         "), 1);
	whdFree(&g);
	memcpy(lhaData, other, sizeof(other));
	lhaSize = kept;

	// Spoilt saves, archives and disks: whatever comes of them, nothing past their ends
	uint32_t seed = 7;
	uint8_t* const spoilt = malloc(size > lhaSize ? size : lhaSize);
	for (int i = 0; i < 120; i++) {
		bool const archive = i & 1;
		size_t const length = archive ? lhaSize : size;
		memcpy(spoilt, archive ? lhaData : saves, length);
		for (int n = 0; n < 6; n++) {
			seed = seed * 1103515245 + 12345;
			spoilt[(seed >> 8) % (n & 1 ? length : 700)] = (uint8_t) (seed >> 20);
		}
		if (whdMake(&g, archive ? spoilt : lhaData, archive ? length : lhaSize, testSystem, NULL, archive ? saves : spoilt, archive ? size : length)) {
			whdStart(&g, &ami);
			for (int n = 0; n < 60; n++) {
				seed = seed * 1103515245 + 12345;
				memset(sector, (int) (seed >> 24), sizeof(sector));
				for (int b = 3; b < 512; b += 4) {
					seed = seed * 1103515245 + 12345;
					sector[b] = (uint8_t) (seed >> 16);
				}
				ideStore(&ami, g.disk.volume + (n & 1 ? g.disk.root + (seed >> 8) % 40 : (seed >> 8) % g.disk.blocks), sector);
			}
			free(whdSaves(&g, &ami, &again));
			amiHard(&ami, NULL, 0, NULL, 0);
			whdFree(&g);
		}
	}
	lhaSize = 0;
	lhaAdd("Game/", "readme", big, 10);
	check("an archive with no game", whdMake(&g, lhaData, lhaSize, testSystem, NULL, NULL, 0) || !g.problem, 0);
	free(spoilt);
	free(state);
	free(later);
	free(saves);
	ami.fastSize = 0;
	ami.model = model;
}

int main(void) {
	static uint8_t rom[AMI_ROM_SIZE / 2];
	static const uint16_t program[] = {
		0x0007, 0xFFF0, 0x00FC, 0x0008,                   // the stack, and the start
		0x13FC, 0x0003, 0x00BF, 0xE201,                   // move.b #3,$bfe201: the port's low bits are outputs
		0x13FC, 0x0002, 0x00BF, 0xE001,                   // move.b #2,$bfe001: the ROM off address 0
		0x33FC, 0x1234, 0x0000, 0x0100,                   // move.w #$1234,$100
		0x3039, 0x0000, 0x0100,                           // move.w $100,d0
		0x33C0, 0x00C0, 0x0002,                           // move.w d0,$c00002
		0x33FC, 0x0F80, 0x00DF, 0xF180,                   // move.w #$f80,$dff180
		0x5279, 0x0000, 0x0200,                           // loop: addq.w #1,$200
		0x60F8,                                           // bra loop
	};
	for (size_t i = 0; i < sizeof(program) / sizeof(*program); i++) {
		rom[i * 2] = (uint8_t) (program[i] >> 8);
		rom[i * 2 + 1] = (uint8_t) program[i];
	}
	check("a ROM of another size", amiSetRom(&ami, rom, 1000), 0);
	check("the ROM", amiSetRom(&ami, rom, sizeof(rom)), 1);
	amiPower(&ami);
	check("the ROM is at 0", amiRead(&ami, 0, 1, 1) << 16 | amiRead(&ami, 2, 1, 1), 0x7FFF0);
	amiRunFrame(&ami);
	check("memory is at 0 now", amiRead(&ami, 0x100, 1, 1), 0x1234);
	check("and at 512 KB again", amiRead(&ami, 0x80100, 1, 1), 0x1234);
	check("the slow memory", amiRead(&ami, 0xC00002, 1, 1), 0x1234);
	check("the background", ami.picture[AMI_WIDTH * 300 + 50], 0xFF8800);
	check("a frame's clocks", (long long) ami.m.frameEnd, 2 * 227 * 313);
	check("a frame's sound", ami.soundFrames, 961);
	int const counted = amiRead(&ami, 0x200, 1, 1);
	amiRunFrame(&ami);
	check("the program goes on", amiRead(&ami, 0x200, 1, 1) > counted, 1);

	size_t const size = amiStateSize(&ami);
	uint8_t* const state = malloc(size);
	uint8_t* const again = malloc(size);
	amiSaveState(&ami, state);
	amiRunFrame(&ami);
	amiSaveState(&ami, again);
	check("a state loads", amiLoadState(&ami, state, size), 1);
	amiRunFrame(&ami);
	uint8_t* const third = malloc(size);
	amiSaveState(&ami, third);
	size_t differs = 0;
	while (differs < size && again[differs] == third[differs]) {
		differs++;
	}
	check("and plays on the same, up to its end", (long long) differs, (long long) size);
	check("a short one doesn't", amiLoadState(&ami, state, size - 1), 0);
	// (A blitter that keeps the bus holds an instruction up well past the frame's end)
	amiLoadState(&ami, state, size);
	uint64_t const late = ami.m.clock = ami.m.frameEnd + 200000;
	ami.m.chips.clock = late / 2;
	amiSaveState(&ami, again);
	check("one from an instruction held up long loads", amiLoadState(&ami, again, size), 1);
	check("and the time is as it was", (long long) (ami.m.clock - late), 0);
	uint32_t seed = 1;
	for (int i = 0; i < 300; i++) {
		memcpy(again, state, size);
		for (int n = 0; n < 8; n++) {
			seed = seed * 1103515245 + 12345;
			again[16 + (seed >> 8) % offsetof(struct AmiState, written)] = (uint8_t) (seed >> 20);
		}
		if (amiLoadState(&ami, again, size)) {
			amiRunFrame(&ami);
		}
	}
	copperRead();
	windowWhole();
	lineEnd();
	busWord();
	planeSlots();
	copperSkip();
	deniseWrites();
	collisions();
	looks();
	spriteControl();
	serial();
	ecs();
	aga();
	cd32();
	cdtv();
	batteryClock();
	eventCounts();
	motorLine();
	ami.unexpanded = true;
	amiPower(&ami);
	frames(1);
	amiWrite(&ami, 0xC00002, 0x1234, 1, 1);
	check("no slow memory without the expansion", amiRead(&ami, 0xC00002, 1, 1) != 0x1234, 1);
	check("nor a state from one with it", amiLoadState(&ami, state, size), 0);
	ami.unexpanded = false;
	input();
	disk();
	trace();
	addressErrors();
	hardGames();
	free(state);
	free(again);
	free(third);
	printf("%d checks, %d failures\n", checks, failures);
	return failures != 0;
}
