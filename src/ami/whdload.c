/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "whdload.h"

#include "lha.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// (The machine's own, so that nothing on the disk asks for what isn't there)
static const char preferences[] = "NoNetwork\nSplashDelay=0\nConfigDelay=-1\nReadDelay=0\nWriteDelay=0\n";
enum { KICK_SPACE = 600 << 10 };   // (a Kickstart, and what goes with it)
static const char* const kickstarts[] = { "kick33180.A500", "kick34005.A500", "kick40063.A600", "kick40068.A1200", "kick40068.A4000" };

static bool sameLetters(const char* a, const char* b, size_t n) {
	for (size_t i = 0; i < n; i++) {
		char const x = a[i] >= 'A' && a[i] <= 'Z' ? (char) (a[i] + 32) : a[i], y = b[i] >= 'A' && b[i] <= 'Z' ? (char) (b[i] + 32) : b[i];
		if (x != y) {
			return false;
		}
	}
	return true;
}
static bool same(const char* a, const char* b) { return strlen(a) == strlen(b) && sameLetters(a, b, strlen(a)); }
static bool endsIn(const char* a, const char* end) {
	return strlen(a) >= strlen(end) && same(a + strlen(a) - strlen(end), end);
}
static size_t folderOf(const char* path) {
	const char* const last = strrchr(path, '/');
	return last ? (size_t) (last - path) : 0;
}

// --- Icons, whose tool types have a game's options

static uint32_t get(const uint8_t* p, int bytes) {
	uint32_t v = 0;
	while (bytes--) {
		v = v << 8 | *p++;
	}
	return v;
}

// An icon's tool types: how many, and where the first is. After the icon itself come its window, two pictures and the
// program it opens, those that it has
static uint32_t toolTypes(const uint8_t* p, size_t size, size_t* at) {
	if (size < 78 || get(p, 2) != 0xE310 || !get(p + 54, 4)) {
		return 0;
	}
	size_t n = 78 + (get(p + 66, 4) ? 56 : 0);
	for (int i = 0; i < 2; i++) {
		if (get(p + 22 + 4 * i, 4)) {
			if (n + 20 > size) {
				return 0;
			}
			uint32_t const width = get(p + n + 4, 2), height = get(p + n + 6, 2), depth = get(p + n + 8, 2);
			n += 20 + (get(p + n + 10, 4) && depth <= 8 ? (size_t) ((width + 15) / 16) * 2 * height * depth : 0);
		}
	}
	if (get(p + 50, 4)) {
		if (n > size || size - n < 4 || get(p + n, 4) > size - n - 4) {
			return 0;
		}
		n += 4 + get(p + n, 4);
	}
	if (n > size || size - n < 4) {
		return 0;
	}
	*at = n + 4;
	return get(p + n, 4) / 4;
}

// WHDLoad's options that change how a game runs, and not the player's own machine's (its paths, keys and delays)
static const char* const switches[] = { "BranchCache", "ButtonWait", "Cache", "ChipNoCache", "DCache", "ExpChip", "FullChip", "NoAutoVec", "NoCache",
	"NoFilter", "NoFlushMem", "NoMMU", "NoResInt", "NoVBRMove", "NTSC", "PAL", "StoreBuffer", "SuperScalar", "WriteCache", NULL };
static const char* const values[] = { "AddChipMem", "AddExpMem", "Custom", "Custom1", "Custom2", "Custom3", "Custom4", "Custom5", "Data", "MemConfig", NULL };

static bool listed(const char* const* list, const char* text, size_t length) {
	for (; *list; list++) {
		if (strlen(*list) == length && sameLetters(*list, text, length)) {
			return true;
		}
	}
	return false;
}

static void addOption(char* options, const char* text, size_t length, const char* value) {
	size_t at = strlen(options);
	if (at + length + (value ? 2 * strlen(value) + 5 : 2) >= HARD_PATH / 2) {
		return;
	}
	options[at++] = ' ';
	memcpy(options + at, text, length);
	at += length;
	if (value) {
		options[at++] = '=';
		options[at++] = '"';
		for (; *value; value++) {
			if (*value == '"' || *value == '*') {
				options[at++] = '*';
			}
			options[at++] = *value;
		}
		options[at++] = '"';
	}
	options[at] = 0;
}

