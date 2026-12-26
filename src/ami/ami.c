/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The machine: its memory, the 68000's bus, frames and save states. The chips are in chips.c.
#include "ami.h"

#include "crc32.h"

#include <string.h>

const struct AmiModelInfo amiModels[AMI_MODELS] = {
	[AMI_A500] = { "a500", "Amiga 500", AMI_OCS, 0x80000, 0x80000, { 0xC4F0F55F, 0xA6CE1636 }, 0, true },
	[AMI_A500PLUS] = { "a500plus", "Amiga 500+", AMI_ECS, 0x100000, 0, { 0xC3BDB240 }, 0, true },
	[AMI_A600] = { "a600", "Amiga 600", AMI_ECS, 0x100000, 0, { 0xFC24AE0D, 0x43B0DF7B }, 0, true },
	[AMI_A1200] = { "a1200", "Amiga 1200", AMI_AGA, 0x200000, 0, { 0x1483A091, 0x6C9B07D2 }, 0, true },
	[AMI_CDTV] = { "cdtv", "Amiga CDTV", AMI_ECS, 0x100000, 0, { 0xC4F0F55F }, 0x42BAA124, true },
	[AMI_CD32] = { "cd32", "Amiga CD32", AMI_AGA, 0x200000, 0, { 0x1E62D4A5 }, 0x87746BE2, true },
};

double amiClockHz(const struct Ami* a) { return a->ntsc ? 7159090.0 : 7093790.0; }

static uint32_t frameClocks(const struct Ami* a) { return 2 * AMI_LINE_CLOCKS * (chipsSixty(a) ? AMI_LINES_NTSC : AMI_LINES_PAL); }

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

bool amiSetExtended(struct Ami* a, const uint8_t* data, size_t size) {
	if (size != AMI_ROM_SIZE && size != AMI_ROM_SIZE / 2) {
		return false;
	}
	memcpy(a->extended, data, size);
	memcpy(a->extended + AMI_ROM_SIZE - size, data, size);
	return true;
}

void amiDisc(struct Ami* a, const struct AmiDisc* disc) {
	a->disc = disc;
	if (a->m.cia[1].kind == CIA_8520 && a->model == AMI_CD32) {   // (as below)
		akikoDisc(a);
	} else if (a->m.cia[1].kind == CIA_8520 && a->model == AMI_CDTV) {
		cdtvDisc(a);
	}
}

void amiInsert(struct Ami* a, int drive, struct ArqDisk* disk) {
	if (a->m.cia[1].kind == CIA_8520) {   // (it has been powered)
		chipsDiskLeaves(a, drive);
	}
	a->disks[drive] = disk;
	if (a->m.cia[1].kind == CIA_8520) {
		chipsDiskChanged(a, drive);
	}
}

void amiHard(struct Ami* a, uint8_t* data, uint32_t sectors, uint8_t* touched, uint64_t disk) {
	a->hard = data;
	a->hardSectors = data ? sectors : 0;
	a->hardTouched = touched;
	memset(&a->kept, 0, sizeof(a->kept));
	a->kept.disk = disk;
}

// --- The 68000's bus

// (The CD32 has the CD's sound on the same pin, so there the ROM goes for good the first time it's low)
static bool overlay(const struct Ami* a) { return a->model == AMI_CD32 ? !a->m.akiko.uncovered : ciaPortA(&a->m.cia[0]) & 1; }

// The second ROM's: the CDTV has memory cards at $E00000
static bool extendedAt(const struct Ami* a, uint32_t address) {
	return a->model == AMI_CD32 ? address >= 0xE00000 && address < 0xE80000 : a->model == AMI_CDTV && address >= 0xF00000 && address < 0xF40000;
}

static const uint8_t* romAt(const struct Ami* a, uint32_t address) {
	return (extendedAt(a, address) ? a->extended : a->rom) + (address & (AMI_ROM_SIZE - 1));
}

