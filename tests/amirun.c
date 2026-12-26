/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Headless runner: amirun <kickstart> <disk.adf, or - for none> <frames> [picture.ppm]
// Runs the A500 for a number of frames and prints a line: the CRC-32s of the last picture, of every picture
// and of the memory, and the 68000's PC. In the environment:
//   MODEL=key   the machine, by amiModels' keys
//   NTSC=1      a 60 Hz machine
//   BARE=1      without the memory expansion
//   FAST=8      megabytes of memory on an expansion board
//   WHD=file    a hard-disk game's .lha, with SYSTEM=folder for WHDLoad and SAVES=file for the files it changes
//   CD=image    a disc for the CD32, or the CDTV, with EXTENDED=file for its other ROM; CDAT=frame puts it in then
//   HARD=file   the hard disk's sectors, for the A600 and A1200
//   FRAMES=1    a line a frame: its number, its picture's CRC-32 and the PC
//   INPUT="300+k40 310-k40 400+b16"  what is pressed and let go, and at which frame: a key (its raw code in
//               hexadecimal), port 1's lines (a) or port 2's (b), port 2's CD32 pad's other buttons (p), or the mouse moving right (x) or down (y)
//   SPARE=file,file…  disks for the first drive: INPUT's 500-d0 takes out what's in it and 550+d1 puts the first of them
//               in (+d0 the one it began with)
//   REGS=1      the chips' and the processor's main registers, at the end
//   DUMP=file   the chip memory and then the slow, at the end
//   NOHASH=1    only the last picture is looked at, to time the machine
//   TIMES=1     how long the frames took: a line for every 250 of them, their average and their slowest
//   STATES=1    saves and loads a state every 10 frames, through a machine filled with other bytes
#include "ami/ami.h"
#include "ami/cd.h"
#include "ami/whdload.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <zlib.h>

static uint8_t* readFile(const char* path, size_t* size) {
	FILE* f = fopen(path, "rb");
	if (!f) {
		return NULL;
	}
	fseek(f, 0, SEEK_END);
	long const length = ftell(f);
	fseek(f, 0, SEEK_SET);
	uint8_t* data = malloc(length > 0 ? (size_t) length : 1);
	if (data && fread(data, 1, (size_t) length, f) != (size_t) length) {
		free(data);
		data = NULL;
	}
	fclose(f);
	*size = (size_t) length;
	return data;
}

static struct Ami ami;

static void writePicture(const char* path) {
	FILE* f = fopen(path, "wb");
	if (!f) {
		return;
	}
	fprintf(f, "P6\n%d %d\n255\n", AMI_WIDTH, AMI_HEIGHT);
	for (int i = 0; i < AMI_WIDTH * AMI_HEIGHT; i++) {
		uint32_t const c = ami.picture[i];
		uint8_t const rgb[3] = { (uint8_t) (c >> 16), (uint8_t) (c >> 8), (uint8_t) c };
		fwrite(rgb, 1, 3, f);
	}
	fclose(f);
}

static struct ArqDisk* spare[AMI_DRIVES];   // the first drive's disk and SPARE's

static void giveInput(const char* p, int frame) {
	int at, used;
	char sign, what;
	while (p && sscanf(p, " %d%c%c%n", &at, &sign, &what, &used) == 3) {
		p += used;
		char* end;
		int const n = (int) strtol(p, &end, what == 'k' ? 16 : 10);
		p = end;
		bool const down = sign == '+';
		if (at != frame) {
			continue;
		}
		if (what == 'd') {
			amiInsert(&ami, 0, down && n >= 0 && n < AMI_DRIVES ? spare[n] : NULL);
		} else if (what == 'k') {
			uint8_t const bit = (uint8_t) (1 << (n & 7));
			ami.input.keys[n >> 3 & 15] = (uint8_t) (down ? ami.input.keys[n >> 3 & 15] | bit : ami.input.keys[n >> 3 & 15] & ~bit);
		} else if (what == 'p') {
			ami.input.pad[1] = (uint8_t) (down ? n : 0);
		} else if (what == 'a' || what == 'b') {
			ami.input.lines[what == 'b'] = (uint8_t) (down ? n : 0);
		} else {
			*(what == 'x' ? &ami.input.mouseX : &ami.input.mouseY) = down ? n : 0;
		}
	}
}

static uint8_t* systemFile(void* with, const char* name, size_t* size) {
	char path[4096];
	snprintf(path, sizeof(path), "%s/%s", (const char*) with, name);
	return readFile(path, size);
}

