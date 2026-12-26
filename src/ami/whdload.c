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
enum { PRELOAD_MOST = 7 << 20 };   // (of the 8 MB of fast memory, with some for a Kickstart and the system)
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

static bool option(const char* options, const char* wanted) {
	size_t const length = strlen(wanted);
	for (; strlen(options) >= length; options++) {
		if (sameLetters(options, wanted, length) && (!options[length] || options[length] == ' ')) {
			return true;
		}
	}
	return false;
}

// What AmigaDOS runs when it starts, and how long that is
static size_t startText(char* text, size_t room, const char* slave, const char* options) {
	size_t const folder = folderOf(slave);
	return (size_t) snprintf(text, room, "CD \"DH0:%.*s\"\nC:WHDLoad \"%s\" PRELOAD%s\n", (int) folder, slave, slave + folder + (folder > 0), options);
}

// An icon's name for the player: without its folder and .info, from the Amiga's Latin-1
static void programName(char* name, const char* path) {
	const char* p = path + folderOf(path);
	p += *p == '/';
	size_t const length = strlen(p) - strlen(".info");
	size_t to = 0;
	for (size_t i = 0; i < length && i < 63; i++) {
		uint8_t const c = (uint8_t) p[i];
		if (c >= 0x80) {
			name[to++] = (char) (0xC0 | c >> 6);
			name[to++] = (char) (0x80 | (c & 0x3F));
		} else {
			name[to++] = (char) c;
		}
	}
	name[to] = 0;
}

// How much an icon's name begins like its folder's, which has the game's
static size_t likeness(const char* path) {
	size_t const folder = folderOf(path);
	size_t from = folder;
	while (from && path[from - 1] != '/') {
		from--;
	}
	const char* const name = path + folder + (path[folder] == '/');
	size_t n = 0;
	while (from + n < folder && name[n] && sameLetters(path + from + n, name + n, 1)) {
		n++;
	}
	return n;
}

static bool hasFile(const uint8_t* archive, size_t size, char* path) {
	struct ArqLha a;
	arqLhaOpen(&a, archive, size);
	while (arqLhaNext(&a)) {
		if (!a.folder && same(a.path, path)) {
			strcpy(path, a.path);
			return true;
		}
	}
	return false;
}

// The programs to choose from: the icons' whose slave is there. The first is the one named most like the game, and
// the shorter of two names; without an icon it's the first slave
static bool findPrograms(struct WhdGame* g, const uint8_t* archive, size_t size) {
	struct ArqLha a;
	unsigned found = 0, best = 0;
	size_t like = 0;
	bool all = true;
	arqLhaOpen(&a, archive, size);
	while (arqLhaNext(&a)) {
		if (a.folder || !endsIn(a.path, ".info") || a.unpackedSize > 1 << 20) {
			continue;
		}
		uint8_t* const icon = unpacked(&a);
		char slave[HARD_PATH / 2], options[HARD_PATH / 2], path[HARD_PATH + 1];
		bool good = icon && readIcon(icon, a.unpackedSize, slave, options);
		free(icon);
		size_t const folder = folderOf(a.path);
		if (good) {
			snprintf(path, sizeof(path), "%.*s%s%s", (int) folder, a.path, folder ? "/" : "", slave);
			good = hasFile(archive, size, path);
		}
		if (!good) {
			continue;
		}
		struct WhdProgram p = { .region = option(options, " NTSC") ? WHD_NTSC : option(options, " PAL") ? WHD_PAL : WHD_ANY };
		programName(p.name, a.path);
		size_t const length = startText(p.start, sizeof(p.start), path, options);
		all &= length < sizeof(p.start);   // (or there's no room to change them)
		bool again = false;
		for (unsigned i = 0; i < found; i++) {
			again |= !strcmp(g->programs[i].start, p.start);
		}
		struct WhdProgram* const more = again ? NULL : realloc(g->programs, (found + 1) * sizeof(*more));
		if (!more) {
			continue;
		}
		g->programs = more;
		size_t const n = likeness(a.path);
		if (!found || n > like || (n == like && strlen(p.name) < strlen(more[best].name))) {
			best = found, like = n;
			strcpy(g->slave, path);
			strcpy(g->options, options);
			g->region = p.region;
		}
		more[found++] = p;
	}
	if (found > 1 && all) {
		struct WhdProgram const first = g->programs[best];
		memmove(g->programs + 1, g->programs, best * sizeof(first));
		g->programs[0] = first;
		g->programCount = found;
	} else {
		free(g->programs);
		g->programs = NULL;
	}
	arqLhaOpen(&a, archive, size);
	while (!found && arqLhaNext(&a)) {
		if (!a.folder && endsIn(a.path, ".slave")) {
			strcpy(g->slave, a.path);
			found = 1;
		}
	}
	return found;
}

// WHDLoad reads all of a game's files before it starts, for as long as there's memory: with more than there's room for
// it leaves none for the screen, and at one packed with XPK it stops for want of the library. Those start without.
// The text stays as long as it was, and the disk otherwise the same
static void noPreload(char* text) {
	char* const p = strstr(text, "\" PRELOAD");
	if (p) {
		memset(p + 2, ' ', strlen("PRELOAD"));
	}
}

