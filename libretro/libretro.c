/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "libretro.h"
#include "disks.h"
#include "files.h"
#include "keys.h"
#include "cds.h"
#include "options.h"
#include "osk.h"
#include "ami/ami.h"
#include "ami/whdload.h"
#include "programs.h"

#include <file/archive_file.h>
#include <file/file_path.h>
#include <lists/string_list.h>

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <time.h>
#include <sys/stat.h>

static retro_environment_t environ_cb;
static retro_video_refresh_t video_cb;
static retro_audio_sample_batch_t audio_batch_cb;
static retro_input_poll_t input_poll_cb;
static retro_input_state_t input_state_cb;
static retro_log_printf_t logger;

static struct Ami ami;
enum { BLANK_SIZE = 1760 * 512 };
static bool loaded;
static uint32_t shown[AMI_WIDTH * AMI_HEIGHT];   // the picture with the keyboard over it

#define DISK_EXTENSIONS "adf|ipf"
#define GAME_FILES DISK_EXTENSIONS "|m3u|lha|" CD_IMAGES

// --- The options

// The keys, by the raw codes the keyboard sends
static const struct KeysName keyNames[] = {
	{ "Space", 0x40 }, { "Return", 0x44 }, { "Esc", 0x45 }, { "Tab", 0x42 }, { "Backspace", 0x41 },
	{ "Delete", 0x46 }, { "Help", 0x5F }, { "CDTV Stop", 0x72 }, { "CDTV Play/Pause", 0x73 }, { "CDTV Back", 0x74 }, { "CDTV Forward", 0x75 }, { "Left Shift", 0x60 }, { "Right Shift", 0x61 }, { "Ctrl", 0x63 },
	{ "Left Alt", 0x64 }, { "Right Alt", 0x65 }, { "Left Amiga", 0x66 }, { "Right Amiga", 0x67 },
	{ "Cursor Up", 0x4C }, { "Cursor Down", 0x4D }, { "Cursor Left", 0x4F }, { "Cursor Right", 0x4E },
	{ "F1", 0x50 }, { "F2", 0x51 }, { "F3", 0x52 }, { "F4", 0x53 }, { "F5", 0x54 }, { "F6", 0x55 },
	{ "F7", 0x56 }, { "F8", 0x57 }, { "F9", 0x58 }, { "F10", 0x59 }, { "0", 0x0A }, { "1", 0x01 }, { "2", 0x02 },
	{ "3", 0x03 }, { "4", 0x04 }, { "5", 0x05 }, { "6", 0x06 }, { "7", 0x07 }, { "8", 0x08 }, { "9", 0x09 },
	{ "A", 0x20 }, { "B", 0x35 }, { "C", 0x33 }, { "D", 0x22 }, { "E", 0x12 }, { "F", 0x23 }, { "G", 0x24 },
	{ "H", 0x25 }, { "I", 0x17 }, { "J", 0x26 }, { "K", 0x27 }, { "L", 0x28 }, { "M", 0x37 }, { "N", 0x36 },
	{ "O", 0x18 }, { "P", 0x19 }, { "Q", 0x10 }, { "R", 0x13 }, { "S", 0x21 }, { "T", 0x14 }, { "U", 0x16 },
	{ "V", 0x34 }, { "W", 0x11 }, { "X", 0x32 }, { "Y", 0x15 }, { "Z", 0x31 }, { "Pad 0", 0x0F },
	{ "Pad 1", 0x1D }, { "Pad 2", 0x1E }, { "Pad 3", 0x1F }, { "Pad 4", 0x2D }, { "Pad 5", 0x2E },
	{ "Pad 6", 0x2F }, { "Pad 7", 0x3D }, { "Pad 8", 0x3E }, { "Pad 9", 0x3F }, { "Pad Enter", 0x43 },
	{ NULL, -1 },
};
#define KEY_OPTION(key, button, first) { "arq_ami_key_" key, button " Button's Key", button " Button", \
	"The key this button of controller 1 presses.", NULL, "input_keys", { { NULL, NULL } }, first }
#define SWITCH_VALUES { { "enabled", "On" }, { "disabled", "Off" }, { NULL, NULL } }