int main(int argc, char** argv) {
	if (argc < 4) {
		fprintf(stderr, "amirun <kickstart> <disk.adf or -> <frames> [picture.ppm]\n");
		return 2;
	}
	size_t size = 0;
	uint8_t* data = readFile(argv[1], &size);
	if (!data || !amiSetRom(&ami, data, size)) {
		fprintf(stderr, "no Kickstart\n");
		return 1;
	}
	free(data);
	if (strcmp(argv[2], "-")) {
		data = readFile(argv[2], &size);
		struct ArqDisk* const disk = data ? arqDiskOpen(data, size) : NULL;
		free(data);
		if (!disk) {
			printf("bad disk\n");
			return 1;
		}
		amiInsert(&ami, 0, disk);
	}
	// DISKS=file,file…: the drives after the first, "-" for an empty one
	ami.drives = 1;
	for (char* name = getenv("DISKS") ? strtok(getenv("DISKS"), ",") : NULL; name && ami.drives < AMI_DRIVES; name = strtok(NULL, ",")) {
		data = strcmp(name, "-") ? readFile(name, &size) : NULL;
		amiInsert(&ami, ami.drives++, data ? arqDiskOpen(data, size) : NULL);
		free(data);
	}
	spare[0] = ami.disks[0];
	int spares = 1;
	for (char* name = getenv("SPARE") ? strtok(getenv("SPARE"), ",") : NULL; name && spares < AMI_DRIVES; name = strtok(NULL, ",")) {
		data = readFile(name, &size);
		spare[spares++] = data ? arqDiskOpen(data, size) : NULL;
		free(data);
	}
	ami.ntsc = getenv("NTSC") != NULL;
	for (int i = 0; i < AMI_MODELS; i++) {
		ami.model = getenv("MODEL") && !strcmp(getenv("MODEL"), amiModels[i].key) ? (enum AmiModel) i : ami.model;
	}
	ami.unexpanded = getenv("BARE") != NULL;
	ami.alone = getenv("ALONE") != NULL;
	ami.fastSize = getenv("FAST") ? (uint32_t) atoi(getenv("FAST")) << 20 : 0;
	// WHD=archive, SYSTEM=folder: a hard-disk game, and SAVES=file for what it changes, read if it's there and written
	static struct WhdGame whd;
	if (getenv("WHD")) {
		size_t length = 0, kept = 0;
		uint8_t* const archive = readFile(getenv("WHD"), &length);
		uint8_t* const saves = getenv("SAVES") ? readFile(getenv("SAVES"), &kept) : NULL;
		if (!archive || !whdMake(&whd, archive, length, systemFile, getenv("SYSTEM") ? getenv("SYSTEM") : ".", saves, saves ? kept : 0)) {
			printf("no game: %s\n", archive ? whd.problem : "can't read it");
			return 1;
		}
		free(archive);
		free(saves);
		// PROGRAM=n: another of its programs, from 0
		for (unsigned i = 0; i < whd.programCount; i++) {
			printf("program %u: %s\n", i, whd.programs[i].name);
		}
		whdChoose(&whd, getenv("PROGRAM") ? (unsigned) atoi(getenv("PROGRAM")) : 0);
		ami.ntsc = whd.region ? whd.region == WHD_NTSC : ami.ntsc;
		printf("slave %s%s, %u sectors, disk %016llx, %u stored\n", whd.slave, whd.options, whd.disk.sectors, (unsigned long long) whd.id, whd.stored);
		whdStart(&whd, &ami);
	}
	// HARD=file: a hard disk's sectors
	if (getenv("HARD")) {
		size_t length = 0;
		uint8_t* const sectors = readFile(getenv("HARD"), &length);
		amiHard(&ami, sectors, (uint32_t) (length / 512), NULL, 0);
	}
	static struct AmiDisc disc;
	if (ami.model == AMI_CD32 || ami.model == AMI_CDTV) {
		data = getenv("EXTENDED") ? readFile(getenv("EXTENDED"), &size) : NULL;
		if (!data || !amiSetExtended(&ami, data, size)) {
			printf("no EXTENDED\n");
			return 1;
		}
		free(data);
		ami.input.pads = ami.model == AMI_CD32;
		if (getenv("CD") && !cdOpen(&disc, getenv("CD"), 0)) {
			printf("bad disc\n");
			return 1;
		}
		amiDisc(&ami, disc.with && !getenv("CDAT") ? &disc : NULL);
	}
	bool const eachFrame = getenv("FRAMES") != NULL, states = getenv("STATES") != NULL, unhashed = getenv("NOHASH") != NULL;
	amiPower(&ami);
	uint8_t* const state = malloc(amiStateSize(&ami));
	uLong pictures = crc32(0, NULL, 0), sound = pictures, last = 0;
	int const frames = atoi(argv[3]);
	bool const times = getenv("TIMES") != NULL;
	double total = 0, slowest = 0;
	int worst = 0, over = 0;
	for (int frame = 0; frame < frames; frame++) {
		giveInput(getenv("INPUT"), frame);
		if (getenv("CDAT") && frame == atoi(getenv("CDAT"))) {
			amiDisc(&ami, &disc);
		}
		if (states && frame % 10 == 9) {
			amiSaveState(&ami, state);
			memset(&ami.m, 0xA5, sizeof(ami.m));
			memset(ami.chip, 0xA5, sizeof(ami.chip));
			memset(ami.slow, 0xA5, sizeof(ami.slow));
			if (!amiLoadState(&ami, state, amiStateSize(&ami))) {
				printf("state refused\n");
				return 1;
			}
		}
		struct timespec from, to;
		clock_gettime(CLOCK_MONOTONIC, &from);
		amiRunFrame(&ami);
		clock_gettime(CLOCK_MONOTONIC, &to);
		double const took = (double) (to.tv_sec - from.tv_sec) * 1e3 + (double) (to.tv_nsec - from.tv_nsec) / 1e6;
		total += took;
		worst = took > slowest ? frame : worst;
		slowest = took > slowest ? took : slowest;
		over += took > 1000.0 / 50;
		if (times && frame % 250 == 249) {
			printf("to %d: average %.1f ms, slowest %.1f (frame %d), %d over 20 ms\n", frame + 1, total / 250, slowest, worst, over);
			total = slowest = 0, over = 0;
		}
		if (unhashed && frame + 1 < frames) {
			continue;
		}
		last = crc32(crc32(0, NULL, 0), (const Bytef*) ami.picture, sizeof(ami.picture));
		pictures = crc32(pictures, (const Bytef*) &last, sizeof(last));
		sound = crc32(sound, (const Bytef*) ami.samples, (uInt) ami.soundFrames * 4);
		if (eachFrame) {
			printf("%d %08lx %06x\n", frame, last, (unsigned) amiCpuPc());
		}
	}
	if (getenv("REGS")) {
		const struct AmiChips* const c = &ami.m.chips;
		printf("con %04x %04x %04x %04x fmode %04x dma %04x int %04x %04x window %04x %04x fetch %04x %04x copper %06x %06x now %06x beam %d %d\n", c->con0, c->con1,
			c->con2, c->con3, c->lisa.fmode, c->dmacon, c->intena, c->intreq, c->windowStart, c->windowStop, c->fetchStart, c->fetchStop,
			(unsigned) c->copStart[0], (unsigned) c->copStart[1], (unsigned) c->copPointer, c->v, c->h);
		uint32_t cpu[4096];
		if (amiCpuStateSize() <= sizeof(cpu)) {   // (both processors' begin with D0 to D7 and A0 to A7)
			amiCpuStateSave((uint8_t*) cpu);
			for (int i = 0; i < 16; i++) {
				printf("%c%d %08x%c", i < 8 ? 'd' : 'a', i & 7, (unsigned) cpu[i], (i & 7) == 7 ? '\n' : ' ');
			}
		}
	}
	FILE* const dump = getenv("DUMP") ? fopen(getenv("DUMP"), "wb") : NULL;
	if (dump) {
		fwrite(ami.chip, 1, amiModels[ami.model].chipSize, dump);
		fwrite(ami.slow, 1, amiModels[ami.model].slowSize, dump);
		fclose(dump);
	}
	uLong const memory = crc32(crc32(crc32(0, NULL, 0), ami.chip, amiModels[ami.model].chipSize), ami.slow, amiModels[ami.model].slowSize);
	printf("picture %08lx all %08lx sound %08lx memory %08lx pc %06x\n", last, pictures, sound, memory, (unsigned) amiCpuPc());
	if (argc > 4) {
		writePicture(argv[4]);
	}
	if (getenv("SAVES") && ami.hard) {
		size_t length = 0;
		uint8_t* const saves = whdSaves(&whd, &ami, &length);
		FILE* const f = saves ? fopen(getenv("SAVES"), "wb") : NULL;
		if (f) {
			fwrite(saves, 1, length, f);
			fclose(f);
		}
		printf("saves %zu bytes, %u sectors written\n", length, ami.hardWrites);
		free(saves);
	}
	for (int i = 0; i < ami.drives; i++) {
		struct ArqDisk* const disk = ami.disks[i];
		amiInsert(&ami, i, NULL);
		arqDiskClose(disk);
	}
	cdClose(&disc);
	free(state);
	return 0;
}
