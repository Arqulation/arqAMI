/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "cd.h"

#include "disc.h"

#include <string.h>

static bool readSector(void* with, int32_t lba, uint8_t* sector, uint8_t* subcode) {
	if (sector) {
		uint8_t raw[CD_SECTOR + CD_SUBCODE];
		discReadRaw(with, lba, raw);
		memcpy(sector, raw, CD_SECTOR);
	}
	if (subcode) {
		discReadPw(with, lba, subcode);
	}
	return true;
}

bool cdOpen(struct AmiDisc* disc, const char* path, int index) {
	struct Disc* const d = discOpenIndex(path, index);
	memset(disc, 0, sizeof(*disc));
	if (d) {
		discToc(d, &disc->toc);
		disc->read = readSector;
		disc->with = d;
	}
	return d != NULL;
}

void cdClose(struct AmiDisc* disc) {
	if (disc->with) {
		discClose(disc->with);
	}
	memset(disc, 0, sizeof(*disc));
}
