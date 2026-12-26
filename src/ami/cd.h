/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef AMI_CD_H
#define AMI_CD_H

#include "akiko.h"

// A disc image as the machine reads it (Arqulators' disc.h has the kinds), an .m3u's by its number
bool cdOpen(struct AmiDisc* disc, const char* path, int index);
void cdClose(struct AmiDisc* disc);
// Whether it's for the CDTV: its volume descriptor says where that machine's trademark is, without which it won't start a
// disc, and the trademark is a file in the root folder. (Some of the CD32's discs have the first of these)
bool cdForCdtv(const struct AmiDisc* disc);

#endif
