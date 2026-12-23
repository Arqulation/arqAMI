/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The machine: its memory, clock and frames. So far the CPU runs from Kickstart with memory, the switch that
// moves the ROM from address 0, and the background colour. The chips are next (docs/ROADMAP.md).
#include "ami.h"

#include "crc32.h"

#include <string.h>

const struct AmiModelInfo amiModels[AMI_MODELS] = {
	[AMI_A500] = { "a500", "Amiga 500", 0x80000, 0x80000, { 0xC4F0F55F, 0xA6CE1636 }, true },
	[AMI_A500PLUS] = { "a500plus", "Amiga 500+", 0x100000, 0, { 0xC3BDB240 }, false },
	[AMI_A600] = { "a600", "Amiga 600", 0x100000, 0, { 0xFC24AE0D, 0x43B0DF7B }, false },
	[AMI_A1200] = { "a1200", "Amiga 1200", 0x200000, 0, { 0x1483A091, 0x6C9B07D2 }, false },
	[AMI_CDTV] = { "cdtv", "Amiga CDTV", 0x100000, 0, { 0xC4F0F55F }, false },
	[AMI_CD32] = { "cd32", "Amiga CD32", 0x200000, 0, { 0x1E62D4A5 }, false },
};

double amiClockHz(const struct Ami* a) { return a->ntsc ? 7159090.0 : 7093790.0; }

static uint32_t frameClocks(const struct Ami* a) { return 2 * AMI_LINE_CLOCKS * (a->ntsc ? AMI_LINES_NTSC : AMI_LINES_PAL); }

double amiFps(const struct Ami* a) { return amiClockHz(a) / frameClocks(a); }

// --- The ROM

static size_t romHalf(const uint8_t* data, size_t size) {
	return size == AMI_ROM_SIZE && !memcmp(data, data + size / 2, size / 2) ? size / 2 : size;
}

uint32_t amiRomCrc(const uint8_t* data, size_t size) { return arqCrc32(data, romHalf(data, size)); }

bool amiSetRom(struct Ami* a, const uint8_t* data, size_t size) {
	if (size != AMI_ROM_SIZE && size != AMI_ROM_SIZE / 2) {
		return false;
	}
	memcpy(a->rom, data, size);
	memcpy(a->rom + AMI_ROM_SIZE - size, data, size);
	a->romCrc = amiRomCrc(data, size);
	return true;
}

void amiInsert(struct Ami* a, int drive, struct ArqDisk* disk) {
	arqDiskClose(a->disks[drive]);
	a->disks[drive] = disk;
}

// --- The picture: each line up to the beam in the background colour as it is now

static uint32_t rgb(uint16_t c) {
	return (uint32_t) ((c >> 8 & 15) * 0x11) << 16 | (uint32_t) ((c >> 4 & 15) * 0x11) << 8 | (uint32_t) ((c & 15) * 0x11);
}

static void drawTo(struct Ami* a, uint32_t line) {
	// The first line shown, after the vertical blank
	uint32_t const first = a->ntsc ? 21 : 26;
	uint32_t const color = rgb(a->m.color0);
	for (; a->m.beamLine < line; a->m.beamLine++) {
		uint32_t const y = (a->m.beamLine - first) * 2;
		if (a->m.beamLine >= first && y + 1 < AMI_HEIGHT) {
			uint32_t* const out = a->picture + y * AMI_WIDTH;
			for (uint32_t x = 0; x < 2 * AMI_WIDTH; x++) {
				out[x] = color;
			}
		}
	}
}

static uint32_t beamLine(const struct Ami* a) {
	uint32_t const clocks = frameClocks(a);
	uint64_t const from = a->m.frameEnd - clocks;
	return a->m.clock <= from ? 0 : a->m.clock >= a->m.frameEnd ? clocks / (2 * AMI_LINE_CLOCKS) : (uint32_t) (a->m.clock - from) / (2 * AMI_LINE_CLOCKS);
}

// --- The 68000's bus

static bool overlay(const struct Ami* a) { return !(a->m.ciaDirection & 1) || (a->m.ciaPort & 1); }

static uint8_t* ramAt(struct Ami* a, uint32_t address) {
	const struct AmiModelInfo* const info = &amiModels[a->model];
	if (address < 0x200000) {
		return a->chip + (address & (info->chipSize - 1));
	}
	return address >= 0xC00000 && address - 0xC00000 < info->slowSize ? a->slow + (address - 0xC00000) : NULL;
}