static struct retro_core_option_v2_definition optionDefinitions[] = {
	{ "arq_ami_model", "Machine", NULL,
		"The Amiga 500 runs most floppy games. Hard-disk games (.lha) always have the 1200, or the 600 if that's chosen, and CDs the CD32 or, if they're made for it, the CDTV. The 500+ and the 600 have more of their memory where the chips reach it, "
		"and a newer Kickstart that some older games don't start with. The 1200 is for games marked AGA or A1200. "
		"Applies when a game is loaded.",
		NULL, "system", { { "a500", "Amiga 500" }, { "a500plus", "Amiga 500+" }, { "a600", "Amiga 600" }, { "a1200", "Amiga 1200" }, { "cdtv", "Amiga CDTV" }, { "cd32", "Amiga CD32" }, { NULL, NULL } }, "a500" },
	{ "arq_ami_region", "Region", NULL,
		"PAL: 50 frames a second, as most Amigas and their games are. NTSC: 60. A hard-disk game that asks for one gets it. Applies on Restart.",
		NULL, "system", { { "pal", "PAL (50 Hz)" }, { "ntsc", "NTSC (60 Hz)" }, { NULL, NULL } }, "pal" },
	{ "arq_ami_drives", "Floppy Drives", NULL,
		"More drives hold the game's next disks, for games that look for them there. Each takes some memory, and a few "
		"games won't start with more than one. Applies on Restart.",
		NULL, "system", { { "1", "1" }, { "2", "2" }, { "3", "3" }, { "4", "4" }, { NULL, NULL } }, "1" },
	{ "arq_ami_fast", "Fast Memory", NULL,
		"An expansion board of memory that only the processor uses. Hard-disk games (.lha) mostly need it; floppy games "
		"don't, and a few won't start with it. Applies when a game is loaded.",
		NULL, "system", { { "auto", "Auto (8 MB for hard-disk games)" }, { "0", "None" }, { "1", "1 MB" }, { "2", "2 MB" }, { "4", "4 MB" }, { "8", "8 MB" }, { NULL, NULL } }, "auto" },
	{ "arq_ami_expansion", "Memory Expansion", NULL,
		"The 512 KB most A500s had added, which later games need. Some early games only start without it. The other "
		"machines go without. Applies on Restart.",
		NULL, "system", SWITCH_VALUES, "enabled" },
	{ "arq_ami_port1", "Amiga Port 1", NULL,
		"What's in the mouse's port. Auto: the mouse, until controller 2 is used as a joystick there. Controller 1 "
		"is always the joystick in port 2, where most games want it.",
		NULL, "input", { { "auto", "Auto" }, { "mouse", "Mouse" }, { "joystick", "Joystick" }, { NULL, NULL } }, "auto" },
	{ "arq_ami_pads", "Controller Type", NULL,
		"Auto: the CD32 has its own pads and the other machines joysticks. Some hard-disk games use a CD32 pad's buttons too. "
		"A is its red button, B blue, X yellow, Y green, L and R the shoulders and Start is play; with joysticks, those past A and B press keys.",
		NULL, "input", { { "auto", "Auto" }, { "joystick", "Joysticks" }, { "cd32", "CD32 Pads" }, { NULL, NULL } }, "auto" },
	{ "arq_ami_mouse_stick", "Mouse on the Right Stick", NULL,
		"The right stick moves the mouse. R2 is its left button and L2 its right one, with this on or off.",
		NULL, "input", SWITCH_VALUES, "enabled" },
	{ "arq_ami_mouse_speed", "Mouse Speed", NULL,
		"How far the mouse goes for a move of yours, or of the right stick.",
		NULL, "input", { { "50", "50%" }, { "75", "75%" }, { "100", "100%" }, { "150", "150%" }, { "200", "200%" }, { NULL, NULL } }, "100" },
	{ "arq_ami_osk", "On-Screen Keyboard", NULL,
		"Select opens a keyboard over the picture. A presses a key, Y holds one down until it's pressed again, and "
		"L and R change pages.",
		NULL, "input", SWITCH_VALUES, "enabled" },
	KEY_OPTION("x", "X", "Space"),
	KEY_OPTION("y", "Y", "Return"),
	KEY_OPTION("start", "Start", "P"),
	KEY_OPTION("l", "L", "F1"),
	KEY_OPTION("r", "R", "F2"),
	KEY_OPTION("l3", "L3", "Esc"),
	KEY_OPTION("r3", "R3", "F10"),
	{ NULL, NULL, NULL, NULL, NULL, NULL, { { NULL, NULL } }, NULL },
};

static struct retro_core_option_v2_category categories[] = {
	{ "system", "System", "The computer." },
	{ "input", "Input", "The mouse, the joysticks and the keyboard on the screen." },
	{ "input_keys", "Input: Keys", "The keys controller 1's other buttons press." },
	{ NULL, NULL, NULL },
};
static struct retro_core_options_v2 options = { categories, optionDefinitions };

static int drives(void) {
	const char* const value = optionValue(environ_cb, "arq_ami_drives");
	return value && value[0] >= '1' && value[0] <= '4' ? value[0] - '0' : 1;
}

static bool sixty, toldNtsc;   // as the frontend was last told: the lines, and the clock
static unsigned pictureHeight(void) { return sixty ? 2 * 240 : AMI_HEIGHT; }

// --- Input

// Controller 1's buttons with a key of their own, until the player picks another
static const struct {
	unsigned id;
	const char* option;
	int key;
} buttons[] = {
	{ RETRO_DEVICE_ID_JOYPAD_X, "arq_ami_key_x", 0x40 }, { RETRO_DEVICE_ID_JOYPAD_Y, "arq_ami_key_y", 0x44 },
	{ RETRO_DEVICE_ID_JOYPAD_START, "arq_ami_key_start", 0x19 }, { RETRO_DEVICE_ID_JOYPAD_L, "arq_ami_key_l", 0x50 },
	{ RETRO_DEVICE_ID_JOYPAD_R, "arq_ami_key_r", 0x51 }, { RETRO_DEVICE_ID_JOYPAD_L3, "arq_ami_key_l3", 0x45 },
	{ RETRO_DEVICE_ID_JOYPAD_R3, "arq_ami_key_r3", 0x59 },
};
enum { BUTTONS = sizeof(buttons) / sizeof(*buttons) };
static int buttonKeys[BUTTONS];
static bool oskWanted = true, stickMouse = true;
static int mouseSpeed = 100;

// The player's keyboard: each key where it is on the Amiga's
static const struct KeysHeld heldKeys[] = {
	{ RETROK_UNKNOWN, -1, -1 },
};

