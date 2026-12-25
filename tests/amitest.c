/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// amitest: the machine on a small ROM made here: the ROM at address 0 until CIA A's port moves it, memory, the
// background colour, a frame's length, and save states, good and spoilt.
#define M68K_FAULTS
#include "m68k.h"
#include "ami/ami.h"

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

// AGA: the A1200's chips. The fetches' words are vAmigaTS's fmode01 to 11o, by its photos of one
static void aga(void) {
	ami.model = AMI_A1200;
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
	free(state);
	free(again);
	free(third);
	printf("%d checks, %d failures\n", checks, failures);
	return failures != 0;
}
