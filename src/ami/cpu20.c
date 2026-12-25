/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The A1200's 68EC020: Arqulators' core on the Amiga's bus, at twice the 68000's clock, with its instruction cache.
// The chips' memory and the ROM are 32 bits wide, the registers and the CIAs 16.
#include "m68020.h"
#include "ami.h"

#include <string.h>

// What a save state holds of it
static struct {
	struct M68020 r;
	uint32_t half;          // a clock of its own past m.clock, which counts two of them
	uint32_t tag[64];       // the instruction cache: the address of each longword with 1 for a supervisor's, 2 for none
	uint32_t data[64];
} cpu20;
static struct Ami* machine;

static inline void idle(uint32_t clocks) {
	uint32_t const all = clocks + cpu20.half;
	machine->m.clock += all >> 1;
	cpu20.half = all & 1;
}

// A cycle on the chips' bus starts with one of their clocks
static inline void aligned(void) {
	machine->m.clock = (machine->m.clock + cpu20.half + 1) & ~UINT64_C(1);
	cpu20.half = 0;
}

enum { FAST_CLOCKS = 3 };  // (memory of 32 bits that never has it wait)
enum { ROM_CLOCKS = 6 };   // (a guess: with Gayle's waits. Not measured)

// Within a longword
static uint32_t cycleRead(unsigned size, uint32_t address) {
	uint32_t const whole = address & 0xFFFFFC;
	unsigned const shift = 8 * (4 - (address & 3) - size);
	const uint8_t* const fast = amiFast(machine, whole);
	const uint8_t* const p = fast ? fast : amiWide(machine, whole, true);
	if (p) {
		if (fast) {
			idle(FAST_CLOCKS);
		} else if (whole >= 0x200000 || amiOverlaid(machine)) {
			idle(ROM_CLOCKS);
		} else {
			aligned();
			amiWaitChips(machine);
			machine->m.clock += 4;
		}
		uint32_t const v = (uint32_t) p[0] << 24 | (uint32_t) p[1] << 16 | (uint32_t) p[2] << 8 | p[3];
		return v >> shift & (size == 4 ? 0xFFFFFFFF : (1u << 8 * size) - 1);
	}
	if (machine->model == AMI_CD32 && whole - 0xB80000 < 0x40) {
		// (32 bits wide. How long it takes isn't known: an access to the chips here)
		aligned();
		chipsRun(machine, machine->m.clock / 2);
		uint32_t const v = akikoRead(machine, whole & 0x3C);
		machine->m.clock += 4;
		return v >> shift & (size == 4 ? 0xFFFFFFFF : (1u << 8 * size) - 1);
	}
	uint32_t v = 0;
	aligned();
	while (size) {
		bool const word = !(address & 1) && size >= 2;
		uint16_t const data = amiRead(machine, address & 0xFFFFFE, !(address & 1), word || address & 1);
		machine->m.clock += 4;
		v = word ? v << 16 | data : v << 8 | (address & 1 ? data & 0xFF : data >> 8);
		address += word ? 2 : 1;
		size -= word ? 2 : 1;
	}
	return v;
}

static void cycleWrite(unsigned size, uint32_t address, uint32_t data) {
	uint8_t* const fast = amiFast(machine, address & 0xFFFFFC);
	if (fast) {
		idle(FAST_CLOCKS);
		for (unsigned i = 0; i < size; i++) {
			fast[(address & 3) + i] = (uint8_t) (data >> 8 * (size - 1 - i));
		}
		return;
	}
	uint8_t* const p = amiWide(machine, address & 0xFFFFFC, false);
	aligned();
	if (p) {
		amiWaitChips(machine);
		for (unsigned i = 0; i < size; i++) {
			p[(address & 3) + i] = (uint8_t) (data >> 8 * (size - 1 - i));
		}
		machine->m.clock += 4;
		return;
	}
	if (machine->model == AMI_CD32 && (address & 0xFFFFFC) - 0xB80000 < 0x40) {
		unsigned const up = 8 * (4 - (address & 3) - size);
		uint32_t const mask = (size == 4 ? 0xFFFFFFFF : (1u << 8 * size) - 1) << up;
		chipsRun(machine, machine->m.clock / 2);
		akikoWrite(machine, address & 0x3C, data << up, mask);
		machine->quietTo = machine->plainTo = 0;
		machine->m.clock += 4;
		return;
	}
	while (size) {
		// (A byte is on both halves of the bus)
		bool const word = !(address & 1) && size >= 2;
		uint32_t const part = word ? data >> 8 * (size - 2) & 0xFFFF : (data >> 8 * (size - 1) & 0xFF) * 0x101;
		amiWrite(machine, address & 0xFFFFFE, (uint16_t) part, !(address & 1), word || address & 1);
		machine->m.clock += 4;
		address += word ? 2 : 1;
		size -= word ? 2 : 1;
	}
}

