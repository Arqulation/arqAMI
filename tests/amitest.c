/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// amitest: the machine on a small ROM made here: the ROM at address 0 until CIA A's port moves it, memory, the
// background colour, a frame's length, and save states, good and spoilt.
#include "ami/ami.h"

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
			again[16 + (seed >> 8) % sizeof(ami.m)] = (uint8_t) (seed >> 20);
		}
		if (amiLoadState(&ami, again, size)) {
			amiRunFrame(&ami);
		}
	}
	input();
	free(state);
	free(again);
	free(third);
	printf("%d checks, %d failures\n", checks, failures);
	return failures != 0;
}
