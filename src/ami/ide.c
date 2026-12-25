/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Gayle's registers as Kickstart's own drivers use them (scsi.device and card.resource, 40.68): the disk's at $DA0000
// and over again at $DA2000, one every four bytes on the upper half of the bus, a second set $1000 further on; a word
// from the disk has its first byte in the upper half. Then what's changed ($DA8000), what's latched ($DA9000), which of
// those interrupt ($DAA000) and the card's timing ($DAB000), with a bit for the disk at the top of the first three. Its
// number is read a bit at a time at $DE1000. What the disk does with its commands is as ATA-1 has it.
#include "ami.h"

#include <string.h>

enum { BUSY = 0x80, READY = 0x40, SEEKED = 0x10, WANTS = 0x08, FAILED = 0x01 };
enum { ABORTED = 0x04, NOT_FOUND = 0x10 };
enum { GAYLE_IDE = 0x80, GAYLE_NUMBER = 0xD0 };

static bool gayle(const struct Ami* a) { return a->model == AMI_A600 || a->model == AMI_A1200; }

// A disk's cylinders, heads and sectors: 16 and 63 for the largest that way of counting has
enum { HEADS = 16, SECTORS = 63 };
static uint32_t cylinders(const struct Ami* a) {
	uint32_t const n = a->hardSectors / (HEADS * SECTORS);
	return n < 16383 ? n : 16383;
}

static void signature(struct AmiIde* d) {
	d->error = d->count = d->sector = 1;
	d->cylinderLow = d->cylinderHigh = d->head = 0;
	d->status = READY | SEEKED;
	d->busy = d->line = d->writing = 0;
	d->left = d->at = d->size = 0;
}

void idePower(struct Ami* a) {
	struct AmiIde* const d = &a->m.ide;
	memset(d, 0, sizeof(*d));
	d->sectors = SECTORS;
	d->heads = HEADS;
	signature(d);
}

bool ideAt(const struct Ami* a, uint32_t address) {
	return gayle(a) && (address >> 16 == 0xDA || address >> 12 == 0xDE1);
}

bool ideAsks(const struct Ami* a) { return a->m.ide.told & a->m.ide.enable & GAYLE_IDE; }

static void ask(struct AmiIde* d) {
	if (!d->line && !(d->control & 2)) {
		d->told |= GAYLE_IDE;
	}
	d->line = 1;
}

static void put(uint8_t* block, unsigned word, uint16_t v) { block[2 * word] = (uint8_t) v, block[2 * word + 1] = (uint8_t) (v >> 8); }
static void putText(uint8_t* block, unsigned word, unsigned words, const char* text) {
	for (unsigned i = 0; i < 2 * words; i++) {
		block[(2 * word + i) ^ 1] = (uint8_t) (*text ? *text++ : ' ');
	}
}

static void identify(const struct Ami* a, uint8_t* p) {
	const struct AmiIde* const d = &a->m.ide;
	memset(p, 0, IDE_SECTOR);
	put(p, 0, 0x0040);   // (a disk that stays in)
	put(p, 1, (uint16_t) cylinders(a));
	put(p, 3, HEADS);
	put(p, 6, SECTORS);
	putText(p, 10, 10, "1");
	putText(p, 23, 4, "1.0");
	putText(p, 27, 20, "arqAMI hard disk");
	put(p, 47, IDE_MOST);
	put(p, 49, 0x0200);   // (it can be told a sector's number)
	put(p, 51, 0x0200);
	put(p, 53, 1);
	uint32_t const track = (uint32_t) d->heads * d->sectors, now = track ? a->hardSectors / track : 0;
	put(p, 54, (uint16_t) (now < 65535 ? now : 65535));
	put(p, 55, d->heads);
	put(p, 56, d->sectors);
	put(p, 57, (uint16_t) (now * track));
	put(p, 58, (uint16_t) (now * track >> 16));
	put(p, 59, d->multiple ? 0x100 | d->multiple : 0);
	put(p, 60, (uint16_t) a->hardSectors);
	put(p, 61, (uint16_t) (a->hardSectors >> 16));
}

