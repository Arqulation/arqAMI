# arqAMI

An emulator of the Commodore Amiga, for ARM and x86 handhelds and desktops: a libretro core and a standalone
app. One core for every Amiga, with the machine as a setting. The Amiga 500, 500+, 600 and 1200 run games
from floppy disks (.adf, .ipf) and the 600 and 1200 hard-disk games (.lha); the others are to come (`docs/ROADMAP.md`).

## System ROMs

It needs the machine's Kickstart in the system folder. The file is known by its contents, so its name
doesn't matter; `kick34005.A500` is the usual one for the Amiga 500's Kickstart 1.3, `kick37175.A500`
for the 500+'s 2.04, `kick37350.A600` for the 600's 2.05 and `kick40068.A1200` for the 1200's 3.1.

## Hard-disk games

An .lha archive of a game installed for WHDLoad starts by itself, on the Amiga 1200 (or the 600 if that's chosen)
with 8 MB of fast memory. It needs these in the system folder too, by these names:

- `WHDLoad`, the program, or `WHDLoad_usr.lha`, the package it comes in, from whdload.de. It isn't part of
  arqAMI. Its author has the rights to it.
- `kick34005.A500` with `kick34005.A500.RTB` for the many games that run on Kickstart 1.3, and in the same way
  `kick33180.A500`, `kick40063.A600`, `kick40068.A1200` and `kick40068.A4000` for the few that ask for those.

What a game writes is kept in the save folder as `<game>.hdsaves`. The archive isn't changed.

## Building

```sh
git submodule update --init
cmake -B build && make -C build
```

This makes `arq_ami_libretro.so`. `-DARQ_AMI_APP=ON` builds the app too.

## Testing

- `amirun` runs the machine without a screen and prints checksums (`tests/amirun.c` lists what it can do).
- `amitest` checks the machine on a small program made in the test.
- `coretest` drives the libretro core and checks that save states replay exactly.

## Licence

GPL-2.0-or-later. Arqulators lists its own parts' licences.