// An access to the chips' bus waits for a slot: its second colour clock is the one that needs it
static void waitChips(struct Ami* a) {
	uint64_t const slot = a->m.clock / 2 + 1;
	chipsGrant(a, slot);
	a->m.clock += (a->m.chips.clock - 1 - slot) * 2;
}

// One to a CIA goes by E, ten of the 68000's clocks, and ends as it falls
static void waitE(struct Ami* a) {
	uint64_t const end = (a->m.clock + 8 + 9) / 10 * 10;
	chipsRun(a, end / 2);
	a->m.clock = end - 2;
}

static uint8_t* ramAt(struct Ami* a, uint32_t address) {
	const struct AmiModelInfo* const info = &amiModels[a->model];
	if (address < 0x200000) {
		return a->chip + (address & (info->chipSize - 1));
	}
	return address >= 0xC00000 && address - 0xC00000 < info->slowSize && !a->unexpanded ? a->slow + (address - 0xC00000) : NULL;
}

// A board of memory the system finds for itself, as the Hardware Reference Manual has it: what it is at $E80000, half a
// byte at a time and all but the first byte with its bits the other way, until it's told its place
static bool boardAt(const struct Ami* a, uint32_t address) {
	return a->fastSize && !a->m.fastAt && !a->m.fastOff && address >> 16 == 0xE8;
}
static uint16_t boardRead(const struct Ami* a, uint32_t address) {
	unsigned const megabytes = a->fastSize >> 20, size = megabytes == 8 ? 0 : megabytes == 4 ? 7 : megabytes == 2 ? 6 : 5;
	uint8_t const what[8] = { (uint8_t) (0xE0 | size), 1, 0x80, 0, 0x07, 0xDB, 0, 0 };   // (its maker's number is the one kept for tests)
	unsigned const at = address >> 2 & 0x3F;
	uint8_t const v = at < 8 ? what[at] : 0, half = address & 2 ? v & 15 : v >> 4;
	return (uint16_t) ((at && at != 16 ? half ^ 15 : half) << 12 | 0xFFF);
}
static void boardWrite(struct Ami* a, uint32_t address, uint8_t v) {
	switch (address & 0x7E) {
	case 0x48: a->m.fastAt = (uint32_t) ((v & 0xF0) | a->m.fastLow) << 16; break;
	case 0x4A: a->m.fastLow = v >> 4; break;
	case 0x4C: a->m.fastOff = 1; break;
	}
}

// The word of an access of the 68000's stays on the chip bus until the next one there, its own or DMA's
static uint16_t chipBus(struct Ami* a, uint16_t data) {
	a->m.busDma = 0;
	return a->m.bus = data;
}

// The chips' registers, over and over where there's no slow memory, but for a gap where a battery clock has its place
// (vAmigaTS's custC, custD and customD2, on an A500 and an A500+). With Gayle they're only at the end, as the same tests
// have it on an A1200; the A600's isn't known to be the same
static bool chipsAt(const struct Ami* a, uint32_t address) {
	if (a->model == AMI_A600 || a->model == AMI_A1200 || a->model == AMI_CD32) {
		return address >> 16 == 0xDF;
	}
	return address >= 0xC00000 && address < 0xE00000 && !(address >= 0xD80000 && address < 0xDE0000);
}

// The battery clock at $DC0000, a register every four bytes: the A500+'s own, and the one that came with the A500's
// memory expansion
static bool batteryAt(const struct Ami* a, uint32_t address) {
	return address >> 16 == 0xDC && !(a->model == AMI_CDTV && address & 0x8000) && (a->model == AMI_A500PLUS || a->model == AMI_CDTV || (a->model == AMI_A500 && !a->unexpanded));
}

static uint8_t* keptAt(struct Ami* a, uint32_t address) {
	return a->model == AMI_CDTV && address >= 0xDC8000 && address < 0xDD0000 ? a->m.cdtv.kept + (address & 0x7FFF) : NULL;
}

