/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "programs.h"

#include <stdio.h>

static struct WhdGame* game;   // while it has more than one
static void (*reset)(void);
static unsigned chosen, running;
static bool out;

static bool setEject(bool eject) {
	bool const in = out && !eject;
	out = eject;
	if (game && in && chosen != running && chosen < game->programCount) {
		running = chosen;
		whdChoose(game, chosen);
		reset();
	}
	return true;
}
static bool getEject(void) { return out; }
static unsigned getIndex(void) { return chosen; }
static bool setIndex(unsigned index) {
	if (!game || !out || index > game->programCount) {   // (one past the last is none, which changes nothing)
		return false;
	}
	chosen = index;
	return true;
}
static unsigned getCount(void) { return game ? game->programCount : 0; }
static bool replace(unsigned index, const struct retro_game_info* info) { (void) index; (void) info; return false; }
static bool add(void) { return false; }
static bool label(unsigned index, char* text, size_t size) {
	if (!game || index >= game->programCount || !size) {
		return false;
	}
	snprintf(text, size, "%s", game->programs[index].name);
	return true;
}

void programsOpen(retro_environment_t environment, struct WhdGame* made, void (*restart)(void)) {
	static struct retro_disk_control_callback basic = { setEject, getEject, getIndex, setIndex, getCount, replace, add };
	// (No first image: the frontend would start a setup again that was chosen last time)
	static struct retro_disk_control_ext_callback ext = { setEject, getEject, getIndex, setIndex, getCount, replace, add, NULL, NULL, label };
	programsClose();
	if (!made->programCount) {
		return;
	}
	game = made;
	reset = restart;
	unsigned version = 0;
	if (environment(RETRO_ENVIRONMENT_GET_DISK_CONTROL_INTERFACE_VERSION, &version) && version >= 1) {
		environment(RETRO_ENVIRONMENT_SET_DISK_CONTROL_EXT_INTERFACE, &ext);
	} else {
		environment(RETRO_ENVIRONMENT_SET_DISK_CONTROL_INTERFACE, &basic);
	}
}

void programsClose(void) {
	game = NULL;
	chosen = running = 0;
	out = false;
}
