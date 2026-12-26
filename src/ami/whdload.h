/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef AMI_WHDLOAD_H
#define AMI_WHDLOAD_H

// A hard-disk game's archive made into a disk that starts it with WHDLoad, which the player has in the system folder
// with the Kickstarts some games ask for; and what the game writes there, to keep and put back.

#include "ami.h"
#include "hard.h"

struct WhdGame {
	struct AmiHard disk;
	uint8_t* touched;              // a bit for each sector that's written since
	struct WhdFile { char* path; uint32_t header, size; bool kept, seen; }* files;   // those it was made with; kept: saved before
	size_t count, room;
	uint64_t id;                   // the disk as it was made
	uint8_t* sectors;              // and what was written on it before: each one's number and contents
	uint32_t stored;
	enum WhdRegion { WHD_ANY, WHD_PAL, WHD_NTSC } region;   // the machine its icon asks for: WHDLoad can't change it
	const char* problem;           // why whdMake failed
	char slave[HARD_PATH], options[HARD_PATH];   // those of the program it starts with
	// All that the archive has icons for, that one first, when there are more: an intro, a data disk, a setup. They
	// share the disk, what's saved on it and the save states
	struct WhdProgram { char name[2 * 64]; char start[512]; enum WhdRegion region; }* programs;   // (name: UTF-8)
	unsigned programCount;         // 0 when there's only one
	uint32_t startAt;              // the sector that says which to start
};

// A file of the system folder's, for the caller to free, or NULL
typedef uint8_t* (*WhdSystem)(void* with, const char* name, size_t* size);

bool whdMake(struct WhdGame* game, const uint8_t* archive, size_t size, WhdSystem system, void* with, const uint8_t* saves, size_t savesSize);
void whdStart(struct WhdGame* game, struct Ami* ami);   // gives the machine its disk, with what was written on it before
// All that's been changed on it since the archive, for the next whdMake: NULL when nothing has. The caller's to free
uint8_t* whdSaves(struct WhdGame* game, const struct Ami* ami, size_t* size);
// Which program the machine starts at its next reset, and the region it asks for
void whdChoose(struct WhdGame* game, unsigned program);
void whdFree(struct WhdGame* game);

#endif
