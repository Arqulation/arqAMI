/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef AMI_CHIPS_H
#define AMI_CHIPS_H

// What Agnus, Denise and Paula remember, and the disk drives (chips.c). All of it is a save state's.

#include "disk.h"

#include <stdbool.h>
#include <stdint.h>

struct AmiSound {
	uint32_t start, pointer;
	uint16_t length, period, left;   // left: words of the block
	uint16_t data, playing;          // the word waiting and the one being heard
	uint32_t wait;                   // colour clocks to the next byte
	uint8_t volume, state;
	int8_t out;
	uint8_t request, ended;          // a word is wanted; the block began again, and the interrupt for it is due
	uint8_t second;                  // of a pair that modulates both volume and period
};

struct AmiSprite {
	uint64_t written;                // the clock when a program last wrote its control word
	uint16_t before;                 // what was there
	uint32_t pointer;
	uint16_t pos, ctl, dataA, dataB;
	uint16_t shiftA, shiftB, dot;    // dot: where Denise has it start
	uint8_t armed, left, on, attached;
};

// AGA's Denise, Lisa: what is wider there. The first word of a fetch is in the top bits
struct AmiLisa {
	uint64_t planes[8], onWay[8], held[8], shift[8];
	uint32_t color[256];             // of 24 bits
	uint32_t last;                   // hold-and-modify's
	uint16_t con4, clxcon2, fmode;   // fmode is Agnus's (Alice's) too
	uint16_t bank, reads;            // con3 and con2 as the colours have them, at once
	struct AmiWide {
		uint64_t dataA, dataB, shiftA, shiftB;
		uint16_t left;               // of its picture, in quarters of a low-resolution dot
		uint8_t fine;                // the quarters its place has besides
	} sprite[8];
};

struct AmiBlitter {
	uint32_t pointer[4];             // A, B, C, D
	int16_t modulo[4];
	uint16_t data[3], con0, con1, firstMask, lastMask;
	uint16_t oldA, oldB, holdB;
	uint16_t width, height, x, y;    // in words and lines, and where it is
	uint16_t lines;                  // ECS: the height for the next one
	uint16_t result;                 // the word on its way out
	uint32_t resultAt;
	uint8_t busy, zero, hasResult, step, wait, fillCarry, dot, ending, starved;
	uint8_t told;             // the colour clocks until its interrupt, once it's done
};

struct AmiDrive {
	uint8_t cylinder, motor, changed;   // changed: the disk was taken out, and no step since
	uint32_t speed;                     // colour clocks since the motor started, up to full speed
};

struct AmiKeyboard {
	uint64_t next;                   // the colour clock of its next step
	uint8_t known[16];               // the keys it has told of, a bit each
	uint8_t queue[10], queued;
	uint8_t state, step, sending, bits, last;
	uint8_t again;                   // what's to be sent again once it's back in step
	uint8_t starting, caps, shaken;  // shaken: the Amiga has pulled the line low
};

struct AmiChips {
	uint64_t clock;                  // colour clocks gone by since power
	uint64_t soundAt, soundCheck, turnAt, turnCheck;   // up to where the sound and the disks are, and when they need a look
	uint16_t v, h;                   // the beam: the colour clock that's next
	uint8_t longField, fieldLines;
	uint16_t dmacon, intena, intreq, adkcon;
	uint16_t beamcon;                // ECS: how many lines a field has

	// Agnus: bitplanes and the copper
	uint32_t planePointer[8];
	int16_t planeModulo[2];
	uint16_t windowStart, windowStop, fetchStart, fetchStop;
	uint16_t windowHigh;             // ECS: the window's high bits, or those it has without them
	uint8_t windowOpen, fetching, fetchLast, fetchAt;
	uint32_t copStart[2], copPointer;
	uint16_t copWord[2];
	uint8_t copState, copDanger, copSkip;
	struct AmiBlitter blit;

