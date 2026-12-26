/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef AMI_H
#define AMI_H

// The Amiga: one machine, with the model as a setting.

#include "akiko.h"
#include "cdtv.h"
#include "chips.h"
#include "cia.h"
#include "disk.h"
#include "ide.h"
#include "msm6242.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum AmiModel { AMI_A500, AMI_A500PLUS, AMI_A600, AMI_A1200, AMI_CDTV, AMI_CD32, AMI_MODELS };

// The picture's dots are the high-resolution ones, two to a low-resolution one, and its lines are doubled, so
// an interlaced picture fits as it is: a colour clock is four dots.
enum {
	AMI_WIDTH = 4 * 188, AMI_HEIGHT = 2 * 288,
	AMI_LINE_CLOCKS = 227, AMI_LINES_PAL = 313, AMI_LINES_NTSC = 263,   // (colour clocks; a long field's lines)
	AMI_CHIP_MOST = 0x200000, AMI_SLOW_MOST = 0x180000, AMI_ROM_SIZE = 0x80000, AMI_FAST_MOST = 0x800000,
	AMI_WRITTEN_MOST = 7168,   // (words: more than a turn of the disk)
	AMI_DRIVES = 4, AMI_SOUND_MOST = 2048,
};

// A port's lines, for a joystick or the mouse: FIRE is the mouse's left button and SECOND its right
enum { AMI_UP = 1, AMI_DOWN = 2, AMI_LEFT = 4, AMI_RIGHT = 8, AMI_FIRE = 16, AMI_SECOND = 32, AMI_THIRD = 64 };
enum AmiPort { AMI_PORT_AUTO, AMI_PORT_MOUSE, AMI_PORT_JOYSTICK };   // what's in port 1; auto: the one last used

// The CD32 pad's other buttons; its red one is FIRE and its blue one SECOND
enum { AMI_YELLOW = 1, AMI_GREEN = 2, AMI_FORWARD = 4, AMI_REVERSE = 8, AMI_PLAY = 16 };

struct AmiInput {
	uint8_t keys[16];            // a bit for each key held, by its raw code
	uint8_t lines[2];            // port 1's, the mouse's, and port 2's, the joystick's
	uint8_t pad[2];              // the pads' other buttons
	bool pads;                   // the CD32's pads are plugged in, not joysticks
	int mouseX, mouseY;          // how far it moved, right and down
	enum AmiPort port;
};

struct AmiModelInfo {
	const char* key;        // the option's value
	const char* name;
	enum AmiChipSet { AMI_OCS, AMI_ECS, AMI_AGA } chipSet;
	uint32_t chipSize, slowSize;
	uint32_t roms[4];       // the CRC-32s of the Kickstarts it runs, the best first, 0 after the last
	uint32_t extended;      // and of the ROM it has besides, or 0
	bool ready;             // whether arqAMI runs it yet
};
extern const struct AmiModelInfo amiModels[AMI_MODELS];

enum { AMI_IRQ_MOST = 4 };   // the changes of interrupt level that can be on their way at once

struct Ami {
	enum AmiModel model;
	bool ntsc;
	uint8_t rom[AMI_ROM_SIZE];   // Kickstart, a 256 KB one twice over
	uint8_t extended[AMI_ROM_SIZE];   // the CD32's other ROM, at $E00000, or the CDTV's, at $F00000 and twice over
	uint32_t romCrc;             // of the file, or of half of it when it's the same twice
	struct ArqDisk* disks[AMI_DRIVES];
	const struct AmiDisc* disc;  // the CD (amiDisc)
	int drives;                  // how many are plugged in
	uint8_t* hard;               // the hard disk's sectors (amiHard)
	uint32_t hardSectors;
	uint8_t* hardTouched;        // a bit for each that has been written, the caller's too, or NULL
	uint32_t hardWrites;         // goes up with every one that's written
	uint32_t fastSize;           // an expansion board's memory, 0 for none or 1, 2, 4 or 8 MB; set before power
	bool unexpanded;             // without the slow memory, for the games it upsets; set before power
	bool alone;                  // draws on the machine's own core, not on a second one
	int64_t startTime;           // the battery clock's at power: seconds since 2000 began, where the player is
	struct AmiInput input;       // set before each frame