// The slave an icon starts, with its options. False when it isn't one of WHDLoad's
static bool readIcon(const uint8_t* p, size_t size, char* slave, char* options) {
	size_t at;
	uint32_t const count = toolTypes(p, size, &at);
	slave[0] = options[0] = 0;
	for (uint32_t i = 1; i < count && size - at >= 4; i++) {   // (count: with the zero at the list's end)
		uint32_t const length = get(p + at, 4);
		at += 4;
		if (length > size - at) {
			break;
		}
		char text[HARD_PATH / 2];
		size_t const some = length < sizeof(text) ? length : sizeof(text) - 1;
		memcpy(text, p + at, some);
		text[some] = 0;
		at += length;
		char* const equals = strchr(text, '=');
		size_t const name = equals ? (size_t) (equals - text) : strlen(text);
		if (equals && name == 5 && sameLetters(text, "Slave", 5)) {
			snprintf(slave, HARD_PATH / 2, "%s", equals + 1);
		} else if (!equals && listed(switches, text, name)) {
			addOption(options, text, name, NULL);
		} else if (equals && equals[1] && listed(values, text, name)) {
			const char* v = equals + 1;
			char number[16];
			if (*v == '$') {   // (hexadecimal only does in an icon)
				snprintf(number, sizeof(number), "%lu", strtoul(v + 1, NULL, 16));
				v = number;
			}
			addOption(options, text, name, v);
		}
	}
	return slave[0];
}

// --- The archive

static uint8_t* unpacked(const struct ArqLha* a) {
	uint8_t* const p = malloc((size_t) a->unpackedSize + 1);
	if (p && !arqLhaUnpack(a, p)) {
		free(p);
		return NULL;
	}
	return p;
}

// The slave to start and its options: an icon's whose slave is there, the first beside the slave if there are more;
// or without one the first slave
static bool chooseSlave(struct WhdGame* g, const uint8_t* archive, size_t size) {
	struct ArqLha a, b;
	bool chosen = false;
	arqLhaOpen(&a, archive, size);
	while (!chosen && arqLhaNext(&a)) {
		if (a.folder || !endsIn(a.path, ".info") || a.unpackedSize > 1 << 20) {
			continue;
		}
		uint8_t* const icon = unpacked(&a);
		char slave[HARD_PATH / 2], options[HARD_PATH / 2], path[HARD_PATH + 1];
		if (icon && readIcon(icon, a.unpackedSize, slave, options)) {
			size_t const folder = folderOf(a.path);
			snprintf(path, sizeof(path), "%.*s%s%s", (int) folder, a.path, folder ? "/" : "", slave);
			arqLhaOpen(&b, archive, size);
			while (!chosen && arqLhaNext(&b)) {
				if (!b.folder && same(b.path, path)) {
					strcpy(g->slave, b.path);
					strcpy(g->options, options);
					chosen = true;
				}
			}
		}
		free(icon);
	}
	arqLhaOpen(&a, archive, size);
	while (!chosen && arqLhaNext(&a)) {
		if (!a.folder && endsIn(a.path, ".slave")) {
			strcpy(g->slave, a.path);
			chosen = true;
		}
	}
	return chosen;
}

// WHDLoad itself: the program, or the package it comes in
static uint8_t* findWhdload(WhdSystem system, void* with, size_t* size) {
	uint8_t* p = system(with, "WHDLoad", size);
	if (p && *size > 4 && get(p, 4) == 0x3F3) {   // (what a program starts with)
		return p;
	}
	free(p);
	size_t all = 0;
	uint8_t* const package = system(with, "WHDLoad_usr.lha", &all);
	p = NULL;
	struct ArqLha a;
	arqLhaOpen(&a, package, package ? all : 0);
	while (package && !p && arqLhaNext(&a)) {
		if (same(a.path, "WHDLoad/C/WHDLoad")) {
			p = unpacked(&a);
			*size = a.unpackedSize;
		}
	}
	free(package);
	return p;
}

// --- What was saved: "arqAMIhd", 1, then for each file its path's length and its size, or ~0 for one that's gone, all
// longs with the high byte first; its path and its contents

enum { SAVES_HEAD = 12 };
#define GONE UINT32_MAX

