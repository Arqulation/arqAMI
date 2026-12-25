/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "hard.h"

#include <stdlib.h>
#include <string.h>

enum { SECTOR = 512, HEADS = 16, TRACK = 63, CYLINDER = HEADS * TRACK, TABLE = 72, NAME = 30, MAPPED = 127 * 32 };
enum { HEADER = 2, LIST = 16, ROOT = 1, FOLDER = 2, FILE_ = -3 };
#define DOS_TYPE 0x444F5303u

// A block's longs, and the places of some
enum { KEY = 1, HIGH = 2, HASHES = 3, FIRST = 4, SUM = 5, ENTRIES = 6, BITMAP_GOOD = 78, BITMAPS = 79, BITMAP_MORE = 104, BYTES = 81, TITLE = 108,
	CHAIN = 124, PARENT = 125, EXTENSION = 126, KIND = 127, ROOT_MAPS = 25 };

static uint8_t* block(const struct AmiHard* h, uint32_t n) { return h->data + (size_t) (h->volume + n) * SECTOR; }
static uint32_t get(const uint8_t* b, unsigned at) { b += 4 * at; return (uint32_t) b[0] << 24 | (uint32_t) b[1] << 16 | (uint32_t) b[2] << 8 | b[3]; }
static void put(uint8_t* b, unsigned at, uint32_t v) { b += 4 * at; b[0] = (uint8_t) (v >> 24), b[1] = (uint8_t) (v >> 16), b[2] = (uint8_t) (v >> 8), b[3] = (uint8_t) v; }

// Has the longs add up to nothing
static void sum(uint8_t* b, unsigned at, unsigned longs) {
	uint32_t v = 0;
	put(b, at, 0);
	for (unsigned i = 0; i < longs; i++) {
		v += get(b, i);
	}
	put(b, at, 0 - v);
}

static uint8_t upper(uint8_t c) { return (c >= 'a' && c <= 'z') || (c >= 0xE0 && c <= 0xFE && c != 0xF7) ? (uint8_t) (c - 32) : c; }

static unsigned hash(const uint8_t* name, unsigned length) {
	uint32_t v = length;
	for (unsigned i = 0; i < length; i++) {
		v = (v * 13 + upper(name[i])) & 0x7FF;
	}
	return v % TABLE;
}

static void title(uint8_t* b, unsigned at, const char* name, size_t length) {
	b[4 * at] = (uint8_t) length;
	memcpy(b + 4 * at + 1, name, length);
}

// The next block that's free: the root's is in the middle
static uint32_t give(struct AmiHard* h) {
	h->next += h->next == h->root;
	if (h->next >= h->blocks) {
		h->full = true;
		return 0;
	}
	return h->next++;
}

bool hardMake(struct AmiHard* h, size_t size, const char* name) {
	memset(h, 0, sizeof(*h));
	uint32_t const wanted = (uint32_t) (size / SECTOR) + 2 * CYLINDER;
	uint32_t const cylinders = wanted / CYLINDER + 2;
	h->sectors = cylinders * CYLINDER;
	h->data = calloc(h->sectors, SECTOR);
	if (!h->data) {
		return false;
	}
	h->volume = CYLINDER;
	h->blocks = h->sectors - CYLINDER;
	h->root = (h->blocks + 1) / 2;
	h->next = 2;

	// The table of partitions, by what the drivers' own headers have (devices/hardblocks.h), and its one
	uint8_t* const rdb = h->data;
	memcpy(rdb, "RDSK", 4);
	put(rdb, 1, 64);
	put(rdb, 3, 7);
	put(rdb, 4, SECTOR);
	put(rdb, 5, 0x07);   // (the last disk, on the last unit there is)
	put(rdb, 6, UINT32_MAX);
	put(rdb, 7, 1);
	for (unsigned i = 8; i < 16; i++) {
		put(rdb, i, UINT32_MAX);
	}
	put(rdb, 16, cylinders);
	put(rdb, 17, TRACK);
	put(rdb, 18, HEADS);
	put(rdb, 19, 1);
	put(rdb, 20, cylinders);
	put(rdb, 24, cylinders);
	put(rdb, 25, cylinders);
	put(rdb, 26, 3);
	put(rdb, 33, CYLINDER - 1);
	put(rdb, 34, 1);
	put(rdb, 35, cylinders - 1);
	put(rdb, 36, CYLINDER);
	sum(rdb, 2, 64);
	uint8_t* const part = h->data + SECTOR;
	memcpy(part, "PART", 4);
	put(part, 1, 64);
	put(part, 3, 7);
	put(part, 4, UINT32_MAX);
	put(part, 5, 1);   // (it can be booted)
	title(part, 9, "DH0", 3);
	static uint32_t const environment[17] = { 16, 128, 0, HEADS, 1, TRACK, 2, 0, 0, 1, 0, 30, 0, 0x1FE00, 0x7FFFFFFE, 0, DOS_TYPE };
	for (unsigned i = 0; i < 17; i++) {
		put(part, 32 + i, i == 10 ? cylinders - 1 : environment[i]);
	}
	sum(part, 2, 64);

	put(block(h, 0), 0, DOS_TYPE);
	uint8_t* const root = block(h, h->root);
	put(root, 0, HEADER);
	put(root, HASHES, TABLE);
	put(root, KIND, ROOT);
	size_t const length = strlen(name);
	title(root, TITLE, name, length < NAME ? length : NAME);
	return true;
}