// The keyboard on the screen, and its number pad
static const struct OskKey keyboardKeys[] = {
	{ "ESC", 0, 0, 3, 0, 0x45 }, { "F1", 0, 3, 3, 0, 0x50 }, { "F2", 0, 6, 3, 0, 0x51 },
	{ "F3", 0, 9, 3, 0, 0x52 }, { "F4", 0, 12, 3, 0, 0x53 }, { "F5", 0, 15, 3, 0, 0x54 },
	{ "F6", 0, 18, 3, 0, 0x55 }, { "F7", 0, 21, 3, 0, 0x56 }, { "F8", 0, 24, 3, 0, 0x57 },
	{ "F9", 0, 27, 3, 0, 0x58 }, { "F10", 0, 30, 4, 0, 0x59 }, { "GRV", 1, 0, 2, 0, 0x00 },
	{ "1", 1, 2, 2, 0, 0x01 }, { "2", 1, 4, 2, 0, 0x02 }, { "3", 1, 6, 2, 0, 0x03 }, { "4", 1, 8, 2, 0, 0x04 },
	{ "5", 1, 10, 2, 0, 0x05 }, { "6", 1, 12, 2, 0, 0x06 }, { "7", 1, 14, 2, 0, 0x07 },
	{ "8", 1, 16, 2, 0, 0x08 }, { "9", 1, 18, 2, 0, 0x09 }, { "0", 1, 20, 2, 0, 0x0A },
	{ "-", 1, 22, 2, 0, 0x0B }, { "=", 1, 24, 2, 0, 0x0C }, { "\\", 1, 26, 2, 0, 0x0D },
	{ "BS", 1, 28, 3, 0, 0x41 }, { "DEL", 1, 31, 3, 0, 0x46 }, { "TAB", 2, 0, 3, 0, 0x42 },
	{ "Q", 2, 3, 2, 0, 0x10 }, { "W", 2, 5, 2, 0, 0x11 }, { "E", 2, 7, 2, 0, 0x12 }, { "R", 2, 9, 2, 0, 0x13 },
	{ "T", 2, 11, 2, 0, 0x14 }, { "Y", 2, 13, 2, 0, 0x15 }, { "U", 2, 15, 2, 0, 0x16 },
	{ "I", 2, 17, 2, 0, 0x17 }, { "O", 2, 19, 2, 0, 0x18 }, { "P", 2, 21, 2, 0, 0x19 },
	{ "[", 2, 23, 2, 0, 0x1A }, { "]", 2, 25, 2, 0, 0x1B }, { "RETURN", 2, 27, 7, 0, 0x44 },
	{ "CTRL", 3, 0, 4, 0, 0x63 }, { "A", 3, 4, 2, 0, 0x20 }, { "S", 3, 6, 2, 0, 0x21 }, { "D", 3, 8, 2, 0, 0x22 },
	{ "F", 3, 10, 2, 0, 0x23 }, { "G", 3, 12, 2, 0, 0x24 }, { "H", 3, 14, 2, 0, 0x25 },
	{ "J", 3, 16, 2, 0, 0x26 }, { "K", 3, 18, 2, 0, 0x27 }, { "L", 3, 20, 2, 0, 0x28 },
	{ ";", 3, 22, 2, 0, 0x29 }, { "'", 3, 24, 2, 0, 0x2A }, { "CAPS", 3, 26, 4, 0, 0x62 },
	{ "HELP", 3, 30, 4, 0, 0x5F }, { "SHIFT", 4, 0, 5, 0, 0x60 }, { "Z", 4, 5, 2, 0, 0x31 },
	{ "X", 4, 7, 2, 0, 0x32 }, { "C", 4, 9, 2, 0, 0x33 }, { "V", 4, 11, 2, 0, 0x34 }, { "B", 4, 13, 2, 0, 0x35 },
	{ "N", 4, 15, 2, 0, 0x36 }, { "M", 4, 17, 2, 0, 0x37 }, { ",", 4, 19, 2, 0, 0x38 },
	{ ".", 4, 21, 2, 0, 0x39 }, { "/", 4, 23, 2, 0, 0x3A }, { "SHIFT", 4, 25, 3, 0, 0x61 },
	{ "^", 4, 28, 2, 0, 0x4C }, { "ALT", 5, 0, 3, 0, 0x64 }, { "AMIGA", 5, 3, 5, 0, 0x66 },
	{ "SPACE", 5, 8, 10, 0, 0x40 }, { "AMIGA", 5, 18, 5, 0, 0x67 }, { "ALT", 5, 23, 3, 0, 0x65 },
	{ "{", 5, 26, 2, 0, 0x4F }, { "~", 5, 28, 2, 0, 0x4D }, { "}", 5, 30, 2, 0, 0x4E },
};
static const struct OskKey numberKeys[] = {
	{ "(", 0, 0, 3, 0, 0x5A }, { ")", 0, 3, 3, 0, 0x5B }, { "/", 0, 6, 3, 0, 0x5C }, { "*", 0, 9, 3, 0, 0x5D },
	{ "7", 1, 0, 3, 0, 0x3D }, { "8", 1, 3, 3, 0, 0x3E }, { "9", 1, 6, 3, 0, 0x3F }, { "-", 1, 9, 3, 0, 0x4A },
	{ "4", 2, 0, 3, 0, 0x2D }, { "5", 2, 3, 3, 0, 0x2E }, { "6", 2, 6, 3, 0, 0x2F }, { "+", 2, 9, 3, 0, 0x5E },
	{ "1", 3, 0, 3, 0, 0x1D }, { "2", 3, 3, 3, 0, 0x1E }, { "3", 3, 6, 3, 0, 0x1F }, { "ENT", 3, 9, 3, 0, 0x43 },
	{ "0", 4, 0, 3, 0, 0x0F }, { ".", 4, 3, 3, 0, 0x3C },
};
static const struct OskPage keyboardPage = { "KEYBOARD", keyboardKeys, sizeof(keyboardKeys) / sizeof(*keyboardKeys) };
static const struct OskPage numberPage = { "NUMBER PAD", numberKeys, sizeof(numberKeys) / sizeof(*numberKeys) };

static const struct {
	unsigned id;
	uint8_t line;
	const char* name;
} stick[] = {
	{ RETRO_DEVICE_ID_JOYPAD_UP, AMI_UP, "Up" }, { RETRO_DEVICE_ID_JOYPAD_DOWN, AMI_DOWN, "Down" },
	{ RETRO_DEVICE_ID_JOYPAD_LEFT, AMI_LEFT, "Left" }, { RETRO_DEVICE_ID_JOYPAD_RIGHT, AMI_RIGHT, "Right" },
	{ RETRO_DEVICE_ID_JOYPAD_A, AMI_FIRE, "Fire" }, { RETRO_DEVICE_ID_JOYPAD_B, AMI_SECOND, "Fire 2" },
};
enum { STICK = sizeof(stick) / sizeof(*stick) };
// A CD32 pad's
static const struct {
	unsigned id;
	uint8_t button;
	const char* name;
} padButtons[] = {
	{ RETRO_DEVICE_ID_JOYPAD_X, AMI_YELLOW, "Yellow Button" }, { RETRO_DEVICE_ID_JOYPAD_Y, AMI_GREEN, "Green Button" },
	{ RETRO_DEVICE_ID_JOYPAD_R, AMI_FORWARD, "Right Shoulder (Forward)" }, { RETRO_DEVICE_ID_JOYPAD_L, AMI_REVERSE, "Left Shoulder (Reverse)" },
	{ RETRO_DEVICE_ID_JOYPAD_START, AMI_PLAY, "Play/Pause" },
};
enum { PAD_BUTTONS = sizeof(padButtons) / sizeof(*padButtons) };
static bool padHas(unsigned id) {
	for (int i = 0; i < PAD_BUTTONS; i++) {
		if (ami.input.pads && padButtons[i].id == id) {
			return true;
		}
	}
	return false;
}