	// What a save state holds. Nothing in it points outside.
	struct AmiState {
		uint64_t clock;          // the 68000's clocks since power, two to a colour clock
		uint64_t frameEnd;
		uint8_t irq;             // the level the 68000 sees Paula ask for, 0 for none
		uint8_t irqWaiting, irqLevel[AMI_IRQ_MOST];   // and those on their way to it, the oldest first
		uint64_t irqAt[AMI_IRQ_MOST], lookedAt;       // the colour clock each arrives, and the one the 68000 last looked in
		uint16_t bus;            // what was last on the chip bus
		uint8_t busDma;          // and whether DMA put it there
		struct AmiChips chips;
		struct Cia cia[2];
		struct Msm6242 battery;  // the clock with a battery, and when it was last run
		uint64_t batteryAt;
		struct AmiIde ide;
		struct AmiAkiko akiko;
		struct AmiCdtv cdtv;
		uint32_t fastAt;         // where the system has put the board's memory, 0 until it has
		uint8_t fastLow, fastOff;   // the low half of that address, which is written first; off: told to go away
		uint8_t written[AMI_WRITTEN_MOST * 2];   // what's being written to a disk, put on its track in one piece
	} m;
	uint8_t chip[AMI_CHIP_MOST], slow[AMI_SLOW_MOST], fast[AMI_FAST_MOST];
	struct AmiKept kept;
	uint64_t quietTo, plainTo;                  // the colour clock until which the chips ask for no interrupt, and only fetch
	                                            // bitplanes (0: not known)

	uint32_t picture[AMI_WIDTH * AMI_HEIGHT];   // XRGB8888
	uint32_t palette[64];                       // the colour registers as the picture has them, and those at half brightness
	int16_t samples[AMI_SOUND_MOST * 2];
	int soundFrames;
	int32_t discSector;                         // the sector whose sound this is, after the last sample before it
	int16_t discSound[589][2];
};

// The Kickstart, from a file's bytes: false when they aren't one's size.
bool amiSetRom(struct Ami* ami, const uint8_t* data, size_t size);
// The CRC-32 that amiModels has for a ROM file: a 256 KB one's is the same stored twice over.
uint32_t amiRomCrc(const uint8_t* data, size_t size);
// The other ROM, of 512 KB or the CDTV's 256
bool amiSetExtended(struct Ami* ami, const uint8_t* data, size_t size);
// Puts a disc in the CD32 or the CDTV (NULL takes it out). It stays the caller's
void amiDisc(struct Ami* ami, const struct AmiDisc* disc);
// Puts a disk in a drive (NULL takes it out). It stays the caller's, to close once it's out.
void amiInsert(struct Ami* ami, int drive, struct ArqDisk* disk);
// Gives the A600 or A1200 a hard disk, of 512 bytes a sector, before power; it stays the caller's. NULL takes it away
void amiHard(struct Ami* ami, uint8_t* data, uint32_t sectors, uint8_t* touched, uint64_t disk);
void amiPower(struct Ami* ami);
void amiReset(struct Ami* ami);   // the same, but the battery clock goes on
void amiRunFrame(struct Ami* ami);
void amiEnd(void);                // stops the second core's thread, which the next frame starts again
double amiClockHz(const struct Ami* ami);
double amiFps(const struct Ami* ami);
enum { AMI_SOUND_HZ = 48000 };

size_t amiStateSize(const struct Ami* ami);
bool amiSaveState(const struct Ami* ami, void* out);
bool amiLoadState(struct Ami* ami, const void* in, size_t size);

// The board's memory at an address, NULL when it's something else
static inline uint8_t* amiFast(struct Ami* a, uint32_t address) {
	return a->m.fastAt && address - a->m.fastAt < a->fastSize ? a->fast + (address - a->m.fastAt) : NULL;
}

// The 68000 (cpu.c)
void amiCpuPower(struct Ami* ami);
void amiCpuReset(void);          // (these are the machine's, a 68000 or a 68EC020)
void amiCpuRun(void);             // until m.frameEnd
uint32_t amiCpuPc(void);
size_t amiCpuStateSize(void);
void amiCpuStateSave(uint8_t* out);
void amiCpuStateLoad(const uint8_t* in);
void ami20Power(struct Ami* ami);   // the 68EC020's
void ami20Reset(void);
void ami20Run(void);
uint32_t ami20Pc(void);
size_t ami20StateSize(void);
void ami20StateSave(uint8_t* out);
void ami20StateLoad(const uint8_t* in);

// For the 68EC020: the longword at an address of the chips' memory or the ROM (NULL when it's something else, or to be
// written and can't be), the wait for the chips' bus, and whether the ROM is over the memory at 0
uint8_t* amiWide(struct Ami* ami, uint32_t address, bool read);
void amiWaitChips(struct Ami* ami);
bool amiOverlaid(const struct Ami* ami);
// Its bus (ami.c): address below 0x1000000 and even
uint16_t amiRead(struct Ami* ami, uint32_t address, bool upper, bool lower);
void amiWrite(struct Ami* ami, uint32_t address, uint16_t data, bool upper, bool lower);

#endif