static void batteryRun(struct Ami* a) {
	uint64_t const passed = a->m.clock > a->m.batteryAt ? a->m.clock - a->m.batteryAt : 0;
	a->m.batteryAt = a->m.clock;
	// (Never more than a frame, but in a state that's wrong)
	msm6242Run(&a->m.battery, passed < 1u << 24 ? (uint32_t) passed : 0, (uint32_t) amiClockHz(a));
}

uint8_t* amiWide(struct Ami* a, uint32_t address, bool read) {
	if (address < 0x200000) {
		return read && overlay(a) ? a->rom + (address & (AMI_ROM_SIZE - 1)) : a->chip + (address & (amiModels[a->model].chipSize - 1));
	}
	return read && (address >= 0xF80000 || extendedAt(a, address)) ? (uint8_t*) romAt(a, address) : NULL;
}

void amiWaitChips(struct Ami* a) { waitChips(a); }
bool amiOverlaid(const struct Ami* a) { return overlay(a); }

uint16_t amiRead(struct Ami* a, uint32_t address, bool upper, bool lower) {
	a->quietTo = a->plainTo = 0;
	// (The ROM is at $E00000 too: vAmigaTS's kickmirror1)
	if (address >= 0xF80000 || (address >= 0xE00000 && address < 0xE80000 && a->model != AMI_CDTV) || extendedAt(a, address) ||
		(address < 0x200000 && overlay(a))) {
		const uint8_t* const p = romAt(a, address);
		return (uint16_t) (p[0] << 8 | p[1]);
	}
	const uint8_t* const fast = amiFast(a, address);
	if (fast) {
		return (uint16_t) (fast[0] << 8 | fast[1]);
	}
	const uint8_t* const p = ramAt(a, address);
	if (p) {
		waitChips(a);
		return chipBus(a, (uint16_t) (p[0] << 8 | p[1]));
	}
	if (address >= 0xA00000 && address < 0xC00000) {
		// CIA A is on the low half of the bus, for A12 low, and CIA B on the high, for A13 low
		waitE(a);
		uint16_t data = 0xFFFF;
		if (!(address & 0x1000) && lower) {
			data = (uint16_t) (0xFF00 | ciasRead(a, 0, address >> 8 & 15));
		}
		if (!(address & 0x2000) && upper) {
			data = (uint16_t) ((data & 0xFF) | ciasRead(a, 1, address >> 8 & 15) << 8);
		}
		return data;
	}
	if (chipsAt(a, address)) {
		waitChips(a);
		uint32_t const reg = address & 0x1FE;
		uint16_t const data = chipsRead(a, reg);
		if (reg < 0x20) {
			chipBus(a, data);   // (from there on they're only for writing)
		}
		return data;
	}
	if (cdtvAt(a, address)) {
		chipsRun(a, a->m.clock / 2);
		uint16_t const data = cdtvRead(a, address, upper, lower);
		chipsLevels(a);
		return data;
	}
	if (boardAt(a, address)) {
		return boardRead(a, address);
	}
	if (ideAt(a, address)) {
		chipsRun(a, a->m.clock / 2);
		uint16_t const data = ideRead(a, address, upper);
		chipsLevels(a);
		return data;
	}
	const uint8_t* const kept = keptAt(a, address);
	if (kept) {
		return (uint16_t) (kept[0] << 8 | kept[1]);
	}
	if (batteryAt(a, address) && lower) {
		batteryRun(a);
		return (uint16_t) (0xFFF0 | msm6242Read(&a->m.battery, address >> 2));
	}
	return 0xFFFF;
}