static void giveDescriptors(void) {
	static const struct OskPage* const pages[] = { &keyboardPage, &numberPage };
	oskUse(pages, oskWanted ? 2 : 0);
	static struct retro_input_descriptor d[2 * STICK + 2 * PAD_BUTTONS + BUTTONS + 6];
	static char names[BUTTONS][24];
	unsigned n = 0;
	for (unsigned port = 0; port < 2; port++) {
		for (int i = 0; i < STICK; i++) {
			d[n++] = (struct retro_input_descriptor) { port, RETRO_DEVICE_JOYPAD, 0, stick[i].id,
				!ami.input.pads ? stick[i].name : stick[i].line == AMI_FIRE ? "Red Button" : stick[i].line == AMI_SECOND ? "Blue Button" : stick[i].name };
		}
		for (int i = 0; ami.input.pads && i < PAD_BUTTONS; i++) {
			d[n++] = (struct retro_input_descriptor) { port, RETRO_DEVICE_JOYPAD, 0, padButtons[i].id, padButtons[i].name };
		}
	}
	for (int i = 0; i < BUTTONS; i++) {
		for (const struct KeysName* k = keyNames; k->name; k++) {
			if (k->key == buttonKeys[i] && !padHas(buttons[i].id)) {
				snprintf(names[i], sizeof(names[i]), "Key: %s", k->name);
				d[n++] = (struct retro_input_descriptor) { 0, RETRO_DEVICE_JOYPAD, 0, buttons[i].id, names[i] };
			}
		}
	}
	d[n++] = (struct retro_input_descriptor) { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_R2, "Left Mouse Button" };
	d[n++] = (struct retro_input_descriptor) { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_L2, "Right Mouse Button" };
	if (stickMouse) {
		d[n++] = (struct retro_input_descriptor) { 0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_RIGHT, RETRO_DEVICE_ID_ANALOG_X, "Mouse X" };
		d[n++] = (struct retro_input_descriptor) { 0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_RIGHT, RETRO_DEVICE_ID_ANALOG_Y, "Mouse Y" };
	}
	if (oskHas()) {
		d[n++] = (struct retro_input_descriptor) { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_SELECT, "On-Screen Keyboard" };
	}
	d[n] = (struct retro_input_descriptor) { 0 };
	environ_cb(RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS, d);
}

static void readOptions(void) {
	optionsRefresh(environ_cb);
	ami.input.port = optionIs(environ_cb, "arq_ami_port1", "mouse") ? AMI_PORT_MOUSE :
		optionIs(environ_cb, "arq_ami_port1", "joystick") ? AMI_PORT_JOYSTICK : AMI_PORT_AUTO;
	ami.input.pads = optionIs(environ_cb, "arq_ami_pads", "cd32") || (ami.model == AMI_CD32 && !optionIs(environ_cb, "arq_ami_pads", "joystick"));
	stickMouse = !optionIs(environ_cb, "arq_ami_mouse_stick", "disabled");
	oskWanted = !optionIs(environ_cb, "arq_ami_osk", "disabled");
	const char* const speed = optionValue(environ_cb, "arq_ami_mouse_speed");
	mouseSpeed = speed && atoi(speed) > 0 ? atoi(speed) : 100;
	for (int i = 0; i < BUTTONS; i++) {
		buttonKeys[i] = keysOption(environ_cb, buttons[i].option, keyNames, buttons[i].key);
	}
	giveDescriptors();
}

static void press(int key) { ami.input.keys[key >> 3] |= (uint8_t) (1u << (key & 7)); }
static void pressOsk(const struct OskKey* key) { press((int) key->code); }

// A move at the speed asked for; the smallest still moves it
static int atSpeed(int move) {
	int const v = move * mouseSpeed / 100;
	return v ? v : (move > 0) - (move < 0);
}

// The stick's, up to 10 counts a frame: finer near the middle
static int stickMove(unsigned axis) {
	int const v = input_state_cb(0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_RIGHT, axis) / 328;   // to 100
	int const past = v > 15 ? v - 15 : v < -15 ? v + 15 : 0;
	return past ? past * abs(past) * 10 / (85 * 85) + (past > 0 ? 1 : -1) : 0;
}

