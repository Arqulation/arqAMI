/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Headless runner: amirun <kickstart> <disk.adf, or - for none> <frames> [picture.ppm]
// Runs the A500 for a number of frames and prints a line: the CRC-32s of the last picture, of every picture
// and of the memory, and the 68000's PC. In the environment:
//   NTSC=1      a 60 Hz machine
//   FRAMES=1    a line a frame: its number, its picture's CRC-32 and the PC
//   DUMP=file  the chip memory and then the slow, at the end
//   STATES=1    saves and loads a state every 10 frames, through a machine filled with other bytes
#include "ami/ami.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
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
	ami.ntsc = getenv("NTSC") != NULL;
	bool const eachFrame = getenv("FRAMES") != NULL, states = getenv("STATES") != NULL;
	amiPower(&ami);
	uint8_t* const state = malloc(amiStateSize(&ami));
	uLong pictures = crc32(0, NULL, 0), last = 0;
	int const frames = atoi(argv[3]);
	for (int frame = 0; frame < frames; frame++) {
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
		amiRunFrame(&ami);
		last = crc32(crc32(0, NULL, 0), (const Bytef*) ami.picture, sizeof(ami.picture));
		pictures = crc32(pictures, (const Bytef*) &last, sizeof(last));
		if (eachFrame) {
			printf("%d %08lx %06x\n", frame, last, (unsigned) amiCpuPc());
		}
	}
	FILE* const dump = getenv("DUMP") ? fopen(getenv("DUMP"), "wb") : NULL;
	if (dump) {
		fwrite(ami.chip, 1, amiModels[ami.model].chipSize, dump);
		fwrite(ami.slow, 1, amiModels[ami.model].slowSize, dump);
		fclose(dump);
	}
	uLong const memory = crc32(crc32(crc32(0, NULL, 0), ami.chip, amiModels[ami.model].chipSize), ami.slow, amiModels[ami.model].slowSize);
	printf("picture %08lx all %08lx memory %08lx pc %06x\n", last, pictures, memory, (unsigned) amiCpuPc());
	if (argc > 4) {
		writePicture(argv[4]);
	}
	amiInsert(&ami, 0, NULL);
	free(state);
	return 0;
}
