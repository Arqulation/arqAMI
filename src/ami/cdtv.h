/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef AMI_CDTV_H
#define AMI_CDTV_H

// The CDTV's CD board, which the system finds as it does an expansion: a DMA controller, a 6525 whose port C is told of
// what the drive does, and the drive. The sound that's playing is in struct AmiAkiko, as the CD32's is.

#include <stdbool.h>
#include <stdint.h>

enum { CDTV_BUFFER = 2352, CDTV_KEPT = 0x8000 };

// What a save state holds of it. The times are colour clocks
struct AmiCdtv {
	uint64_t answerAt, doneAt;       // when the drive's next byte is there, and when it's done what it was told (0: it is)
	uint64_t sectorAt, frameAt;      // when the head is past the next sector, and the next pulse, 75 a second
	uint64_t foundAt;                // when it has found the disc that was put in, 0 once it has
	uint64_t dmaAt;                  // when the controller moves what's there, 0 for not
	uint32_t count, address;         // the controller's: words left, and where they go
	int32_t at, end;                 // the drive's: the sector it's at, and the one it stops before
	uint32_t held, given;            // the bytes of a sector it has, and how many of them have gone
	uint16_t size;                   // of the part of a sector that's read
	uint16_t dacShift, dac;          // the sound's volume, a bit at a time, and as it is
	uint8_t boardAt, boardLow, boardOff;   // where the system put it, as an address's bits 16-23
	uint8_t control, asks;           // the controller's CNTR and ISTR
	uint8_t dma;
	uint8_t portA, portB, ddrA, ddrB, mask, mode, latch;   // the 6525's
	uint8_t command[7], commandSize;
	uint8_t answers[16], answerSize, answerAtByte, answerThere;
	uint8_t state;                   // stopped, idle, reading, playing or paused
	uint8_t failed;                  // the last command went wrong
	uint8_t ended;                   // how the last playing did
	uint8_t buffer[CDTV_BUFFER];
	uint8_t kept[CDTV_KEPT];         // the memory with a battery, at $DC8000: settings and what programs save
};

struct Ami;
void cdtvReset(struct Ami* ami);               // all but what's kept
void cdtvRun(struct Ami* ami);                 // to the present, from ciasRun
uint64_t cdtvNext(const struct Ami* ami);      // the colour clock it next needs that
bool cdtvAsks(const struct Ami* ami);          // for its interrupt
bool cdtvAt(const struct Ami* ami, uint32_t address);
uint16_t cdtvRead(struct Ami* ami, uint32_t address, bool upper, bool lower);
void cdtvWrite(struct Ami* ami, uint32_t address, uint16_t data, bool upper, bool lower);
void cdtvDisc(struct Ami* ami);                // the disc was changed
int32_t cdtvVolume(const struct Ami* ami);     // the CD's sound's, up to 256
void cdtvLoaded(struct Ami* ami);

#endif
