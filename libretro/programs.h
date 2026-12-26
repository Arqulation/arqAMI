/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef PROGRAMS_H
#define PROGRAMS_H

// A hard-disk game's archive with more than one program in it: the frontend's disk control lists them by name, and
// another one put in restarts the machine with it.

#include "libretro.h"
#include "ami/whdload.h"

// The game has been made. restart: resets the machine
void programsOpen(retro_environment_t environment, struct WhdGame* game, void (*restart)(void));
void programsClose(void);

#endif