static void readInput(void) {
	memset(ami.input.keys, 0, sizeof(ami.input.keys));
	keysRead(input_state_cb, heldKeys, press);
	bool pads[2][16];
	for (unsigned port = 0; port < 2; port++) {
		for (unsigned id = 0; id < 16; id++) {
			pads[port][id] = input_state_cb(port, RETRO_DEVICE_JOYPAD, 0, id);
		}
	}
	if (oskHas()) {
		const bool* const p = pads[0];
		unsigned held = p[RETRO_DEVICE_ID_JOYPAD_SELECT] ? OSK_TOGGLE | OSK_HOLDING : 0u;
		if (oskTakesPad()) {
			held |= (p[RETRO_DEVICE_ID_JOYPAD_UP] ? OSK_UP : 0u) | (p[RETRO_DEVICE_ID_JOYPAD_DOWN] ? OSK_DOWN : 0u) |
				(p[RETRO_DEVICE_ID_JOYPAD_LEFT] ? OSK_LEFT : 0u) | (p[RETRO_DEVICE_ID_JOYPAD_RIGHT] ? OSK_RIGHT : 0u) |
				(p[RETRO_DEVICE_ID_JOYPAD_A] || p[RETRO_DEVICE_ID_JOYPAD_B] ? OSK_PRESS : 0u) |
				(p[RETRO_DEVICE_ID_JOYPAD_Y] ? OSK_LATCH : 0u) | (p[RETRO_DEVICE_ID_JOYPAD_L] ? OSK_PREVIOUS : 0u) |
				(p[RETRO_DEVICE_ID_JOYPAD_R] ? OSK_NEXT : 0u);
		}
		oskUpdate(held);
		oskForEachDown(pressOsk);
	}
	if (oskTakesPad()) {
		memset(pads[0], 0, sizeof(pads[0]));
	}
	// Controller 1 is the joystick in port 2, and controller 2 the one in the mouse's
	for (unsigned port = 0; port < 2; port++) {
		uint8_t lines = 0;
		for (int i = 0; i < STICK; i++) {
			lines |= pads[port][stick[i].id] ? stick[i].line : 0;
		}
		ami.input.lines[!port] = lines;
		ami.input.pad[!port] = 0;
		for (int i = 0; i < PAD_BUTTONS; i++) {
			ami.input.pad[!port] |= pads[port][padButtons[i].id] ? padButtons[i].button : 0;
		}
	}
	for (int i = 0; i < BUTTONS; i++) {
		if (buttonKeys[i] >= 0 && pads[0][buttons[i].id] && !padHas(buttons[i].id)) {
			press(buttonKeys[i]);
		}
	}
	bool const left = pads[0][RETRO_DEVICE_ID_JOYPAD_R2] || input_state_cb(0, RETRO_DEVICE_MOUSE, 0, RETRO_DEVICE_ID_MOUSE_LEFT);
	bool const right = pads[0][RETRO_DEVICE_ID_JOYPAD_L2] || input_state_cb(0, RETRO_DEVICE_MOUSE, 0, RETRO_DEVICE_ID_MOUSE_RIGHT);
	bool const middle = input_state_cb(0, RETRO_DEVICE_MOUSE, 0, RETRO_DEVICE_ID_MOUSE_MIDDLE);
	ami.input.lines[0] |= (uint8_t) ((left ? AMI_FIRE : 0) | (right ? AMI_SECOND : 0) | (middle ? AMI_THIRD : 0));
	bool const byStick = stickMouse && !oskTakesPad();
	ami.input.mouseX = atSpeed(input_state_cb(0, RETRO_DEVICE_MOUSE, 0, RETRO_DEVICE_ID_MOUSE_X) + (byStick ? stickMove(RETRO_DEVICE_ID_ANALOG_X) : 0));
	ami.input.mouseY = atSpeed(input_state_cb(0, RETRO_DEVICE_MOUSE, 0, RETRO_DEVICE_ID_MOUSE_Y) + (byStick ? stickMove(RETRO_DEVICE_ID_ANALOG_Y) : 0));
}

// The keyboard is drawn at half the picture's size each way, and only what it changes is put back
static void drawKeyboard(void) {
	enum { WIDTH = AMI_WIDTH / 2, HEIGHT = AMI_HEIGHT / 2 };
	static uint16_t small[WIDTH * HEIGHT], before[WIDTH * HEIGHT];
	memcpy(shown, ami.picture, sizeof(shown));
	unsigned const height = pictureHeight() / 2;
	for (unsigned y = 0; y < height; y++) {
		for (unsigned x = 0; x < WIDTH; x++) {
			uint32_t const c = ami.picture[y * 2 * AMI_WIDTH + x * 2];
			small[y * WIDTH + x] = (uint16_t) ((c >> 8 & 0xF800) | (c >> 5 & 0x7E0) | (c >> 3 & 31));
		}
	}
	memcpy(before, small, sizeof(small));
	oskDraw(small, WIDTH, WIDTH, height);
	for (unsigned y = 0; y < height; y++) {
		for (unsigned x = 0; x < WIDTH; x++) {
			uint32_t const c = small[y * WIDTH + x];
			if (c != before[y * WIDTH + x]) {
				uint32_t* const p = &shown[y * 2 * AMI_WIDTH + x * 2];
				p[0] = p[1] = p[AMI_WIDTH] = p[AMI_WIDTH + 1] = (c >> 11) * 255 / 31 << 16 | (c >> 5 & 63) * 255 / 63 << 8 | (c & 31) * 255 / 31;
			}
		}
	}
}

// --- The frontend

void retro_set_environment(retro_environment_t cb) {
	environ_cb = cb;
	bool noGame = true;  // (a computer starts without a disk)
	cb(RETRO_ENVIRONMENT_SET_SUPPORT_NO_GAME, &noGame);
	arqVfsSetup(cb);
	static const struct retro_system_content_info_override whole[] = { { CD_IMAGES, true, false }, { NULL, false, false } };
	cb(RETRO_ENVIRONMENT_SET_CONTENT_INFO_OVERRIDE, (void*) whole);   // (a CD isn't read into memory)
	keysOptions(optionDefinitions, "arq_ami_key_", keyNames);
	optionsGive(cb, &options);
	struct retro_log_callback log;
	logger = cb(RETRO_ENVIRONMENT_GET_LOG_INTERFACE, &log) ? log.log : NULL;
}

void retro_set_video_refresh(retro_video_refresh_t cb) { video_cb = cb; }
void retro_set_audio_sample(retro_audio_sample_t cb) { (void) cb; }
void retro_set_audio_sample_batch(retro_audio_sample_batch_t cb) { audio_batch_cb = cb; }
void retro_set_input_poll(retro_input_poll_t cb) { input_poll_cb = cb; }
void retro_set_input_state(retro_input_state_t cb) { input_state_cb = cb; }
void retro_init(void) {}
void retro_deinit(void) { amiEnd(); }
unsigned retro_api_version(void) { return RETRO_API_VERSION; }
void retro_set_controller_port_device(unsigned port, unsigned device) { (void) port, (void) device; }

void retro_get_system_info(struct retro_system_info* info) {
	memset(info, 0, sizeof(*info));
	info->library_name = "arqAMI";
	info->library_version = "0.1";
	info->valid_extensions = GAME_FILES;
	info->need_fullpath = false;
	info->block_extract = false;
}