// The sector its registers say, or none
static bool where(const struct Ami* a, uint32_t* sector) {
	const struct AmiIde* const d = &a->m.ide;
	uint32_t const cylinder = (uint32_t) d->cylinderHigh << 8 | d->cylinderLow, head = d->head & 15;
	if (d->head & 0x40) {
		*sector = head << 24 | cylinder << 8 | d->sector;
	} else {
		if (!d->sector || d->sector > d->sectors || head >= d->heads) {
			return false;
		}
		*sector = (cylinder * d->heads + head) * d->sectors + d->sector - 1;
	}
	return *sector < a->hardSectors;
}

static uint32_t keptAt(const struct Ami* a, uint32_t sector) {
	uint32_t n = 0;
	while (n < a->kept.count && a->kept.at[n] != sector) {
		n++;
	}
	return n;
}

const uint8_t* ideSector(const struct Ami* a, uint32_t sector) {
	uint32_t const n = keptAt(a, sector);
	return n < a->kept.count ? a->kept.data[n] : a->hard + (size_t) sector * IDE_SECTOR;
}

static void sectorWrite(struct Ami* a, uint32_t sector, const uint8_t* data) {
	uint32_t const n = keptAt(a, sector);
	uint8_t* const to = n < IDE_KEPT ? a->kept.data[n] : a->hard + (size_t) sector * IDE_SECTOR;
	if (n == a->kept.count && n < IDE_KEPT) {
		a->kept.at[a->kept.count++] = sector;
	}
	memcpy(to, data, IDE_SECTOR);
	if (a->hardTouched) {
		a->hardTouched[sector >> 3] |= (uint8_t) (1 << (sector & 7));
	}
	a->hardWrites++;
}

static void step(struct AmiIde* d) {
	d->count--;
	if (d->head & 0x40) {
		uint32_t const n = ((uint32_t) (d->head & 15) << 24 | (uint32_t) d->cylinderHigh << 16 | (uint32_t) d->cylinderLow << 8 | d->sector) + 1;
		d->sector = (uint8_t) n, d->cylinderLow = (uint8_t) (n >> 8), d->cylinderHigh = (uint8_t) (n >> 16);
		d->head = (uint8_t) ((d->head & 0xF0) | (n >> 24 & 15));
	} else if (++d->sector > d->sectors) {
		d->sector = 1;
		uint8_t const head = (uint8_t) ((d->head & 15) + 1);
		d->head = (uint8_t) ((d->head & 0xF0) | (head < d->heads ? head : 0));
		if (head >= d->heads && !++d->cylinderLow) {
			d->cylinderHigh++;
		}
	}
}

static void finish(struct AmiIde* d, uint8_t error) {
	d->error = error;
	d->status = READY | SEEKED | (error ? FAILED : 0);
	d->size = d->at = d->left = 0;
	d->writing = 0;
	ask(d);
}

// The next block of a read or a write
static unsigned blockSectors(const struct AmiIde* d) {
	unsigned const most = (d->command == 0xC4 || d->command == 0xC5) && d->multiple ? d->multiple : 1;
	return d->left < most ? d->left : most;
}

static void readBlock(struct Ami* a) {
	struct AmiIde* const d = &a->m.ide;
	unsigned const n = blockSectors(d);
	for (unsigned i = 0; i < n; i++) {
		uint32_t sector;
		if (!where(a, &sector)) {
			finish(d, NOT_FOUND);
			return;
		}
		memcpy(d->block + i * IDE_SECTOR, ideSector(a, sector), IDE_SECTOR);
		step(d);
	}
	d->left = (uint16_t) (d->left - n);
	d->size = (uint16_t) (n * IDE_SECTOR);
	d->at = 0;
	d->status = READY | SEEKED | WANTS;
	ask(d);
}

static void writeWants(struct AmiIde* d) {
	d->size = (uint16_t) (blockSectors(d) * IDE_SECTOR);
	d->at = 0;
	d->status = READY | SEEKED | WANTS;
}