static bool nextSave(const uint8_t* p, size_t size, size_t* at, char* path, const uint8_t** data, uint32_t* length) {
	if (size - *at < 8) {
		return false;
	}
	uint32_t const name = get(p + *at, 4);
	*length = get(p + *at + 4, 4);
	*at += 8;
	uint32_t const some = *length == GONE ? 0 : *length;
	if (!name || name >= HARD_PATH || name > size - *at || some > size - *at - name) {
		return false;
	}
	memcpy(path, p + *at, name);
	path[name] = 0;
	*data = p + *at + name;
	*at += (size_t) name + some;
	return true;
}

static struct WhdFile* findFile(struct WhdGame* g, const char* path) {
	for (size_t i = 0; i < g->count; i++) {
		if (same(g->files[i].path, path)) {
			return &g->files[i];
		}
	}
	return NULL;
}

static struct WhdFile* addFile(struct WhdGame* g, const char* path) {
	if (g->count == g->room) {
		size_t const room = g->room ? 2 * g->room : 256;
		struct WhdFile* const more = realloc(g->files, room * sizeof(*more));
		if (!more) {
			return NULL;
		}
		g->files = more, g->room = room;
	}
	char* const name = malloc(strlen(path) + 1);
	if (!name) {
		return NULL;
	}
	strcpy(name, path);
	g->files[g->count] = (struct WhdFile) { .path = name };
	return &g->files[g->count++];
}

static const uint8_t* made(const void* with, uint32_t sector) { return ((const struct AmiHard*) with)->data + (size_t) sector * 512; }

static void noteFile(void* with, const char* path, uint32_t header, uint32_t size) {
	struct WhdGame* const g = with;
	struct WhdFile* f = findFile(g, path);
	f = f ? f : addFile(g, path);
	if (f) {
		f->header = header, f->size = size;
	}
}

bool whdMake(struct WhdGame* g, const uint8_t* archive, size_t size, WhdSystem system, void* with, const uint8_t* saves, size_t savesSize) {
	memset(g, 0, sizeof(*g));
	if (!chooseSlave(g, archive, size)) {
		g->problem = "there's no WHDLoad game in this archive";
		return false;
	}
	size_t programSize = 0;
	uint8_t* const program = findWhdload(system, with, &programSize);
	if (!program) {
		g->problem = "WHDLoad isn't in the system folder (the program WHDLoad, or WHDLoad_usr.lha from whdload.de)";
		return false;
	}
	if (savesSize < SAVES_HEAD || memcmp(saves, "arqAMIhd\0\0\0\1", SAVES_HEAD)) {
		savesSize = 0;
	}
	// What it all takes, a list of blocks to every 72 and a header each, and some to save on
	size_t space = programSize + 5 * KICK_SPACE + savesSize + (4 << 20);
	struct ArqLha a;
	arqLhaOpen(&a, archive, size);
	while (arqLhaNext(&a)) {
		space += (size_t) a.unpackedSize + a.unpackedSize / 64 + 3 * 512;
	}
	if (space > (size_t) 512 << 20 || !hardMake(&g->disk, space, "Games")) {
		free(program);
		g->problem = "there isn't the memory for its disk";
		return false;
	}
	bool good = hardAdd(&g->disk, "C/WHDLoad", program, (uint32_t) programSize) &&
		hardAdd(&g->disk, "S/WHDLoad.prefs", (const uint8_t*) preferences, sizeof(preferences) - 1);
	free(program);
	size_t const folder = folderOf(g->slave);
	char start[3 * HARD_PATH];
	int const length = snprintf(start, sizeof(start), "CD \"DH0:%.*s\"\nC:WHDLoad \"%s\" PRELOAD%s\n", (int) folder, g->slave, g->slave + folder + (folder > 0), g->options);
	good = good && hardAdd(&g->disk, "S/Startup-Sequence", (const uint8_t*) start, (uint32_t) length);
	for (size_t i = 0; i < 2 * sizeof(kickstarts) / sizeof(*kickstarts); i++) {
		char name[64], path[96];
		snprintf(name, sizeof(name), "%s%s", kickstarts[i / 2], i & 1 ? ".RTB" : "");
		snprintf(path, sizeof(path), "Devs/Kickstarts/%s", name);
		size_t n = 0;
		uint8_t* const p = system(with, name, &n);
		if (p && n <= KICK_SPACE) {
			hardAdd(&g->disk, path, p, (uint32_t) n);
		}
		free(p);
	}
	// Those saved before go on first, so that the archive's own of the same name don't
	char path[HARD_PATH];
	const uint8_t* data;
	uint32_t some;
	for (size_t at = SAVES_HEAD; savesSize && nextSave(saves, savesSize, &at, path, &data, &some); ) {
		struct WhdFile* const f = findFile(g, path) ? NULL : addFile(g, path);
		if (f) {
			f->kept = true;
			f->size = GONE;
			if (some != GONE) {
				hardAdd(&g->disk, path, data, some);
			}
		}
	}
	arqLhaOpen(&a, archive, size);
	while (good && arqLhaNext(&a)) {
		const struct WhdFile* const f = a.folder ? NULL : findFile(g, a.path);
		if (a.folder) {
			hardAdd(&g->disk, a.path, NULL, 0);
		} else if (!f || !f->kept) {
			uint8_t* const p = unpacked(&a);
			if (p) {
				hardAdd(&g->disk, a.path, p, a.unpackedSize);
			}
			free(p);
		}
	}
	hardFinish(&g->disk);
	g->touched = calloc(g->disk.sectors / 8 + 1, 1);
	if (!good || g->disk.full || !g->touched) {
		whdFree(g);
		g->problem = "its disk couldn't be made";
		return false;
	}
	struct HardView const view = { made, &g->disk, g->disk.volume, g->disk.blocks, g->disk.root, g->touched };
	hardFiles(&view, noteFile, g);
	return true;
}

