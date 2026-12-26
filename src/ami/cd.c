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

static uint32_t little(const uint8_t* p) { return p[0] | (uint32_t) p[1] << 8 | (uint32_t) p[2] << 16 | (uint32_t) p[3] << 24; }

static bool nameIs(const uint8_t* name, unsigned length, const char* wanted) {
	unsigned i = 0;
	for (; wanted[i]; i++) {
		if (i >= length || (name[i] >= 'a' && name[i] <= 'z' ? name[i] - 32 : name[i]) != wanted[i]) {
			return false;
		}
	}
	return i == length || name[i] == ';';
}

bool cdForCdtv(const struct AmiDisc* disc) {
	uint8_t raw[CD_SECTOR];
	const uint8_t* const p = raw + (disc->read && disc->read(disc->with, 16, raw, NULL) && raw[15] == 2 ? 24 : 16);
	if (!disc->read || memcmp(p + 1, "CD001", 5)) {
		return false;
	}
	// (The part that's the application's: two letters, a length and as many bytes, over and over)
	bool cdtv = false;
	for (unsigned i = 884; i + 8 < 1395 && p[i] && !cdtv; i += 4u + (unsigned) (p[i + 2] << 8 | p[i + 3])) {
		cdtv = p[i] == 'T' && p[i + 1] == 'M' && (p[i + 4] || p[i + 5] || (p[i + 6] << 8 | p[i + 7]) > 2048);
	}
	uint32_t const at = little(p + 158), sectors = little(p + 166) / 2048;
	for (uint32_t i = 0; cdtv && i < sectors && i < 64 && at + i < disc->toc.tracks[100].lba; i++) {
		disc->read(disc->with, (int32_t) (at + i), raw, NULL);
		const uint8_t* const folder = raw + (raw[15] == 2 ? 24 : 16);
		for (unsigned k = 0; k < 2048 - 33 && folder[k] > 33 && k + 33 + folder[k + 32] <= 2048; k += folder[k]) {
			if (nameIs(folder + k + 33, folder[k + 32], "CDTV.TM")) {
				return true;
			}
		}
	}
	return false;
}