void amiWrite(struct Ami* a, uint32_t address, uint16_t data, bool upper, bool lower) {
	a->quietTo = a->plainTo = 0;
	uint8_t* const fast = amiFast(a, address);
	uint8_t* const p = fast ? fast : ramAt(a, address);
	if (fast) {
		if (upper) {
			p[0] = (uint8_t) (data >> 8);
		}
		if (lower) {
			p[1] = (uint8_t) data;
		}
	} else if (p) {
		// (Under the ROM too: only reads see it)
		waitChips(a);
		chipBus(a, data);
		if (upper) {
			p[0] = (uint8_t) (data >> 8);
		}
		if (lower) {
			p[1] = (uint8_t) data;
		}
	} else if (address >= 0xA00000 && address < 0xC00000) {
		waitE(a);
		if (!(address & 0x1000) && lower) {
			ciasWrite(a, 0, address >> 8 & 15, (uint8_t) data);
		}
		if (!(address & 0x2000) && upper) {
			ciasWrite(a, 1, address >> 8 & 15, (uint8_t) (data >> 8));
		}
	} else if (chipsAt(a, address)) {
		waitChips(a);
		chipBus(a, data);
		chipsWrite(a, address & 0x1FE, data);
	} else if (cdtvAt(a, address)) {
		chipsRun(a, a->m.clock / 2);
		cdtvWrite(a, address, data, upper, lower);
		chipsLevels(a);
	} else if (boardAt(a, address)) {
		if (upper) {
			boardWrite(a, address, (uint8_t) (data >> 8));
		}
	} else if (ideAt(a, address)) {
		chipsRun(a, a->m.clock / 2);
		ideWrite(a, address, data, upper, lower);
		chipsLevels(a);
	} else if (keptAt(a, address)) {
		uint8_t* const kept = keptAt(a, address);
		if (upper) {
			kept[0] = (uint8_t) (data >> 8);
		}
		if (lower) {
			kept[1] = (uint8_t) data;
		}
	} else if (batteryAt(a, address) && lower) {
		batteryRun(a);
		msm6242Write(&a->m.battery, address >> 2, (uint8_t) data);
	}
}

// --- Running

void amiPower(struct Ami* a) {
	memset(&a->m, 0, sizeof(a->m));
	memset(a->chip, 0, sizeof(a->chip));
	memset(a->slow, 0, sizeof(a->slow));
	memset(a->fast, 0, a->fastSize);
	memset(a->picture, 0, sizeof(a->picture));
	a->drives = a->model == AMI_CD32 || a->model == AMI_CDTV ? 0 : a->drives ? a->drives : 1;
	idePower(a);
	akikoPower(a);
	chipsPower(a);
	msm6242Power(&a->m.battery, a->startTime);
	amiCpuPower(a);
}

void amiReset(struct Ami* a) {
	batteryRun(a);
	struct Msm6242 const battery = a->m.battery;
	uint8_t saved[AKIKO_NVRAM], kept[CDTV_KEPT];
	memcpy(saved, a->m.akiko.nvram, sizeof(saved));
	memcpy(kept, a->m.cdtv.kept, sizeof(kept));
	amiPower(a);
	a->m.battery = battery;
	memcpy(a->m.akiko.nvram, saved, sizeof(saved));
	memcpy(a->m.cdtv.kept, kept, sizeof(kept));
}

void amiRunFrame(struct Ami* a) {
	// To the end of the field the beam is in
	const struct AmiChips* const c = &a->m.chips;
	uint32_t const lines = c->fieldLines + 256u;
	a->soundFrames = 0;
	a->quietTo = a->plainTo = 0;
	chipsBehind(a);
	chipsRun(a, a->m.clock / 2);
	chipsInput(a);
	a->plainTo = 0;
	uint32_t const left = ((c->v < lines ? lines - c->v : 1) * AMI_LINE_CLOCKS - c->h) * 2;
	a->m.frameEnd = c->clock * 2 + left;
	amiCpuRun();
	chipsRun(a, a->m.frameEnd / 2);
	chipsFinish(a);
	batteryRun(a);
}

// --- Save states: "arqAMI", a version and the model; the machine, the CPU and the memory it has

enum { STATE_VERSION = 20, STATE_HEAD = 16 };
enum { INSTRUCTION_MOST = 1 << 22 };