// What a slave asks for besides the chip memory, or can do without (negative)
static uint32_t slaveMemory(const uint8_t* p, size_t size) {
	if (size < 0x44 || memcmp(p + 0x24, "WHDLOADS", 8) || get(p + 0x2C, 2) < 8) {
		return 0;
	}
	uint32_t const n = get(p + 0x40, 4);
	return n >> 31 ? 0 - n : n;
}

void whdChoose(struct WhdGame* g, unsigned program) {
	if (program < g->programCount && g->startAt) {
		uint8_t* const p = g->disk.data + (size_t) g->startAt * 512;
		size_t const length = strlen(g->programs[program].start);
		memcpy(p, g->programs[program].start, length);
		memset(p + length, '\n', 512 - length);
		g->region = g->programs[program].region;
	}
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

// --- What was saved: "arqAMIhd", 2, the made disk's id (two longs), how many sectors were written and each one's number
// and contents. The same disk is made of the same files, so they go back where they were, and save states still fit it.
// Then the files that changed, for when WHDLoad or a Kickstart isn't the same and the disk isn't either: each one's
// path's length and its size, or ~0 for one that's gone, its path and its contents. All longs, the high byte first

enum { SAVES_HEAD = 24, STORED = 4 + 512 };
#define GONE UINT32_MAX
static const char savesMark[13] = "arqAMIhd\0\0\0\2";

static void putLong(uint8_t* p, uint32_t v) {
	for (int i = 0; i < 4; i++) {
		p[i] = (uint8_t) (v >> (24 - 8 * i));
	}
}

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

static uint64_t idOf(const struct AmiHard* d) {
	uint64_t id = d->sectors;
	for (size_t i = 0; i < (size_t) d->sectors * 512; i += 8) {
		uint64_t v;
		memcpy(&v, d->data + i, 8);
		id = (id ^ v) * 0x9E3779B97F4A7C15u;
		id ^= id >> 32;
	}
	return id;
}

// The sector that has a file's start, which nothing else on the disk begins like
static uint32_t sectorOf(const struct AmiHard* d, const char* text, size_t length) {
	for (uint32_t i = 1; i < d->sectors; i++) {
		if (!memcmp(d->data + (size_t) i * 512, text, length < 512 ? length : 512)) {
			return i;
		}
	}
	return 0;
}

// (files: where the saves' files start, or none of them)
static bool makeDisk(struct WhdGame* g, const uint8_t* archive, size_t size, WhdSystem system, void* with, const uint8_t* saves, size_t savesSize, size_t files) {
	memset(g, 0, sizeof(*g));
	if (!findPrograms(g, archive, size)) {
		g->problem = "there's no WHDLoad game in this archive";
		return false;
	}
	size_t programSize = 0;
	uint8_t* const program = findWhdload(system, with, &programSize);
	if (!program) {
		whdFree(g);
		g->problem = "WHDLoad isn't in the system folder (the program WHDLoad, or WHDLoad_usr.lha from whdload.de)";
		return false;
	}
	// What it all takes, a list of blocks to every 72 and a header each, and some to save on
	size_t space = programSize + 5 * KICK_SPACE + (files ? savesSize : 0) + (4 << 20);
	uint64_t total = 0;
	struct ArqLha a;
	arqLhaOpen(&a, archive, size);
	while (arqLhaNext(&a)) {
		space += (size_t) a.unpackedSize + a.unpackedSize / 64 + 3 * 512;
		total += a.unpackedSize;
	}
	if (space > (size_t) 512 << 20 || !hardMake(&g->disk, space, "Games")) {
		free(program);
		whdFree(g);
		g->problem = "there isn't the memory for its disk";
		return false;
	}
	bool good = hardAdd(&g->disk, "C/WHDLoad", program, (uint32_t) programSize) &&
		hardAdd(&g->disk, "S/WHDLoad.prefs", (const uint8_t*) preferences, sizeof(preferences) - 1);
	free(program);
	// (With more programs it's a whole sector, for whdChoose to change)
	char start[3 * HARD_PATH];
	size_t length = startText(start, sizeof(start), g->slave, g->options);
	if (g->programCount) {
		memset(start + length, '\n', 512 - length);
		length = 512;
	}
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
	for (size_t at = files; at && nextSave(saves, savesSize, &at, path, &data, &some); ) {
		struct WhdFile* const f = findFile(g, path) ? NULL : addFile(g, path);
		if (f) {
			f->kept = true;
			f->size = GONE;
			if (some != GONE) {
				hardAdd(&g->disk, path, data, some);
			}
		}
	}
	uint32_t slaves = 0;
	bool packed = false;
	arqLhaOpen(&a, archive, size);
	while (good && arqLhaNext(&a)) {
		const struct WhdFile* const f = a.folder ? NULL : findFile(g, a.path);
		if (a.folder) {
			hardAdd(&g->disk, a.path, NULL, 0);
		} else if (!f || !f->kept) {
			uint8_t* const p = unpacked(&a);
			if (p) {
				hardAdd(&g->disk, a.path, p, a.unpackedSize);
				packed |= a.unpackedSize > 4 && !memcmp(p, "XPKF", 4);
				uint32_t const more = endsIn(a.path, ".slave") ? slaveMemory(p, a.unpackedSize) : 0;
				slaves = more > slaves ? more : slaves;
			}
			free(p);
		}
	}
	hardFinish(&g->disk);
	uint32_t const says = sectorOf(&g->disk, start, length);
	g->startAt = g->programCount ? says : 0;
	if (says && (packed || total + slaves > PRELOAD_MOST)) {
		noPreload((char*) g->disk.data + (size_t) says * 512);
		for (unsigned i = 0; i < g->programCount; i++) {
			noPreload(g->programs[i].start);
		}
	}
	g->touched = calloc(g->disk.sectors / 8 + 1, 1);
	if (!good || g->disk.full || !g->touched) {
		whdFree(g);
		g->problem = "its disk couldn't be made";
		return false;
	}
	struct HardView const view = { made, &g->disk, g->disk.volume, g->disk.blocks, g->disk.root, g->touched };
	hardFiles(&view, noteFile, g);
	g->id = idOf(&g->disk);
	return true;
}

bool whdMake(struct WhdGame* g, const uint8_t* archive, size_t size, WhdSystem system, void* with, const uint8_t* saves, size_t savesSize) {
	if (!makeDisk(g, archive, size, system, with, NULL, 0, 0)) {
		return false;
	}
	if (savesSize < SAVES_HEAD || memcmp(saves, savesMark, 12) || get(saves + 20, 4) > (savesSize - SAVES_HEAD) / STORED) {
		return true;
	}
	uint32_t const stored = get(saves + 20, 4);
	size_t const files = SAVES_HEAD + (size_t) stored * STORED;
	if (((uint64_t) get(saves + 12, 4) << 32 | get(saves + 16, 4)) != g->id) {
		whdFree(g);
		return makeDisk(g, archive, size, system, with, saves, savesSize, files);
	}
	g->sectors = malloc(files - SAVES_HEAD + 1);
	if (!g->sectors) {
		whdFree(g);
		g->problem = "there isn't the memory for what was saved";
		return false;
	}
	memcpy(g->sectors, saves + SAVES_HEAD, files - SAVES_HEAD);
	g->stored = stored;
	return true;
}

void whdStart(struct WhdGame* g, struct Ami* ami) {
	amiHard(ami, g->disk.data, g->disk.sectors, g->touched, g->id);
	for (uint32_t i = 0; i < g->stored; i++) {
		const uint8_t* const p = g->sectors + (size_t) i * STORED;
		if (get(p, 4) < g->disk.sectors) {
			ideStore(ami, get(p, 4), p + 4);
		}
	}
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
	putLong(p, (uint32_t) name);
	putLong(p + 4, size);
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

static const uint8_t* current(const void* with, uint32_t sector) { return ideSector(with, sector); }

// Whether a sector was written on the disk itself, there being too many to keep apart
static bool onDisk(const struct WhdGame* g, const struct Ami* ami, uint32_t n) {
	return (g->touched[n >> 3] >> (n & 7) & 1) && ideSector(ami, n) == ami->hard + (size_t) n * 512;
}

uint8_t* whdSaves(struct WhdGame* g, const struct Ami* ami, size_t* size) {
	struct HardView const view = { current, ami, g->disk.volume, g->disk.blocks, g->disk.root, g->touched };
	uint32_t stored = ami->kept.count;
	for (uint32_t i = 0; i < g->disk.sectors; i++) {
		stored += onDisk(g, ami, i);
	}
	struct Keep k = { .game = g, .view = &view, .at = SAVES_HEAD + (size_t) stored * STORED };
	k.room = k.at + 65536;
	k.out = malloc(k.room);
	if (!k.out) {
		return NULL;
	}
	memcpy(k.out, savesMark, 12);
	putLong(k.out + 12, (uint32_t) (g->id >> 32));
	putLong(k.out + 16, (uint32_t) g->id);
	putLong(k.out + 20, stored);
	// (Those that the save states have come first, to be theirs again)
	uint8_t* to = k.out + SAVES_HEAD;
	for (uint32_t i = 0; i < ami->kept.count + g->disk.sectors; i++) {
		uint32_t const n = i < ami->kept.count ? ami->kept.at[i] : i - ami->kept.count;
		if (i < ami->kept.count || onDisk(g, ami, n)) {
			putLong(to, n);
			memcpy(to + 4, ideSector(ami, n), 512);
			to += STORED;
		}
	}
	size_t const files = k.at;
	for (size_t i = 0; i < g->count; i++) {
		g->files[i].seen = false;
	}
	hardFiles(&view, keepFile, &k);
	for (size_t i = 0; i < g->count; i++) {
		if (!g->files[i].seen) {
			put(&k, g->files[i].path, GONE, 0);
		}
	}
	if (k.bad || (!stored && k.at == files)) {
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
	free(g->programs);
	free(g->touched);
	free(g->sectors);
	free(g->disk.data);
	const char* const problem = g->problem;
	memset(g, 0, sizeof(*g));
	g->problem = problem;
}
