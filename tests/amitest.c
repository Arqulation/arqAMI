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
			again[16 + (seed >> 8) % 300] = (uint8_t) (seed >> 20);
		}
		if (amiLoadState(&ami, again, size)) {
			amiRunFrame(&ami);
		}
	}
	free(state);
	free(again);
	free(third);
	printf("%d checks, %d failures\n", checks, failures);
	return failures != 0;
}
