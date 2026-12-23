# arqAMI

An emulator of the Commodore Amiga, for ARM and x86 handhelds and desktops: a libretro core and a standalone
app. One core for every Amiga, with the machine as a setting. It's at its start and doesn't run games yet
(`docs/ROADMAP.md`).

## System ROMs

It needs the machine's Kickstart in the system folder. The file is known by its contents, so its name
doesn't matter; `kick34005.A500` is the usual one for the Amiga 500's Kickstart 1.3.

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