size_t amiStateSize(const struct Ami* a) {
	return STATE_HEAD + sizeof(a->m) + amiCpuStateSize() + amiModels[a->model].chipSize + amiModels[a->model].slowSize + a->fastSize +
		(a->hard ? sizeof(a->kept) : 0);
}

static void stateHead(const struct Ami* a, uint8_t* head) {
	memset(head, 0, STATE_HEAD);
	memcpy(head, "arqAMI", 6);
	head[8] = STATE_VERSION;
	head[9] = (uint8_t) a->model;
	head[10] = a->ntsc;
	head[10] |= (uint8_t) (a->hard ? 2 : 0);
	head[11] = (uint8_t) (a->unexpanded | a->fastSize >> 20 << 1);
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
	memcpy(p + amiModels[a->model].chipSize + amiModels[a->model].slowSize, a->fast, a->fastSize);
	if (a->hard) {
		memcpy(p + amiModels[a->model].chipSize + amiModels[a->model].slowSize + a->fastSize, &a->kept, sizeof(a->kept));
	}
	return true;
}

bool amiLoadState(struct Ami* a, const void* in, size_t size) {
	const uint8_t* p = in;
	uint8_t head[STATE_HEAD];
	stateHead(a, head);
	if (size < amiStateSize(a) || memcmp(p, head, STATE_HEAD)) {
		return false;
	}
	uint64_t disk;
	memcpy(&disk, p + amiStateSize(a) - sizeof(a->kept), sizeof(disk));
	if (a->hard && disk != a->kept.disk) {
		return false;
	}
	p += STATE_HEAD;
	memcpy(&a->m, p, sizeof(a->m));
	// (A frame ends within an instruction of its last clock, which a blitter that keeps the bus holds up for all it
	// does, 1,024 lines of 64 words at most; and years of play stay far below this)
	if (a->m.clock > UINT64_C(1) << 50 || a->m.frameEnd > a->m.clock) {
		a->m.clock = a->m.frameEnd = a->m.frameEnd < UINT64_C(1) << 50 ? a->m.frameEnd : 0;
	} else if (a->m.clock - a->m.frameEnd > INSTRUCTION_MOST) {
		a->m.clock = a->m.frameEnd;
	}
	if (amiModels[a->model].chipSet != AMI_AGA) {
		a->m.clock &= ~UINT64_C(1);   // (the 68000's, but not the 68EC020's)
	}
	akikoLoaded(a);
	cdtvLoaded(a);
	chipsLoaded(a);
	msm6242Loaded(&a->m.battery);
	ideLoaded(a);
	p += sizeof(a->m);
	amiCpuStateLoad(p);
	p += amiCpuStateSize();
	memcpy(a->chip, p, amiModels[a->model].chipSize);
	memcpy(a->slow, p + amiModels[a->model].chipSize, amiModels[a->model].slowSize);
	memcpy(a->fast, p + amiModels[a->model].chipSize + amiModels[a->model].slowSize, a->fastSize);
	a->m.fastAt &= 0xFF0000;
	if (a->hard) {
		// (Run-ahead loads one every frame, with nothing written in between)
		const uint8_t* const q = p + amiModels[a->model].chipSize + amiModels[a->model].slowSize + a->fastSize;
		size_t const some = a->kept.count * sizeof(*a->kept.data);
		if (memcmp(&a->kept, q, offsetof(struct AmiKept, data)) || memcmp(a->kept.data, q + offsetof(struct AmiKept, data), some)) {
			memcpy(&a->kept, q, sizeof(a->kept));
			a->kept.count = a->kept.count <= IDE_KEPT ? a->kept.count : 0;
			for (uint32_t i = 0; i < a->kept.count; i++) {
				uint32_t const at = a->kept.at[i];
				a->kept.at[i] = at < a->hardSectors ? at : 0;
				if (a->hardTouched) {
					a->hardTouched[a->kept.at[i] >> 3] |= (uint8_t) (1 << (a->kept.at[i] & 7));
				}
			}
			a->hardWrites++;
		}
	}
	return true;
}