void retro_get_system_av_info(struct retro_system_av_info* info) {
	memset(info, 0, sizeof(*info));
	info->geometry.base_width = info->geometry.max_width = AMI_WIDTH;
	info->geometry.base_height = pictureHeight();
	info->geometry.max_height = AMI_HEIGHT;
	// A high-resolution dot is 14.1876 MHz (14.31818 in NTSC); square ones are 14.75 and 12.2727
	double const dot = sixty ? 12.2727 / 14.31818 : 14.75 / 14.18758;
	info->geometry.aspect_ratio = (float) (AMI_WIDTH * dot / pictureHeight());
	info->timing.fps = amiFps(&ami);
	info->timing.sample_rate = AMI_SOUND_HZ;
}

unsigned retro_get_region(void) { return sixty ? RETRO_REGION_NTSC : RETRO_REGION_PAL; }

// A program can change the ECS's between 50 and 60 Hz
static void tellSpeed(void) {
	if (sixty != chipsSixty(&ami) || toldNtsc != ami.ntsc) {
		sixty = chipsSixty(&ami);
		toldNtsc = ami.ntsc;
		struct retro_system_av_info info;
		retro_get_system_av_info(&info);
		environ_cb(RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO, &info);
	}
}

static void hardFrame(void);

void retro_run(void) {
	input_poll_cb();
	bool updated = false;
	if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE, &updated) && updated) {
		readOptions();
	}
	readInput();
	amiRunFrame(&ami);
	tellSpeed();
	bool turning = false;
	for (int i = 0; i < ami.drives; i++) {
		turning |= ami.m.chips.drive[i].motor;
	}
	disksFrame(turning);
	if (ami.hard) {
		hardFrame();
	}
	audio_batch_cb(ami.samples, (size_t) ami.soundFrames);
	if (oskOpen()) {
		drawKeyboard();
	}
	video_cb(oskOpen() ? shown : ami.picture, AMI_WIDTH, pictureHeight(), AMI_WIDTH * sizeof(uint32_t));
}

// --- The Kickstart, by its CRC-32 whatever the file is called

static bool useExtended(const char* path, uint32_t crc) {
	size_t size = 0;
	uint8_t* const data = arqReadFile(path, &size);
	bool const good = data && (size == AMI_ROM_SIZE || size == AMI_ROM_SIZE / 2) && amiRomCrc(data, size) == crc && amiSetExtended(&ami, data, size);
	free(data);
	return good;
}

static bool useRom(const char* path, uint32_t crc) {
	size_t size = 0;
	uint8_t* const data = arqReadFile(path, &size);
	bool const good = data && (size == AMI_ROM_SIZE || size == AMI_ROM_SIZE / 2) && amiRomCrc(data, size) == crc && amiSetRom(&ami, data, size);
	free(data);
	if (good && logger) {
		logger(RETRO_LOG_INFO, "arqAMI: Kickstart %s\n", path);
	}
	return good;
}

// What each machine's first choice is usually called, for the message when none is there
static const char* const romNames[AMI_MODELS] = {
	[AMI_A500] = "Kickstart 1.3 (kick34005.A500)",
	[AMI_A500PLUS] = "Kickstart 2.04 (kick37175.A500)",
	[AMI_A600] = "Kickstart 2.05 (kick37350.A600)",
	[AMI_A1200] = "Kickstart 3.1 (kick40068.A1200)",
	[AMI_CDTV] = "Kickstart 1.3 (kick34005.A500)",
	[AMI_CD32] = "Kickstart 3.1 (kick40060.CD32)",
};

static void chooseModel(void) {
	ami.model = AMI_A500;
	for (int i = 0; i < AMI_MODELS; i++) {
		if (amiModels[i].ready && optionIs(environ_cb, "arq_ami_model", amiModels[i].key)) {
			ami.model = (enum AmiModel) i;
		}
	}
}

typedef bool (*UseRom)(const char* path, uint32_t crc);
static bool findRom(const uint32_t* first, UseRom use) {
	// The usual names first, which saves reading the whole folder
	static const char* const names[] = { "kick34005.A500", "kick33180.A500", "kick13.rom", "kick37175.A500", "kick40063.A600", "kick37350.A600",
		"kick40068.A1200", "kick39106.A1200", "kick40060.CD32", "kick40060.CD32.ext", "kick34005.CDTV" };
	const char* folder = NULL;
	if (!environ_cb(RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY, &folder) || !folder) {
		return false;
	}
	char path[4096];
	for (const uint32_t* crc = first; *crc; crc++) {
		for (size_t i = 0; i < sizeof(names) / sizeof(*names); i++) {
			snprintf(path, sizeof(path), "%s/%s", folder, names[i]);
			if (use(path, *crc)) {
				return true;
			}
		}
	}
	for (const uint32_t* crc = first; *crc; crc++) {
		DIR* const files = opendir(folder);
		bool found = false;
		for (const struct dirent* e; files && !found && (e = readdir(files));) {
			struct stat about;
			snprintf(path, sizeof(path), "%s/%s", folder, e->d_name);
			found = !stat(path, &about) && S_ISREG(about.st_mode) && (about.st_size == AMI_ROM_SIZE || about.st_size == AMI_ROM_SIZE / 2) &&
				use(path, *crc);
		}
		if (files) {
			closedir(files);
		}
		if (found) {
			return true;
		}
	}
	return false;
}

// --- Loading

static void putDisk(struct ArqDisk* disk, unsigned side) {
	(void) side;
	amiInsert(&ami, 0, disk);
}

static void putMore(unsigned drive, struct ArqDisk* disk) {
	amiInsert(&ami, (int) drive, disk);
}

