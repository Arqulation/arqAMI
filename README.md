# arqAMI

An emulator of the Commodore Amiga, for ARM and x86 handhelds and desktops: a libretro core and a standalone
app. One core for every Amiga, with the machine as a setting. The Amiga 500, 500+, 600 and 1200 run games
from floppy disks (.adf, .ipf), the 600 and 1200 hard-disk games (.lha), and the CDTV and
CD32 their CDs (.chd, .cue, .iso, .ccd, .mds).

## System ROMs

It needs the machine's Kickstart in the system folder. The file is known by its contents, so its name
doesn't matter; `kick34005.A500` is the usual one for the Amiga 500's Kickstart 1.3, `kick37175.A500`
for the 500+'s 2.04, `kick37350.A600` for the 600's 2.05 and `kick40068.A1200` for the 1200's 3.1.
The CD32 has two: `kick40060.CD32` and its extended ROM, `kick40060.CD32.ext`. So has the CDTV:
`kick34005.A500`, the Amiga 500's, and `kick34005.CDTV`.

## Hard-disk games

An .lha archive of a game installed for WHDLoad starts by itself, on the Amiga 1200 (or the 600 if that's chosen)
with 8 MB of fast memory. It needs these in the system folder too, by these names:

- `WHDLoad`, the program, or `WHDLoad_usr.lha`, the package it comes in, from whdload.de. It isn't part of
  arqAMI. Its author has the rights to it.
- `kick34005.A500` with `kick34005.A500.RTB` for the many games that run on Kickstart 1.3, and in the same way
  `kick33180.A500`, `kick40063.A600`, `kick40068.A1200` and `kick40068.A4000` for the few that ask for those.

What a game writes is kept in the save folder as `<game>.hdsaves`. The archive isn't changed.

An archive with more programs in it, such as an intro, a data disk or a setup, starts with the game. The frontend's
disk control lists the others by name: eject, choose one and insert it, and the Amiga restarts with it. They share
what's saved.

## CDs

A CD image starts on the CD32 by itself, or on the CDTV if the disc was made for it, and so does an .m3u list of them,
whose discs the frontend's disk control changes. To run a disc on the other one, choose it as the machine. Their own
saved memory is kept as the game's .srm. The CD32's pad has seven buttons: A is the red one,
B blue, X yellow, Y green, L and R the shoulders and Start is play.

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