// --- Keeping what's changed

struct Keep {
	struct WhdGame* game;
	const struct HardView* view;
	uint8_t* out;
	size_t at, room;
	bool bad;
};

static void put(struct Keep* k, const char* path, uint32_t size, uint32_t header) {
	size_t const name = strlen(path), all = 8 + name + (size == GONE ? 0 : size);
	if (k->room - k->at < all) {
		size_t const room = 2 * k->room + all;
		uint8_t* const more = realloc(k->out, room);
		if (!more) {
			k->bad = true;
			return;
		}
		k->out = more, k->room = room;
	}
	uint8_t* const p = k->out + k->at;
	for (int i = 0; i < 4; i++) {
		p[i] = (uint8_t) (name >> (24 - 8 * i));
		p[4 + i] = (uint8_t) (size >> (24 - 8 * i));
	}
	memcpy(p + 8, path, name);
	if (size == GONE || hardRead(k->view, header, p + 8 + name, size)) {
		k->at += all;
	}
}

static void keepFile(void* with, const char* path, uint32_t header, uint32_t size) {
	struct Keep* const k = with;
	struct WhdFile* const f = findFile(k->game, path);
	if (f) {
		f->seen = true;
	}
	if (size < (uint32_t) k->view->blocks * 512u && (!f || f->kept || f->size != size || f->header != header || hardTouched(k->view, header))) {
		put(k, path, size, header);
	}
}

uint8_t* whdSaves(struct WhdGame* g, const uint8_t* (*sector)(const void*, uint32_t), const void* with, size_t* size) {
	struct HardView const view = { sector, with, g->disk.volume, g->disk.blocks, g->disk.root, g->touched };
	struct Keep k = { .game = g, .view = &view, .room = 65536 };
	k.out = malloc(k.room);
	if (!k.out) {
		return NULL;
	}
	memcpy(k.out, "arqAMIhd\0\0\0\1", k.at = SAVES_HEAD);
	for (size_t i = 0; i < g->count; i++) {
		g->files[i].seen = false;
	}
	hardFiles(&view, keepFile, &k);
	for (size_t i = 0; i < g->count; i++) {
		if (!g->files[i].seen) {
			put(&k, g->files[i].path, GONE, 0);
		}
	}
	if (k.bad || k.at == SAVES_HEAD) {
		free(k.out);
		return NULL;
	}
	*size = k.at;
	return k.out;
}

void whdFree(struct WhdGame* g) {
	for (size_t i = 0; i < g->count; i++) {
		free(g->files[i].path);
	}
	free(g->files);
	free(g->touched);
	free(g->disk.data);
	const char* const problem = g->problem;
	memset(g, 0, sizeof(*g));
	g->problem = problem;
}
