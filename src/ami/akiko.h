/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef AMI_AKIKO_H
#define AMI_AKIKO_H

// The CD32's Akiko: its CD drive, the memory its games save in, and the register that turns bytes into bitplanes.

#include "cdutil.h"

#include <stdbool.h>
#include <stdint.h>

enum { AKIKO_NVRAM = 1024, CD_SECTOR = 2352, CD_SUBCODE = 96 };

// A disc, the caller's: a sector and its subcode, P to W together in each byte
struct AmiDisc {
	struct Toc toc;
	bool (*read)(void* with, int32_t lba, uint8_t* sector, uint8_t* subcode);   // either may be NULL
	void* with;
};

// What a save state holds of it. The times are colour clocks
struct AmiAkiko {
	uint64_t sendAt, answerAt;       // when the next byte goes to the drive, and when one comes from it
	uint64_t sectorAt, lidAt;        // when the head is past the next sector, and when a changed disc is told of
	uint32_t sectorRest;             // the part of a clock
	uint32_t status, enable, control;   // $B80004, $B80008, $B80024
	uint32_t data, commands;         // where in memory the sectors go, and what's said to and by the drive
	int32_t at, end;                 // the drive's: the sector it's at, and the one it stops before
	int32_t heard;                   // the sector of sound that's playing
	int32_t phase;                   // and how far, in 48,000ths of a sample
	uint32_t chunky[8];
	uint16_t wanted;                 // a bit for each of the 16 buffers that's free for a sector
	uint16_t tocAt;
	uint8_t sent, sendTo;            // how far the commands have been read, and up to where they're there
	uint8_t answered, answerTo;      // how far the answers have been written, and where that asks for an interrupt
	uint8_t subcode;                 // how far the subcode has
	uint8_t counter;                 // the sectors since the reading began
	uint8_t command[16], commandSize;
	uint8_t answers[256], answerIn, answerOut;   // on their way from the drive
	uint8_t state, what, scan, twice;
	uint8_t present;                 // whether the drive has told of a disc
	uint8_t playing;                 // sound: heard is a sector of it
	uint8_t chunkyIn, planarOut;
	uint8_t uncovered;               // the ROM has left the memory at 0, for good
	// The saved memory, an EEPROM on two wires
	uint8_t scl, sda, sclOut, sdaOut;   // the lines, each out where Akiko drives it
	uint8_t romState, romBits, romShift, romLow, romRead;
	uint16_t romAt;
	uint8_t nvram[AKIKO_NVRAM];
};

struct Ami;
void akikoPower(struct Ami* ami);
void akikoReset(struct Ami* ami);                    // all but what's saved
void akikoRun(struct Ami* ami);                      // to the present, from ciasRun
uint64_t akikoNext(const struct Ami* ami);           // the colour clock it next needs that
bool akikoAsks(const struct Ami* ami);               // for its interrupt
uint32_t akikoRead(struct Ami* ami, uint32_t reg);
void akikoWrite(struct Ami* ami, uint32_t reg, uint32_t data, uint32_t mask);
void akikoSound(struct Ami* ami, int32_t* sample);   // adds the CD's next sample to a pair
void akikoDisc(struct Ami* ami);                     // the disc was changed
void akikoLoaded(struct Ami* ami);

#endif