// An empty disk as AmigaDOS formats it: 1760 blocks of 512 bytes, the root and the map of the free ones in the middle
static const uint8_t* blankDisk(void) {
	static uint8_t disk[BLANK_SIZE];
	uint8_t* const root = disk + 880 * 512;
	uint8_t* const map = disk + 881 * 512;
	memcpy(disk, "DOS", 4);
	memset(map, 0xFF, 512);
	#define PUT(p, v) do { uint32_t const n = v; (p)[0] = (uint8_t) (n >> 24); (p)[1] = (uint8_t) (n >> 16); (p)[2] = (uint8_t) (n >> 8); (p)[3] = (uint8_t) n; } while (0)
	memset(root, 0, 512);
	PUT(root, 2);
	PUT(root + 12, 72);
	PUT(root + 312, ~0u);
	PUT(root + 316, 881);
	memcpy(root + 432, "\4Save", 5);
	PUT(root + 508, 1);
	// A bit for each block from the third, 1 when it's free
	PUT(map, 0);
	for (unsigned n = 880; n < 882; n++) {
		unsigned const bit = n - 2;
		map[4 + bit / 32 * 4 + 3 - bit % 32 / 8] &= (uint8_t) ~(1u << (bit % 8));
	}
	for (unsigned bit = 1758; bit < 508 * 8; bit++) {
		map[4 + bit / 32 * 4 + 3 - bit % 32 / 8] &= (uint8_t) ~(1u << (bit % 8));
	}
	// Each block's longs, its checksum with them, add up to 0
	for (int b = 0; b < 2; b++) {
		uint8_t* const block = b ? map : root;
		uint32_t sum = 0;
		for (int i = 0; i < 512; i += 4) {
			sum += (uint32_t) block[i] << 24 | (uint32_t) block[i + 1] << 16 | (uint32_t) block[i + 2] << 8 | block[i + 3];
		}
		PUT(block + (b ? 0 : 20), 0 - sum);
	}
	#undef PUT
	return disk;
}

// The player's date and time, in seconds since 2000 began
static int64_t playersTime(void) {
	time_t const now = time(NULL);
	const struct tm* const t = localtime(&now);
	if (!t || t->tm_year < 100) {
		return 0;
	}
	int64_t const years = t->tm_year - 100;
	return (((365 * years + (years + 3) / 4 + t->tm_yday) * 24 + t->tm_hour) * 60 + t->tm_min) * 60 + (t->tm_sec < 60 ? t->tm_sec : 59);
}

// --- A hard-disk game, and the files it changes, which are kept in the save folder

static struct WhdGame whd;
static char hardPath[4096];
static uint8_t* hardKept;
static size_t hardKeptSize;
static uint32_t hardSeen, hardSaved;
static int hardQuiet;

static bool ntsc(void) {
	return whd.region == WHD_NTSC || (whd.region == WHD_ANY && optionIs(environ_cb, "arq_ami_region", "ntsc"));
}

static uint8_t* systemFile(void* with, const char* name, size_t* size) { (void) with; return arqSystemFile(environ_cb, name, size); }

static void hardKeep(void) {
	hardSaved = ami.hardWrites;
	size_t size = 0;
	uint8_t* const now = whdSaves(&whd, &ami, &size);
	if (!now || !hardPath[0] || (size == hardKeptSize && !memcmp(now, hardKept, size))) {
		free(now);
		return;
	}
	// (Beside the old one until it's whole)
	char fresh[sizeof(hardPath) + 4];
	snprintf(fresh, sizeof(fresh), "%s.new", hardPath);
	FILE* const f = fopen(fresh, "wb");
	bool good = f && fwrite(now, 1, size, f) == size;
	good = f && !fclose(f) && good;
	if (good) {
		#ifdef _WIN32
		remove(hardPath);
		#endif
		good = !rename(fresh, hardPath);
	}
	if (!good) {
		remove(fresh);
		if (logger) {
			logger(RETRO_LOG_ERROR, "arqAMI: can't write %s\n", hardPath);
		}
	}
	free(hardKept);
	hardKept = now;
	hardKeptSize = size;
}

// Once a second has gone by without a write
static void hardFrame(void) {
	if (ami.hardWrites != hardSeen) {
		hardSeen = ami.hardWrites;
		hardQuiet = 0;
	} else if (ami.hardWrites != hardSaved && ++hardQuiet == 50) {
		hardKeep();
	}
}

static void hardClose(void) {
	if (ami.hard && ami.hardWrites != hardSaved) {
		hardKeep();
	}
	programsClose();
	amiHard(&ami, NULL, 0, NULL, 0);
	whdFree(&whd);
	free(hardKept);
	hardKept = NULL;
	hardKeptSize = 0;
}

static bool hardOpen(const struct retro_game_info* game) {
	const char* folder = NULL;
	hardPath[0] = 0;
	if (game->path && environ_cb(RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY, &folder) && folder) {
		const char* name = game->path;
		for (const char* p = name; *p; p++) {
			name = *p == '/' || *p == '\\' ? p + 1 : name;
		}
		const char* const dot = strrchr(name, '.');
		snprintf(hardPath, sizeof(hardPath), "%s/%.*s.hdsaves", folder, dot ? (int) (dot - name) : (int) strlen(name), name);
		hardKept = arqReadFile(hardPath, &hardKeptSize);
	}
	size_t size = game->size;
	uint8_t* const read = game->data ? NULL : arqReadFile(game->path, &size);
	const uint8_t* const archive = game->data ? game->data : read;
	bool const good = archive && whdMake(&whd, archive, size, systemFile, NULL, hardKept, hardKept ? hardKeptSize : 0);
	free(read);
	if (!good) {
		arqLoadError(environ_cb, logger, "arqAMI", "%s", archive ? whd.problem : "the archive can't be read");
		free(hardKept);
		hardKept = NULL;
		hardKeptSize = 0;
		return false;
	}
	whdStart(&whd, &ami);
	programsOpen(environ_cb, &whd, retro_reset);
	hardSeen = hardSaved = ami.hardWrites;
	hardQuiet = 0;
	return true;
}