uint16_t amiRead(struct Ami* a, uint32_t address, bool upper, bool lower) {
	(void) upper;
	const uint8_t* p = NULL;
	if (address >= 0xF80000 || (address < 0x200000 && overlay(a))) {
		p = a->rom + (address & (AMI_ROM_SIZE - 1));
	} else {
		p = ramAt(a, address);
	}
	if (p) {
		return a->m.bus = (uint16_t) (p[0] << 8 | p[1]);
	}
	if (address >= 0xBFE000 && address < 0xBFF000 && lower) {
		switch (address >> 8 & 15) {
		case 0: return (uint16_t) (0xFF00 | (a->m.ciaPort | (uint8_t) ~a->m.ciaDirection));
		case 2: return (uint16_t) (0xFF00 | a->m.ciaDirection);
		}
	}
	return 0xFFFF;
}

void amiWrite(struct Ami* a, uint32_t address, uint16_t data, bool upper, bool lower) {
	uint8_t* const p = ramAt(a, address);
	a->m.bus = data;
	if (p) {
		// (Under the ROM too: only reads see it)
		if (upper) {
			p[0] = (uint8_t) (data >> 8);
		}
		if (lower) {
			p[1] = (uint8_t) data;
		}
	} else if (address >= 0xBFE000 && address < 0xBFF000 && lower) {
		switch (address >> 8 & 15) {
		case 0: a->m.ciaPort = (uint8_t) data; break;
		case 2: a->m.ciaDirection = (uint8_t) data; break;
		}
	} else if (address >= 0xDFF000 && address < 0xE00000 && (address & 0x1FE) == 0x180) {
		drawTo(a, beamLine(a));
		a->m.color0 = data & 0xFFF;
	}
}

// --- Running

void amiPower(struct Ami* a) {
	memset(&a->m, 0, sizeof(a->m));
	memset(a->chip, 0, sizeof(a->chip));
	memset(a->slow, 0, sizeof(a->slow));
	memset(a->picture, 0, sizeof(a->picture));
	amiCpuPower(a);
}

void amiRunFrame(struct Ami* a) {
	a->m.frameEnd += frameClocks(a);
	a->m.beamLine = 0;
	amiCpuRun();
	drawTo(a, frameClocks(a) / (2 * AMI_LINE_CLOCKS));
	// The samples between the last frame's end and this one's, so that they keep to the clock
	uint64_t const hz = (uint64_t) amiClockHz(a), from = a->m.frameEnd - frameClocks(a);
	a->soundFrames = (int) (a->m.frameEnd * AMI_SOUND_HZ / hz - from * AMI_SOUND_HZ / hz);
	memset(a->samples, 0, (size_t) a->soundFrames * 4);
}

// --- Save states: "arqAMI", a version and the model; the machine, the CPU and the memory it has

enum { STATE_VERSION = 1, STATE_HEAD = 16 };

size_t amiStateSize(const struct Ami* a) {
	return STATE_HEAD + sizeof(a->m) + amiCpuStateSize() + amiModels[a->model].chipSize + amiModels[a->model].slowSize;
}

static void stateHead(const struct Ami* a, uint8_t* head) {
	memset(head, 0, STATE_HEAD);
	memcpy(head, "arqAMI", 6);
	head[8] = STATE_VERSION;
	head[9] = (uint8_t) a->model;
	head[10] = a->ntsc;
	memcpy(head + 12, &a->romCrc, 4);
}

bool amiSaveState(const struct Ami* a, void* out) {
	uint8_t* p = out;
	stateHead(a, p);
	p += STATE_HEAD;
	memcpy(p, &a->m, sizeof(a->m));
	p += sizeof(a->m);
	amiCpuStateSave(p);
	p += amiCpuStateSize();
	memcpy(p, a->chip, amiModels[a->model].chipSize);
	memcpy(p + amiModels[a->model].chipSize, a->slow, amiModels[a->model].slowSize);
	return true;
}

bool amiLoadState(struct Ami* a, const void* in, size_t size) {
	const uint8_t* p = in;
	uint8_t head[STATE_HEAD];
	stateHead(a, head);
	if (size < amiStateSize(a) || memcmp(p, head, STATE_HEAD)) {
		return false;
	}
	p += STATE_HEAD;
	memcpy(&a->m, p, sizeof(a->m));
	// (A frame ends within an instruction of its last clock, and years of play stay far below this)
	if (a->m.clock > UINT64_C(1) << 50 || a->m.frameEnd > a->m.clock) {
		a->m.clock = a->m.frameEnd = a->m.frameEnd < UINT64_C(1) << 50 ? a->m.frameEnd : 0;
	} else if (a->m.clock - a->m.frameEnd > 1000) {
		a->m.clock = a->m.frameEnd;
	}
	a->m.irq = a->m.irq > 6 ? 0 : a->m.irq;
	p += sizeof(a->m);
	amiCpuStateLoad(p);
	p += amiCpuStateSize();
	memcpy(a->chip, p, amiModels[a->model].chipSize);
	memcpy(a->slow, p + amiModels[a->model].chipSize, amiModels[a->model].slowSize);
	return true;
}