	// Denise, whose registers have what was written a little later, all but the colours. Agnus listens to some of them
	// too: con0 and the window above, and the sprites' pos and ctl, are its
	struct AmiLate { uint64_t data; uint16_t reg, left; } late[4];   // the oldest first; left: like planesTrip
	uint8_t lates;
	uint16_t con0, mode, con1, con2, con3, planes[6], shift[6];   // mode: Denise's con0
	uint16_t windowOpens, windowCloses;
	uint8_t planesNew;               // a bit for the odd ones and one for the even, until they're loaded
	uint16_t planesOnWay[6], planesHeld[6];   // all of them as the first plane's was fetched, and as they got to Denise
	uint8_t planesTrip;              // the colour clocks until they get there, and one
	uint16_t drawn, drawTo;          // the colour clocks of this line Denise has drawn, and those it could have
	uint8_t windowOn, planesSeen;    // seen: a bitplane word has come on this line, without which no sprite is shown
	uint16_t color[32], held;        // held: hold-and-modify's last colour
	uint16_t clxcon, clxdat;
	struct AmiSprite sprite[8];
	struct AmiLisa lisa;
	uint8_t windowFine[2];           // the quarters of a dot the window's edges have on AGA
	uint16_t mouse[2];

	// Paula
	struct AmiSound sound[4];
	int32_t heard[2], heardClocks;   // since the last sample
	uint32_t samplePhase;
	uint16_t potgo, serper, serdat;
	uint32_t serialLeft;             // the colour clocks its shift register is busy for
	uint8_t serialFull, serialWait, serialTold;   // whether serdat is still to go there, was just written, and just went
	uint32_t diskPointer;
	uint16_t diskLength, diskSync, diskShift, diskByte, diskWords[4];
	uint8_t diskBits, diskWaiting, diskCount, diskOn;   // waiting: for the sync word; count: words held
	// Writing: how many words (Ami's written) have gone to the head since writeAt, and the colour clocks the last
	// has left
	uint8_t writing;
	uint16_t writeCount, writeLeft, writeCell;   // cell: how many clocks one is
	uint32_t writeAt;
	struct ArqDiskAt diskAt;
	uint32_t diskEnds;               // when the cell under the head ends, in nanoseconds of the turn
	uint32_t turn, turnRest;         // how far the disks have turned, and the part of a nanosecond

	struct AmiDrive drive[4];
	uint8_t selected;                // the drive that's reading, or 4
	uint8_t headCylinder, headSide;  // where its head was put
	struct AmiKeyboard keyboard;
	uint8_t padAt[2];                // how many of its buttons a CD32 pad has sent
	uint8_t stick;                   // port 1 has a joystick in it, not the mouse
	uint64_t ciaCheck, ciaAt;        // when the CIAs need looking at, and the E cycles they've run
};

struct Ami;
void chipsPower(struct Ami* ami);
bool chipsSixty(const struct Ami* ami);              // whether its fields are 60 Hz's now
void chipsReset(struct Ami* ami);                    // the 68000's RESET, or the keyboard's
void chipsRun(struct Ami* ami, uint64_t clock);      // up to a colour clock
void chipsLevels(struct Ami* a);   // once something else has changed its interrupt line
void chipsBehind(struct Ami* a);   // has a second core draw the frame that starts
uint64_t chipsQuiet(const struct Ami* ami);           // the first one they may ask for an interrupt in
// Runs on until the CPU has a slot on the chip bus, which is used up; from a colour clock on
void chipsGrant(struct Ami* ami, uint64_t clock);
uint16_t chipsRead(struct Ami* ami, uint32_t reg);
void chipsWrite(struct Ami* ami, uint32_t reg, uint16_t data);
void irqArrives(struct Ami* ami);   // the oldest change of interrupt level gets to the 68000
void chipsSound(struct Ami* ami);                    // brings the sound up to the beam
void ciasRun(struct Ami* ami);                       // to the present
uint8_t ciasRead(struct Ami* ami, int which, unsigned reg);
void ciasWrite(struct Ami* ami, int which, unsigned reg, uint8_t data);
void chipsFinish(struct Ami* ami);                   // brings the picture, the sound and the disks up to the beam
void chipsInput(struct Ami* ami);                    // takes a frame's input
void chipsLoaded(struct Ami* ami);                   // makes a loaded state safe
void chipsDiskLeaves(struct Ami* ami, int drive);     // before a disk is taken out
void chipsDiskChanged(struct Ami* ami, int drive);

// The keyboard (keyboard.c)
void keyboardPower(struct Ami* ami);
void keyboardFrame(struct Ami* ami);
void keyboardRun(struct Ami* ami);                   // to the present, from ciasRun
void keyboardLine(struct Ami* ami);                  // CIA A's serial port was written to
void keyboardLoaded(struct Ami* ami);

#endif
