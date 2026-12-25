/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef AMI_IDE_H
#define AMI_IDE_H

// The hard disk's side of Gayle, in the A600 and A1200, and the ATA disk behind it.

#include <stdbool.h>
#include <stdint.h>

struct Ami;

// What's written on the disk is kept apart from it, for the save states to have. Past so many sectors it goes on the
// disk itself, and loading an older state doesn't take that back
enum { IDE_KEPT = 2048 };
struct AmiKept {
	uint64_t disk;                 // which disk it is, so that a state only goes with its own
	uint32_t count, at[IDE_KEPT];
	uint8_t data[IDE_KEPT][512];
};

enum { IDE_SECTOR = 512, IDE_MOST = 16 };   // (IDE_MOST: the sectors to an interrupt at most)

// In save states
struct AmiIde {
	uint8_t change, enable, config, told;    // Gayle's registers: told has the interrupts latched
	uint8_t identity;                        // how many bits of its number have been read
	uint8_t error, count, sector, cylinderLow, cylinderHigh, head, status, control, command;
	uint8_t line, busy;                      // the disk's interrupt line; busy: the lines until a command is done
	uint8_t multiple, sectors, heads;        // as the driver set them
	uint8_t writing;
	uint16_t left, at, size;                 // sectors to go after this block; where in the block the next word is
	uint8_t block[IDE_MOST * IDE_SECTOR];
};

void idePower(struct Ami* ami);
bool ideAt(const struct Ami* ami, uint32_t address);
uint16_t ideRead(struct Ami* ami, uint32_t address, bool upper);
void ideWrite(struct Ami* ami, uint32_t address, uint16_t data, bool upper, bool lower);
void ideLine(struct Ami* ami);               // at the start of each of the picture's lines
bool ideAsks(const struct Ami* ami);         // whether it holds the interrupt line it shares with CIA A
const uint8_t* ideSector(const struct Ami* ami, uint32_t sector);   // as it is now
void ideStore(struct Ami* ami, uint32_t sector, const uint8_t* data);
void ideLoaded(struct Ami* ami);

#endif
