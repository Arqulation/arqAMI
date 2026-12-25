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

#endif
