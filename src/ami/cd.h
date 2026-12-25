/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef AMI_CD_H
#define AMI_CD_H

#include "akiko.h"

// A disc image as the machine reads it (Arqulators' disc.h has the kinds), an .m3u's by its number
bool cdOpen(struct AmiDisc* disc, const char* path, int index);
void cdClose(struct AmiDisc* disc);

#endif
