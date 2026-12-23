/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "libretro.h"
#include "files.h"
#include "options.h"
#include "ami/ami.h"

#include <file/archive_file.h>
#include <file/file_path.h>
#include <lists/string_list.h>

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static retro_environment_t environ_cb;
static retro_video_refresh_t video_cb;
static retro_audio_sample_batch_t audio_batch_cb;
static retro_input_poll_t input_poll_cb;
static retro_input_state_t input_state_cb;
static retro_log_printf_t logger;

static struct Ami ami;
static bool loaded;

#define DISK_EXTENSIONS "adf|ipf"

// --- The options

static struct retro_core_option_v2_definition optionDefinitions[] = {
	{ "arq_ami_region", "Region", NULL,
		"PAL: 50 frames a second, as most Amigas and their games are. NTSC: 60. Applies on Restart.",
		NULL, "system", { { "pal", "PAL (50 Hz)" }, { "ntsc", "NTSC (60 Hz)" }, { NULL, NULL } }, "pal" },
	{ NULL, NULL, NULL, NULL, NULL, NULL, { { NULL, NULL } }, NULL },
};

static struct retro_core_option_v2_category categories[] = {
	{ "system", "System", "The computer." },
	{ NULL, NULL, NULL },
};
static struct retro_core_options_v2 options = { categories, optionDefinitions };

// --- The frontend

void retro_set_environment(retro_environment_t cb) {
	environ_cb = cb;
	bool noGame = true;  // (a computer starts without a disk)
	cb(RETRO_ENVIRONMENT_SET_SUPPORT_NO_GAME, &noGame);
	arqVfsSetup(cb);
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
void retro_deinit(void) {}
unsigned retro_api_version(void) { return RETRO_API_VERSION; }
void retro_set_controller_port_device(unsigned port, unsigned device) { (void) port, (void) device; }

void retro_get_system_info(struct retro_system_info* info) {
	memset(info, 0, sizeof(*info));
	info->library_name = "arqAMI";
	info->library_version = "0.1";
	info->valid_extensions = DISK_EXTENSIONS;
	info->need_fullpath = false;
	info->block_extract = false;
}

static unsigned pictureHeight(void) { return ami.ntsc ? 2 * 240 : AMI_HEIGHT; }

void retro_get_system_av_info(struct retro_system_av_info* info) {
	memset(info, 0, sizeof(*info));
	info->geometry.base_width = info->geometry.max_width = AMI_WIDTH;
	info->geometry.base_height = pictureHeight();
	info->geometry.max_height = AMI_HEIGHT;
	// A high-resolution dot is 14.1876 MHz (14.31818 in NTSC); square ones are 14.75 and 12.2727
	double const dot = ami.ntsc ? 12.2727 / 14.31818 : 14.75 / 14.18758;
	info->geometry.aspect_ratio = (float) (AMI_WIDTH * dot / pictureHeight());
	info->timing.fps = amiFps(&ami);
	info->timing.sample_rate = AMI_SOUND_HZ;
}

unsigned retro_get_region(void) { return ami.ntsc ? RETRO_REGION_NTSC : RETRO_REGION_PAL; }

void retro_run(void) {
	input_poll_cb();
	bool updated = false;
	if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE, &updated) && updated) {
		optionsRefresh(environ_cb);
	}
	amiRunFrame(&ami);
	audio_batch_cb(ami.samples, (size_t) ami.soundFrames);
	video_cb(ami.picture, AMI_WIDTH, pictureHeight(), AMI_WIDTH * sizeof(uint32_t));
}

// --- The Kickstart, by its CRC-32 whatever the file is called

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

