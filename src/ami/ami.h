/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef AMI_H
#define AMI_H

// The Amiga: one machine, with the model as a setting.

#include "disk.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum AmiModel { AMI_A500, AMI_A500PLUS, AMI_A600, AMI_A1200, AMI_CDTV, AMI_CD32, AMI_MODELS };

// The picture's dots are the high-resolution ones, two to a low-resolution one, and its lines are doubled, so
// an interlaced picture fits as it is: a colour clock is four dots.
enum {
	AMI_WIDTH = 4 * 188, AMI_HEIGHT = 2 * 288,
	AMI_LINE_CLOCKS = 227, AMI_LINES_PAL = 313, AMI_LINES_NTSC = 263,   // (colour clocks; a long field's lines)
	AMI_CHIP_MOST = 0x200000, AMI_SLOW_MOST = 0x180000, AMI_ROM_SIZE = 0x80000,
	AMI_DRIVES = 4, AMI_SOUND_MOST = 2048,
};

struct AmiModelInfo {
	const char* key;        // the option's value
	const char* name;
	uint32_t chipSize, slowSize;
	uint32_t roms[4];       // the CRC-32s of the Kickstarts it runs, the best first, 0 after the last
	bool ready;             // whether arqAMI runs it yet
};
extern const struct AmiModelInfo amiModels[AMI_MODELS];

struct Ami {
	enum AmiModel model;
	bool ntsc;
	uint8_t rom[AMI_ROM_SIZE];   // Kickstart, a 256 KB one twice over
	uint32_t romCrc;             // of the file, or of half of it when it's the same twice
	struct ArqDisk* disks[AMI_DRIVES];

	// What a save state holds. Nothing in it points outside.
	struct AmiState {
		uint64_t clock;          // the 68000's clocks since power, two to a colour clock
		uint64_t frameEnd;
		uint32_t beamLine;       // drawn up to this line
		uint16_t color0;
		uint8_t ciaPort, ciaDirection;   // CIA A's port A: bit 0 puts the ROM over the bottom of memory
		uint8_t irq;             // the level Paula asks the 68000 for, 0 for none
		uint16_t bus;            // what was last on the bus
	} m;
	uint8_t chip[AMI_CHIP_MOST], slow[AMI_SLOW_MOST];

	uint32_t picture[AMI_WIDTH * AMI_HEIGHT];   // XRGB8888
	int16_t samples[AMI_SOUND_MOST * 2];
	int soundFrames;
};

// The Kickstart, from a file's bytes: false when they aren't one's size.
bool amiSetRom(struct Ami* ami, const uint8_t* data, size_t size);
// The CRC-32 that amiModels has for a ROM file: a 256 KB one's is the same stored twice over.
uint32_t amiRomCrc(const uint8_t* data, size_t size);
// Puts a disk in a drive (NULL takes it out); it belongs to the machine from then on.
void amiInsert(struct Ami* ami, int drive, struct ArqDisk* disk);
void amiPower(struct Ami* ami);
void amiRunFrame(struct Ami* ami);
double amiClockHz(const struct Ami* ami);
double amiFps(const struct Ami* ami);
enum { AMI_SOUND_HZ = 48000 };

size_t amiStateSize(const struct Ami* ami);
bool amiSaveState(const struct Ami* ami, void* out);
bool amiLoadState(struct Ami* ami, const void* in, size_t size);

// The 68000 (cpu.c)
void amiCpuPower(struct Ami* ami);
void amiCpuReset(void);
void amiCpuRun(void);             // until m.frameEnd
uint32_t amiCpuPc(void);
size_t amiCpuStateSize(void);
void amiCpuStateSave(uint8_t* out);
void amiCpuStateLoad(const uint8_t* in);
// Its bus (ami.c): address below 0x1000000 and even
uint16_t amiRead(struct Ami* ami, uint32_t address, bool upper, bool lower);
void amiWrite(struct Ami* ami, uint32_t address, uint16_t data, bool upper, bool lower);

#endif
