/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "cds.h"

#include "files.h"
#include "disc.h"
#include "ami/cd.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { ADDED_MOST = 16 };

static struct Ami* machine;                 // while it has them
static struct AmiDisc disc;
static char image[4096];                    // what cdOpen opens
static char added[ADDED_MOST][4096];        // and those the frontend adds
static unsigned listed, discs, chosen;
static bool lidOpen;

static void put(void) {
	amiDisc(machine, NULL);
	cdClose(&disc);
	bool const own = chosen < listed;
	if (chosen < discs && (own || added[chosen - listed][0]) && cdOpen(&disc, own ? image : added[chosen - listed], own ? (int) chosen : 0)) {
		amiDisc(machine, &disc);
	}
}

static bool setEject(bool eject) {
	if (machine && eject != lidOpen) {
		if (eject) {
			amiDisc(machine, NULL);
		} else {
			put();
		}
	}
	lidOpen = eject;
	return true;
}
static bool getEject(void) { return lidOpen; }
static unsigned getIndex(void) { return chosen; }
static bool setIndex(unsigned index) {
	if (!lidOpen || index > discs) {   // (one past the last is none)
		return false;
	}
	chosen = index;
	return true;
}
static unsigned getCount(void) { return discs; }
static bool replace(unsigned index, const struct retro_game_info* info) {
	if (index < listed || index >= discs) {
		return false;
	}
	snprintf(added[index - listed], sizeof(*added), "%s", info && info->path ? info->path : "");
	return true;
}
static bool add(void) {
	if (discs - listed >= ADDED_MOST) {
		return false;
	}
	added[discs++ - listed][0] = 0;
	return true;
}

static bool isImage(const char* path, size_t length) {
	static const char* const kinds[] = { "cue", "chd", "ccd", "iso", "mds" };
	char name[4096];
	snprintf(name, sizeof(name), "%.*s", (int) length, path);
	for (size_t i = 0; i < sizeof(kinds) / sizeof(*kinds); i++) {
		if (arqHasExtension(name, kinds[i])) {
			return true;
		}
	}
	return false;
}

bool cdsIs(const char* path) {
	if (!arqHasExtension(path, "m3u")) {
		return isImage(path, strlen(path));
	}
	size_t size = 0;
	uint8_t* const list = arqReadFile(path, &size);
	bool found = false;
	for (size_t at = 0; list && at < size && !found;) {
		size_t end = at;
		while (end < size && list[end] != '\n' && list[end] != '\r') {
			end++;
		}
		found = end > at && list[at] != '#' && isImage((const char*) list + at, end - at);
		at = end + 1;
	}
	free(list);
	return found;
}

bool cdsOpen(retro_environment_t environment, struct Ami* ami, const char* path) {
	static struct retro_disk_control_callback control = { setEject, getEject, getIndex, setIndex, getCount, replace, add };
	snprintf(image, sizeof(image), "%s", path);
	if (!cdOpen(&disc, image, 0)) {
		return false;
	}
	int const count = arqHasExtension(path, "m3u") ? discCount(path) : 1;
	listed = discs = count > 0 ? (unsigned) count : 1;
	chosen = 0;
	lidOpen = false;
	machine = ami;
	amiDisc(ami, &disc);
	environment(RETRO_ENVIRONMENT_SET_DISK_CONTROL_INTERFACE, &control);
	return true;
}

bool cdsForCdtv(void) { return cdForCdtv(&disc); }

void cdsClose(void) {
	if (machine) {
		amiDisc(machine, NULL);
	}
	machine = NULL;
	cdClose(&disc);
	listed = discs = chosen = 0;
}
