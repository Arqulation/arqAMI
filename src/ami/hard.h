/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef AMI_HARD_H
#define AMI_HARD_H

// Makes a hard disk that Kickstart boots, in memory: one partition, DH0:, with the international Fast File System.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct AmiHard {
	uint8_t* data;                 // the caller's to free
	uint32_t sectors;
	uint32_t volume, blocks, root, next;   // where the partition starts, its size, its root and the next block to give out
	bool full;                     // something didn't fit
};

// With so many bytes free for files (their own blocks beside them): false when there's no memory
bool hardMake(struct AmiHard* hard, size_t size, const char* name);
// Its path's folders are made as they're needed. A folder by itself with NULL for the data
bool hardAdd(struct AmiHard* hard, const char* path, const uint8_t* data, uint32_t size);
void hardFinish(struct AmiHard* hard);   // when all's added: marks what's used

// Such a disk, its sectors given by a function: with what a machine has written on it
struct HardView {
	const uint8_t* (*sector)(const void* with, uint32_t sector);
	const void* with;
	uint32_t volume, blocks, root;
	const uint8_t* touched;        // a bit for each sector that's been written
};
// Every file on it, by its header's block. Nothing on a damaged disk makes it read past the disk or go on for good
void hardFiles(const struct HardView* view, void (*file)(void* with, const char* path, uint32_t header, uint32_t size), void* with);
bool hardRead(const struct HardView* view, uint32_t header, uint8_t* out, uint32_t size);
bool hardTouched(const struct HardView* view, uint32_t header);   // whether any of its contents have been written
enum { HARD_PATH = 512 };

#endif
