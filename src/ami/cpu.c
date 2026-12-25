/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The CPU: the 68EC020's is in cpu20.c. Here is the A500's 68000, Arqulators' core on the Amiga's bus. Each access runs through amiRead or amiWrite, where a
// CPU that has to wait for the chip bus will run the other chips forward until it's given a slot.
#define M68K_FAULTS
#include "m68k.h"
#include "ami.h"

#include <setjmp.h>
#include <string.h>

static struct M68000 cpu;
static struct Ami* machine;
static jmp_buf faultJump;

// The processor looks at its interrupt level as it makes an instruction's last fetch, but for the few that look
// elsewhere (looked: this one has).
static bool looked;

static inline uint16_t fetch(uint32_t address) {
	if (!looked) {
		machine->m.lookedAt = machine->m.clock / 2 + 2;
	}
	return amiRead(machine, address, 1, 1);
}

static inline void looks(unsigned clocks) {
	machine->m.lookedAt = (machine->m.clock + 4 + clocks) / 2 + 2;
	looked = true;
}

#define m68k cpu
#define M68K_IDLE(clocks) (machine->m.clock += (clocks))
#define M68K_WAIT(clocks) (machine->m.clock += (clocks))
#define M68K_READ(upper, lower, address, data) amiRead(machine, (address), (upper), (lower))
// (An instruction looks at the interrupts as it starts to fetch its last word, before any wait for the bus)
#define M68K_FETCH(address) fetch(address)
#define M68K_WRITE(upper, lower, address, data) amiWrite(machine, (address), (data), (upper), (lower))
// (TAS can't lock the chip bus, but the CPU's own two cycles go through)
#define M68K_LOCKABLE 1
#define M68K_LOOKS(clocks) looks(clocks)
// (Autovectored by the board at once: a cycle like any other, 44 clocks in all)
#define M68K_IACK(level) (machine->m.clock += 4)
#define M68K_ADDRESS_ERROR() longjmp(faultJump, 1)
#define M68K_SPLIT
#include "m68k.inc"

static bool is20(void) { return machine && (machine->model == AMI_A1200 || machine->model == AMI_CD32); }

void amiCpuReset(void) {
	if (is20()) {
		ami20Reset();
		return;
	}
	cpu.r.s = 1;
	cpu.r.t = 0;
	cpu.r.i = 7;
	cpu.r.stop = cpu.r.fault = cpu.r.faulting = cpu.r.halt = false;
	cpu.r.a[7] = (uint32_t) amiRead(machine, 0, 1, 1) << 16 | amiRead(machine, 2, 1, 1);
	cpu.r.pc = (uint32_t) amiRead(machine, 4, 1, 1) << 16 | amiRead(machine, 6, 1, 1);
	if (setjmp(faultJump)) {
		return;  // an odd reset vector: its address error is taken before the first instruction
	}
	m_prefetch();
	m_prefetch();
}

void amiCpuPower(struct Ami* ami) {
	machine = ami;
	if (is20()) {
		ami20Power(ami);
		return;
	}
	memset(&cpu, 0, sizeof(cpu));
	m68kPower();
	amiCpuReset();
}

// With the trace bit set as it starts, an instruction is followed by an exception (games' protections decrypt
// themselves in it). Not one that was refused, though: the bit is off then, by its own exception, with nothing else
// about the instruction to have turned it off
static void traced(void) {
	bool const wasSupervisor = cpu.r.s;
	m68kInstruction();
	uint16_t const op = cpu.r.ird;
	bool const traps = (op & 0xFFF0) == 0x4E40 || op == 0x4E76 || (op & 0xF1C0) == 0x4180 || (op & 0xF0C0) == 0x80C0;
	bool const setsStatus = op == 0x4E72 || op == 0x4E73 || (op & 0xFFC0) == 0x46C0 || op == 0x027C || op == 0x0A7C;
	if (cpu.r.t || traps || (setsStatus && wasSupervisor)) {
		looked = false;
		m_exception(Exception_Trap, Vector_Trace, 0);
	}
}

void amiCpuRun(void) {
	if (is20()) {
		ami20Run();
		return;
	}
	// An address error longjmps back here, its exception due before the next instruction.
	setjmp(faultJump);
	while (machine->m.clock < machine->m.frameEnd) {
		looked = false;
		chipsRun(machine, machine->m.clock / 2);
		while (machine->m.irqWaiting && machine->m.lookedAt >= machine->m.irqAt[0]) {
			irqArrives(machine);
		}
		// (Paula's interrupts, autovectored; level 7, whose edge rule this leaves out, is never asked for)
		if (machine->m.irq > cpu.r.i && !cpu.r.halt) {
			m68kInterrupt(Vector_Level1 + machine->m.irq - 1, machine->m.irq);
		} else if (cpu.r.stop || cpu.r.halt) {
			machine->m.clock += 2;
			machine->m.lookedAt = machine->m.clock / 2 + 2;
		} else if (__builtin_expect(cpu.r.t, 0)) {
			traced();
		} else {
			m68kInstruction();
		}
	}
}

uint32_t amiCpuPc(void) { return is20() ? ami20Pc() : cpu.r.pc; }
size_t amiCpuStateSize(void) { return is20() ? ami20StateSize() : sizeof(cpu.r); }
void amiCpuStateSave(uint8_t* out) {
	if (is20()) {
		ami20StateSave(out);
		return;
	}
	memcpy(out, &cpu.r, sizeof(cpu.r));
}

void amiCpuStateLoad(const uint8_t* in) {
	if (is20()) {
		ami20StateLoad(in);
		return;
	}
	memcpy(&cpu.r, in, sizeof(cpu.r));
	m68kLoaded();
}