bool retro_load_game(const struct retro_game_info* game) {
	enum retro_pixel_format format = RETRO_PIXEL_FORMAT_XRGB8888;
	if (!environ_cb(RETRO_ENVIRONMENT_SET_PIXEL_FORMAT, &format)) {
		return false;
	}
	optionsRefresh(environ_cb);
	chooseModel();
	bool const cd = game && game->path && cdsIs(game->path);
	bool const hard = game && game->path && arqHasExtension(game->path, "lha");
	bool const chosen = ami.model == AMI_CDTV || ami.model == AMI_CD32;
	if (cd && !cdsOpen(environ_cb, &ami, game->path)) {
		arqLoadError(environ_cb, logger, "arqAMI", "the disc can't be read");
		return false;
	}
	ami.model = hard && ami.model != AMI_A600 ? AMI_A1200 : cd && !chosen ? cdsForCdtv() ? AMI_CDTV : AMI_CD32 : ami.model;
	// (Those with a CD have no floppy drive)
	ami.model = game && !cd && ami.model == AMI_CD32 ? AMI_A1200 : game && !cd && ami.model == AMI_CDTV ? AMI_A500 : ami.model;
	const char* const fast = optionValue(environ_cb, "arq_ami_fast");
	ami.fastSize = !fast || !strcmp(fast, "auto") ? (hard ? 8u << 20 : 0) : (uint32_t) atoi(fast) << 20;
	ami.drives = drives();
	ami.unexpanded = optionIs(environ_cb, "arq_ami_expansion", "disabled");
	if (!findRom(amiModels[ami.model].roms, useRom)) {
		arqLoadError(environ_cb, logger, "arqAMI", "the %s's %s isn't in the system folder", amiModels[ami.model].name, romNames[ami.model]);
		cdsClose();
		return false;
	}
	if (amiModels[ami.model].extended && !findRom((uint32_t[]) { amiModels[ami.model].extended, 0 }, useExtended)) {
		arqLoadError(environ_cb, logger, "arqAMI", "the %s's extended ROM (%s) isn't in the system folder", amiModels[ami.model].name,
			ami.model == AMI_CDTV ? "kick34005.CDTV" : "kick40060.CD32.ext");
		cdsClose();
		return false;
	}
	if (hard) {
		if (!hardOpen(game)) {
			return false;
		}
	} else if (game && !cd) {
		struct DisksGame const how = { .extensions = DISK_EXTENSIONS, .cylinders = ARQ_DISK_CYLINDERS, .heads = 2, .insert = putDisk,
			.blank = blankDisk(), .blankSize = BLANK_SIZE,
			.more = (unsigned) ami.drives - 1, .insertMore = putMore };
		// (An .ipf that doesn't name its machine might be the Amiga's)
		bool const read = disksOpen(environ_cb, logger, game, &how) && ami.disks[0];
		enum ArqDiskKind const kind = read ? arqDiskKind(ami.disks[0]) : ARQ_DISK_SECTORS;
		unsigned const machines = read ? arqDiskPlatforms(ami.disks[0]) : 0;
		if ((kind != ARQ_DISK_ADF && kind != ARQ_DISK_IPF) || (machines && !(machines & 1u << ARQ_DISK_AMIGA))) {
			disksClose();
			arqLoadError(environ_cb, logger, "arqAMI", "this isn't an Amiga disk it can read");
			return false;
		}
	}
	ami.ntsc = ntsc();
	ami.startTime = playersTime();
	ami.alone = sysconf(_SC_NPROCESSORS_ONLN) < 2;
	amiPower(&ami);
	sixty = chipsSixty(&ami);
	toldNtsc = ami.ntsc;
	loaded = true;
	readOptions();
	bool yes = true;
	environ_cb(RETRO_ENVIRONMENT_SET_SUPPORT_ACHIEVEMENTS, &yes);
	return true;
}

bool retro_load_game_special(unsigned type, const struct retro_game_info* info, size_t num) {
	(void) type, (void) info, (void) num;
	return false;
}

void retro_unload_game(void) {
	hardClose();
	cdsClose();
	disksClose();
	loaded = false;
}

void retro_reset(void) {
	ami.ntsc = ntsc();
	ami.drives = drives();
	ami.unexpanded = optionIs(environ_cb, "arq_ami_expansion", "disabled");
	disksDrives((unsigned) ami.drives - 1);
	amiReset(&ami);
	tellSpeed();
}

size_t retro_serialize_size(void) { return loaded ? amiStateSize(&ami) + OSK_STATE_SIZE + disksStateSize() : 0; }

bool retro_serialize(void* data, size_t size) {
	if (!loaded || size < retro_serialize_size() || !amiSaveState(&ami, data)) {
		return false;
	}
	oskSave((uint8_t*) data + amiStateSize(&ami));
	return disksSave((uint8_t*) data + amiStateSize(&ami) + OSK_STATE_SIZE);
}

bool retro_unserialize(const void* data, size_t size) {
	// (The disks first: the machine's part has a place on the one that's in)
	if (!loaded || size < retro_serialize_size() ||
		!disksLoad((const uint8_t*) data + amiStateSize(&ami) + OSK_STATE_SIZE, disksStateSize()) || !amiLoadState(&ami, data, amiStateSize(&ami))) {
		return false;
	}
	oskLoad((const uint8_t*) data + amiStateSize(&ami), OSK_STATE_SIZE);
	return true;
}

void retro_cheat_reset(void) {}
void retro_cheat_set(unsigned index, bool enabled, const char* code) {
	(void) index, (void) enabled, (void) code;
}

// (The CD32's own memory for its games' saves, and the CDTV's)
static bool saves(unsigned id) { return loaded && (ami.model == AMI_CD32 || ami.model == AMI_CDTV) && id == RETRO_MEMORY_SAVE_RAM; }
void* retro_get_memory_data(unsigned id) {
	return saves(id) ? ami.model == AMI_CDTV ? ami.m.cdtv.kept : ami.m.akiko.nvram : loaded && id == RETRO_MEMORY_SYSTEM_RAM ? ami.chip : NULL;
}
size_t retro_get_memory_size(unsigned id) {
	return saves(id) ? ami.model == AMI_CDTV ? CDTV_KEPT : AKIKO_NVRAM : loaded && id == RETRO_MEMORY_SYSTEM_RAM ? amiModels[ami.model].chipSize : 0;
}