static uint32_t busRead(unsigned size, uint32_t address) {
	address &= 0xFFFFFF;
	unsigned const first = 4 - (address & 3);
	if (size <= first) {
		return cycleRead(size, address);
	}
	uint32_t const high = cycleRead(first, address);
	return high << 8 * (size - first) | cycleRead(size - first, (address + first) & 0xFFFFFF);
}

static void busWrite(unsigned size, uint32_t address, uint32_t data) {
	address &= 0xFFFFFF;
	unsigned const first = 4 - (address & 3);
	if (size <= first) {
		cycleWrite(size, address, data);
		return;
	}
	cycleWrite(first, address, data >> 8 * (size - first));
	cycleWrite(size - first, (address + first) & 0xFFFFFF, data);
}

static inline uint32_t program(uint32_t address) {
	unsigned const at = address >> 2 & 63;
	uint32_t const tag = address | cpu20.r.s;
	if (cpu20.r.cacr & 1 && cpu20.tag[at] == tag) {
		return cpu20.data[at];
	}
	uint32_t const data = busRead(4, address);
	if ((cpu20.r.cacr & 3) == 1) {
		cpu20.tag[at] = tag, cpu20.data[at] = data;
	}
	return data;
}

static void cacheClear(void) {
	for (int i = 0; i < 64; i++) {
		cpu20.tag[i] = 2;
	}
}

static void cacheControl(unsigned bits) {
	if (bits & 8) {
		cacheClear();
	} else if (bits & 4) {
		cpu20.tag[cpu20.r.caar >> 2 & 63] = 2;
	}
}

// (The chips needn't come along until they may ask for an interrupt, or the bus does)
static unsigned interruptLevel(void) {
	uint64_t const now = machine->m.clock / 2;
	if (now >= machine->quietTo) {
		chipsRun(machine, now);
		machine->quietTo = chipsQuiet(machine);
	}
	while (machine->m.irqWaiting && now >= machine->m.irqAt[0]) {
		irqArrives(machine);
	}
	return machine->m.irq;
}

// Stopped, it goes on to the next look that may find one, 4 clocks at a time
static void stopped(void) {
	uint64_t next = machine->quietTo * 2;
	next = machine->m.irqWaiting && machine->m.irqAt[0] * 2 < next ? machine->m.irqAt[0] * 2 : next;
	next = machine->m.frameEnd < next ? machine->m.frameEnd : next;
	machine->m.clock += next > machine->m.clock ? (next - machine->m.clock + 1) / 2 * 2 : 2;
}

#define m68020 cpu20.r
#define M68020_IDLE(clocks) idle(clocks)
#define M68020_READ(size, address) busRead((unsigned) (size), (address))
#define M68020_WRITE(size, address, data) busWrite((unsigned) (size), (address), (data))
#define M68020_FETCH(address) program(address)
#define M68020_LEVEL() interruptLevel()
#define M68020_STOPPED() stopped()
#define M68020_ACKNOWLEDGE(level) (M68020_AUTOVECTOR + (level))
#define M68020_CACHE(bits) cacheControl(bits)
#include "m68020.inc"

void ami20Reset(void) {
	cacheClear();
	m68020Reset();
}

void ami20Power(struct Ami* ami) {
	machine = ami;
	memset(&cpu20, 0, sizeof(cpu20));
	cacheClear();
	m68020Power();
}

void ami20Run(void) {
	while (machine->m.clock < machine->m.frameEnd) {
		m68020Instruction();
	}
}

uint32_t ami20Pc(void) { return cpu20.r.pc; }
size_t ami20StateSize(void) { return sizeof(cpu20); }
void ami20StateSave(uint8_t* out) { memcpy(out, &cpu20, sizeof(cpu20)); }

void ami20StateLoad(const uint8_t* in) {
	memcpy(&cpu20, in, sizeof(cpu20));
	cpu20.half &= 1;
	m68020Loaded();
}