static uint32_t find(const struct AmiHard* h, uint32_t folder, const char* name, unsigned length) {
	uint32_t n = get(block(h, folder), ENTRIES + hash((const uint8_t*) name, length));
	for (; n; n = get(block(h, n), CHAIN)) {
		const uint8_t* const t = block(h, n) + 4 * TITLE;
		bool same = t[0] == length;
		for (unsigned i = 0; i < length && same; i++) {
			same = upper(t[1 + i]) == upper((uint8_t) name[i]);
		}
		if (same) {
			return n;
		}
	}
	return 0;
}

static uint32_t enter(struct AmiHard* h, uint32_t folder, const char* name, unsigned length, int32_t kind) {
	uint32_t const n = give(h);
	if (!n) {
		return 0;
	}
	uint8_t* const b = block(h, n);
	put(b, 0, HEADER);
	put(b, KEY, n);
	put(b, PARENT, folder);
	put(b, KIND, (uint32_t) kind);
	title(b, TITLE, name, length);
	uint8_t* const f = block(h, folder);
	unsigned const at = ENTRIES + hash((const uint8_t*) name, length);
	uint32_t last = get(f, at);
	if (!last) {
		put(f, at, n);
		return n;
	}
	while (get(block(h, last), CHAIN)) {
		last = get(block(h, last), CHAIN);
	}
	put(block(h, last), CHAIN, n);
	return n;
}

bool hardAdd(struct AmiHard* h, const char* path, const uint8_t* data, uint32_t size) {
	uint32_t folder = h->root;
	for (;;) {
		while (*path == '/') {
			path++;
		}
		size_t const length = strcspn(path, "/");
		if (!length) {
			return !data;
		}
		unsigned const name = length < NAME ? (unsigned) length : NAME;   // (the file system cuts longer ones, looking for them too)
		bool const last = !path[length];
		uint32_t n = find(h, folder, path, name);
		if (last && data) {
			if (n) {
				return false;
			}
			n = enter(h, folder, path, name, FILE_);
			if (!n) {
				return false;
			}
			put(block(h, n), BYTES, size);
			uint32_t const header = n;
			// Its blocks, 72 to a list, the first at the list's end
			unsigned in = 0;
			for (uint32_t at = 0; at < size; at += SECTOR, in++) {
				if (in == TABLE) {
					uint32_t const more = give(h);
					if (!more) {
						return false;
					}
					put(block(h, n), EXTENSION, more);
					uint8_t* const b = block(h, more);
					put(b, 0, LIST);
					put(b, KEY, more);
					put(b, PARENT, header);
					put(b, KIND, (uint32_t) FILE_);
					n = more;
					in = 0;
				}
				uint32_t const d = give(h);
				if (!d) {
					return false;
				}
				memcpy(block(h, d), data + at, size - at < SECTOR ? size - at : SECTOR);
				put(block(h, n), ENTRIES + TABLE - 1 - in, d);
				put(block(h, n), HIGH, in + 1);
				if (!at) {
					put(block(h, n), FIRST, d);
				}
			}
			return true;
		}
		n = n ? n : enter(h, folder, path, name, FOLDER);
		if (!n || (int32_t) get(block(h, n), KIND) != FOLDER) {
			return false;
		}
		folder = n;
		path += length;
	}
}

static void sumAll(struct AmiHard* h, uint32_t n) {
	uint8_t* const b = block(h, n);
	int32_t const kind = (int32_t) get(b, KIND);
	if (kind == FILE_) {
		for (uint32_t m = get(b, EXTENSION); m; m = get(block(h, m), EXTENSION)) {
			sum(block(h, m), SUM, 128);
		}
	} else {
		for (unsigned i = 0; i < TABLE; i++) {
			for (uint32_t m = get(b, ENTRIES + i); m; m = get(block(h, m), CHAIN)) {
				sumAll(h, m);
			}
		}
	}
	sum(b, SUM, 128);
}