static void writeBlock(struct Ami* a) {
	struct AmiIde* const d = &a->m.ide;
	unsigned const n = d->size / IDE_SECTOR;
	for (unsigned i = 0; i < n; i++) {
		uint32_t sector;
		if (!where(a, &sector)) {
			finish(d, NOT_FOUND);
			return;
		}
		sectorWrite(a, sector, d->block + i * IDE_SECTOR);
		step(d);
	}
	d->left = (uint16_t) (d->left - n);
	if (!d->left) {
		finish(d, 0);
		return;
	}
	writeWants(d);
	ask(d);
}

// What a command comes to, once it's done
static void act(struct Ami* a) {
	struct AmiIde* const d = &a->m.ide;
	uint8_t const c = d->command;
	if (d->writing) {
		writeBlock(a);
	} else if (c == 0xEC) {
		identify(a, d->block);
		d->left = 0;
		d->size = IDE_SECTOR;
		d->at = 0;
		d->status = READY | SEEKED | WANTS;
		ask(d);
	} else if (c == 0x20 || c == 0x21 || (c == 0xC4 && d->multiple)) {
		readBlock(a);
	} else if (c == 0x40 || c == 0x41) {
		uint32_t sector;
		bool good = true;
		for (; d->left && good; d->left--) {
			good = where(a, &sector);
			if (good) {
				step(d);
			}
		}
		finish(d, good ? 0 : NOT_FOUND);
	} else if (c == 0x90) {
		signature(d);
		ask(d);
	} else if (c == 0x91) {
		d->sectors = d->count ? d->count : SECTORS;
		d->heads = (uint8_t) ((d->head & 15) + 1);
		finish(d, 0);
	} else if (c == 0xC6) {
		bool const good = d->count <= IDE_MOST && !(d->count & (d->count - 1));
		d->multiple = good ? d->count : 0;
		finish(d, good ? 0 : ABORTED);
	} else if (c >> 4 == 1 || c >> 4 == 7 || c == 0xEF || c == 0xE7 || (c >= 0xE0 && c <= 0xE3) || c == 0xE6) {
		finish(d, 0);   // (seeks, features, its cache and its rest)
	} else if (c == 0xE5) {
		d->count = 0xFF;   // (it isn't resting)
		finish(d, 0);
	} else {
		finish(d, ABORTED);
	}
}

static void command(struct AmiIde* d, uint8_t c) {
	d->command = c;
	d->line = 0;
	d->error = 0;
	d->writing = 0;
	d->at = d->size = 0;
	d->left = d->count ? d->count : 256;
	if (c == 0x30 || c == 0x31 || (c == 0xC5 && d->multiple)) {
		// (The first block of a write is asked for with no interrupt)
		d->writing = 1;
		writeWants(d);
		return;
	}
	d->status = BUSY;
	d->busy = 2;
}

void ideLine(struct Ami* a) {
	struct AmiIde* const d = &a->m.ide;
	if (d->busy && !--d->busy) {
		act(a);
	}
}

static uint16_t dataRead(struct AmiIde* d) {
	if (!(d->status & WANTS) || d->writing || d->at + 2 > d->size) {
		return 0xFFFF;
	}
	uint16_t const v = (uint16_t) (d->block[d->at] << 8 | d->block[d->at + 1]);
	d->at = (uint16_t) (d->at + 2);
	if (d->at == d->size) {
		d->status = d->left ? BUSY : READY | SEEKED;
		d->busy = d->left ? 1 : 0;
	}
	return v;
}

static void dataWrite(struct AmiIde* d, uint16_t v) {
	if (!(d->status & WANTS) || !d->writing || d->at + 2 > d->size) {
		return;
	}
	d->block[d->at] = (uint8_t) (v >> 8), d->block[d->at + 1] = (uint8_t) v;
	d->at = (uint16_t) (d->at + 2);
	if (d->at == d->size) {
		d->status = BUSY;
		d->busy = 1;
	}
}