static bool findRom(void) {
	// The usual names first, which saves reading the whole folder
	static const char* const names[] = { "kick34005.A500", "kick33180.A500", "kick13.rom", "kick37175.A500", "kick40063.A600", "kick37350.A600",
		"kick40068.A1200", "kick39106.A1200", "kick40060.CD32" };
	const char* folder = NULL;
	if (!environ_cb(RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY, &folder) || !folder) {
		return false;
	}
	char path[4096];
	for (const uint32_t* crc = amiModels[ami.model].roms; *crc; crc++) {
		for (size_t i = 0; i < sizeof(names) / sizeof(*names); i++) {
			snprintf(path, sizeof(path), "%s/%s", folder, names[i]);
			if (useRom(path, *crc)) {
				return true;
			}
		}
	}
	for (const uint32_t* crc = amiModels[ami.model].roms; *crc; crc++) {
		DIR* const files = opendir(folder);
		bool found = false;
		for (const struct dirent* e; files && !found && (e = readdir(files));) {
			struct stat about;
			snprintf(path, sizeof(path), "%s/%s", folder, e->d_name);
			found = !stat(path, &about) && S_ISREG(about.st_mode) && (about.st_size == AMI_ROM_SIZE || about.st_size == AMI_ROM_SIZE / 2) &&
				useRom(path, *crc);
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

// The game, from memory, a file or the first disk in an archive
static uint8_t* readGame(const struct retro_game_info* game, size_t* size) {
	if (game->path && path_is_compressed_file(game->path) && !strchr(game->path, '#')) {
		struct string_list* const games = file_archive_get_file_list(game->path, DISK_EXTENSIONS);
		void* data = NULL;
		int64_t length = 0;
		if (games && games->size) {
			char inner[4096 + 256];
			snprintf(inner, sizeof(inner), "%s#%s", game->path, games->elems[0].data);
			if (!file_archive_compressed_read(inner, &data, NULL, &length) || length <= 0) {
				free(data);
				data = NULL;
			}
		}
		string_list_free(games);
		*size = data ? (size_t) length : 0;
		return data;
	}
	if (game->data && game->size) {
		uint8_t* const copy = malloc(game->size);
		if (copy) {
			memcpy(copy, game->data, game->size);
			*size = game->size;
		}
		return copy;
	}
	return game->path ? arqReadFile(game->path, size) : NULL;
}

bool retro_load_game(const struct retro_game_info* game) {
	enum retro_pixel_format format = RETRO_PIXEL_FORMAT_XRGB8888;
	if (!environ_cb(RETRO_ENVIRONMENT_SET_PIXEL_FORMAT, &format)) {
		return false;
	}
	optionsRefresh(environ_cb);
	ami.model = AMI_A500;
	ami.ntsc = optionIs(environ_cb, "arq_ami_region", "ntsc");
	if (!findRom()) {
		arqLoadError(environ_cb, logger, "arqAMI", "the %s's Kickstart 1.3 (kick34005.A500) isn't in the system folder", amiModels[ami.model].name);
		return false;
	}
	struct ArqDisk* disk = NULL;
	if (game) {
		size_t size = 0;
		uint8_t* const data = readGame(game, &size);
		bool const read = data != NULL;
		disk = read ? arqDiskOpen(data, size) : NULL;
		free(data);
		// (An .ipf that doesn't name its machine might be the Amiga's)
		enum ArqDiskKind const kind = disk ? arqDiskKind(disk) : ARQ_DISK_SECTORS;
		unsigned const machines = disk ? arqDiskPlatforms(disk) : 0;
		if ((kind != ARQ_DISK_ADF && kind != ARQ_DISK_IPF) || (machines && !(machines & 1u << ARQ_DISK_AMIGA))) {
			arqDiskClose(disk);
			arqLoadError(environ_cb, logger, "arqAMI", read ? "this isn't an Amiga disk it can read" : "the game couldn't be read");
			return false;
		}
	}
	amiInsert(&ami, 0, disk);
	amiPower(&ami);
	loaded = true;
	bool yes = true;
	environ_cb(RETRO_ENVIRONMENT_SET_SUPPORT_ACHIEVEMENTS, &yes);
	return true;
}

bool retro_load_game_special(unsigned type, const struct retro_game_info* info, size_t num) {
	(void) type, (void) info, (void) num;
	return false;
}

void retro_unload_game(void) {
	for (int i = 0; i < AMI_DRIVES; i++) {
		amiInsert(&ami, i, NULL);
	}
	loaded = false;
}

void retro_reset(void) {
	bool const ntsc = optionIs(environ_cb, "arq_ami_region", "ntsc");
	bool const changed = ntsc != ami.ntsc;
	ami.ntsc = ntsc;
	amiPower(&ami);
	if (changed) {
		struct retro_system_av_info info;
		retro_get_system_av_info(&info);
		environ_cb(RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO, &info);
	}
}

size_t retro_serialize_size(void) { return loaded ? amiStateSize(&ami) : 0; }
bool retro_serialize(void* data, size_t size) { return loaded && size >= amiStateSize(&ami) && amiSaveState(&ami, data); }
bool retro_unserialize(const void* data, size_t size) { return loaded && amiLoadState(&ami, data, size); }

void retro_cheat_reset(void) {}
void retro_cheat_set(unsigned index, bool enabled, const char* code) {
	(void) index, (void) enabled, (void) code;
}

void* retro_get_memory_data(unsigned id) { return loaded && id == RETRO_MEMORY_SYSTEM_RAM ? ami.chip : NULL; }
size_t retro_get_memory_size(unsigned id) { return loaded && id == RETRO_MEMORY_SYSTEM_RAM ? amiModels[ami.model].chipSize : 0; }