void hardFinish(struct AmiHard* h) {
	uint32_t const maps = (h->blocks - 2 + MAPPED - 1) / MAPPED;
	uint8_t* const root = block(h, h->root);
	uint32_t list = h->root;
	unsigned in = 0;
	for (uint32_t i = 0; i < maps; i++) {
		if (in == (list == h->root ? ROOT_MAPS : 127)) {
			uint32_t const more = give(h);
			if (!more) {
				return;
			}
			put(block(h, list), list == h->root ? BITMAP_MORE : 127, more);
			list = more;
			in = 0;
		}
		uint32_t const n = give(h);
		if (!n) {
			return;
		}
		put(block(h, list), (list == h->root ? BITMAPS : 0) + in++, n);
	}
	put(root, BITMAP_GOOD, UINT32_MAX);
	// A bit for each block that's free, from the third on
	list = h->root;
	in = 0;
	for (uint32_t i = 0; i < maps; i++) {
		if (in == (list == h->root ? ROOT_MAPS : 127)) {
			list = get(block(h, list), list == h->root ? BITMAP_MORE : 127);
			in = 0;
		}
		uint8_t* const b = block(h, get(block(h, list), (list == h->root ? BITMAPS : 0) + in++));
		for (uint32_t k = 0; k < MAPPED; k++) {
			uint32_t const n = 2 + i * MAPPED + k;
			if (n < h->blocks && n >= h->next && n != h->root) {
				put(b, 1 + k / 32, get(b, 1 + k / 32) | 1u << (k % 32));
			}
		}
		sum(b, 0, 128);
	}
	sumAll(h, h->root);
}

// --- Reading one back

static const uint8_t* viewed(const struct HardView* v, uint32_t n) { return v->sector(v->with, v->volume + (n < v->blocks ? n : 0)); }

struct Walk {
	const struct HardView* view;
	void (*file)(void*, const char*, uint32_t, uint32_t);
	void* with;
	uint32_t left;                 // the headers it may still look at
	char path[HARD_PATH];
};

static void walk(struct Walk* w, uint32_t folder, size_t length, int depth) {
	for (unsigned i = 0; i < TABLE; i++) {
		for (uint32_t n = get(viewed(w->view, folder), ENTRIES + i); n > 1 && n < w->view->blocks && w->left; ) {
			w->left--;
			const uint8_t* const b = viewed(w->view, n);
			uint32_t const next = get(b, CHAIN), size = get(b, BYTES);
			int32_t const kind = (int32_t) get(b, KIND);
			size_t const name = b[4 * TITLE] <= NAME ? b[4 * TITLE] : NAME;
			if (get(b, 0) == HEADER && length + name + 2 < HARD_PATH) {
				memcpy(w->path + length, b + 4 * TITLE + 1, name);
				w->path[length + name] = 0;
				if (kind == FILE_) {
					w->file(w->with, w->path, n, size);
				} else if (kind == FOLDER && depth < 24) {
					w->path[length + name] = '/';
					walk(w, n, length + name + 1, depth + 1);
				}
			}
			n = next;
		}
	}
}

void hardFiles(const struct HardView* v, void (*file)(void*, const char*, uint32_t, uint32_t), void* with) {
	struct Walk w = { .view = v, .file = file, .with = with, .left = v->blocks };
	walk(&w, v->root, 0, 0);
}

// Its blocks in order: what's done with each, until that's false
static bool blocksOf(const struct HardView* v, uint32_t header, bool (*each)(void*, uint32_t), void* with) {
	uint32_t list = header;
	for (uint32_t left = v->blocks / TABLE + 2; list > 1 && list < v->blocks && left; left--) {
		for (unsigned i = 0; i < TABLE; i++) {
			uint32_t const n = get(viewed(v, list), ENTRIES + TABLE - 1 - i);
			if (n < 2 || n >= v->blocks) {
				break;
			}
			if (!each(with, n)) {
				return false;
			}
		}
		list = get(viewed(v, list), EXTENSION);
		if (list && !each(with, 0)) {
			return false;
		}
	}
	return true;
}

struct Read { const struct HardView* view; uint8_t* out; uint32_t at, size; };
static bool readOne(void* with, uint32_t n) {
	struct Read* const r = with;
	uint32_t const left = r->size - r->at, some = left < SECTOR ? left : SECTOR;
	if (n) {
		memcpy(r->out + r->at, viewed(r->view, n), some);
		r->at += some;
	}
	return r->at < r->size;
}

bool hardRead(const struct HardView* v, uint32_t header, uint8_t* out, uint32_t size) {
	struct Read r = { v, out, 0, size };
	if (size) {
		blocksOf(v, header, readOne, &r);
	}
	return r.at == size;
}

static bool untouched(void* with, uint32_t n) {
	const struct HardView* const v = with;
	uint32_t const sector = v->volume + n;
	return !n || !(v->touched[sector >> 3] >> (sector & 7) & 1);
}
bool hardTouched(const struct HardView* v, uint32_t header) {
	struct HardView same = *v;
	return !blocksOf(v, header, untouched, &same);
}