uint16_t ideRead(struct Ami* a, uint32_t address, bool upper) {
	struct AmiIde* const d = &a->m.ide;
	if (address >> 16 == 0xDE) {
		bool const bit = d->identity < 8 && GAYLE_NUMBER << d->identity & 0x80;
		d->identity = (uint8_t) (d->identity + (d->identity < 8));
		return bit ? 0xFFFF : 0x7FFF;
	}
	unsigned const reg = address >> 2 & 7;
	switch (address >> 12 & 15) {
	case 8: return (uint16_t) ((d->change & 0x7F) << 8 | (d->line ? GAYLE_IDE << 8 : 0) | 0xFF);
	case 9: return (uint16_t) (d->told << 8 | 0xFF);
	case 10: return (uint16_t) (d->enable << 8 | 0xFF);
	case 11: return (uint16_t) (d->config << 8 | 0xFF);
	case 0: case 2: break;
	case 1: case 3:
		if (!a->hard || reg != 6) {
			return 0xFFFF;
		}
		return (uint16_t) ((d->head & 0x10 ? 0 : d->status) << 8 | 0xFF);
	default: return 0xFFFF;
	}
	if (!a->hard) {
		return 0xFFFF;
	}
	if (!reg) {
		return dataRead(d);
	}
	uint8_t v = 0;
	switch (reg) {
	case 1: v = d->error; break;
	case 2: v = d->count; break;
	case 3: v = d->sector; break;
	case 4: v = d->cylinderLow; break;
	case 5: v = d->cylinderHigh; break;
	case 6: v = d->head | 0xA0; break;
	case 7:
		// (There's no second disk: the first answers for it, that it isn't ready)
		v = d->head & 0x10 ? 0 : d->status;
		if (upper) {
			d->line = 0;
		}
		break;
	}
	return (uint16_t) (v << 8 | 0xFF);
}

void ideWrite(struct Ami* a, uint32_t address, uint16_t data, bool upper, bool lower) {
	struct AmiIde* const d = &a->m.ide;
	uint8_t const v = (uint8_t) (data >> 8);
	if (address >> 16 == 0xDE) {
		d->identity = 0;
		return;
	}
	unsigned const reg = address >> 2 & 7;
	if (!upper) {
		return;
	}
	switch (address >> 12 & 15) {
	case 8: d->change = v; return;
	case 9: d->told &= v; return;   // (a zero clears one)
	case 10: d->enable = v; return;
	case 11: d->config = v & 15; return;
	case 0: case 2: break;
	case 1: case 3:
		if (a->hard && reg == 6) {
			if (v & 4) {
				signature(d);
				d->status = BUSY;
			} else if (d->control & 4) {
				d->status = READY | SEEKED;
			}
			d->control = v;
		}
		return;
	default: return;
	}
	if (!a->hard) {
		return;
	}
	if (!reg) {
		if (lower) {
			dataWrite(d, data);
		}
		return;
	}
	if (d->status & BUSY) {
		return;
	}
	switch (reg) {
	case 2: d->count = v; break;
	case 3: d->sector = v; break;
	case 4: d->cylinderLow = v; break;
	case 5: d->cylinderHigh = v; break;
	case 6: d->head = v; break;
	case 7:
		if (!(d->head & 0x10) || v == 0x90) {
			command(d, v);
		}
		break;
	}
}

void ideLoaded(struct Ami* a) {
	struct AmiIde* const d = &a->m.ide;
	d->size = d->size <= sizeof(d->block) ? d->size & 0xFFFE : 0;
	d->at = d->at < d->size ? d->at & 0xFFFE : 0;
	d->left = d->left <= 256 ? d->left : 0;
	d->multiple = d->multiple <= IDE_MOST ? d->multiple : 0;
	d->sectors = d->sectors ? d->sectors : SECTORS;
	d->heads = d->heads ? d->heads : 1;
	if (d->writing && !d->size) {
		d->writing = 0;
		d->status = READY | SEEKED;
	}
}
