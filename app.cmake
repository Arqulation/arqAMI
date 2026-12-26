# What the standalone app (Arqulators' app/) is for this core: its names, Android package, look and the
# games it opens. CMake writes them into app-info.h for the C code.
set(APP_ID arq_ami)
set(APP_NAME arqAMI)
set(APP_WORDMARK ARQAMI)
set(APP_ACCENT Red)
set(APP_JAVA_PACKAGE org.arq_ami.app)
set(APP_JAVA_CLASS Arq_ami)
# Its version, and how it's built: the CMake option that turns it on, and its target.
set(APP_VERSION 0.1)
set(APP_BUILD_OPTION ARQ_AMI_APP)
set(APP_BUILD_TARGET arq_ami-app)
# For the desktop: what it is, and the files it opens.
set(APP_COMMENT "Amiga emulator")
set(APP_MIME application/zip)
# The console's screen: the window is a multiple of it before a game says its own.
set(APP_WINDOW 376 288)
# The game list's files (archives too), and what's looked for inside an archive.
set(APP_EXTENSIONS adf ipf cue chd ccd iso mds zip 7z)
set(APP_ARCHIVED adf ipf)
# The systems: each one's key (its folder setting is <key>_folder), name, and the folder names it's
# found by in the Games folder (its key and these, any case).
set(APP_SYSTEMS amiga cdtv cd32)
set(APP_SYSTEM_amiga "Amiga" amiga500 "commodore amiga" "commodore - amiga")
set(APP_SYSTEM_cdtv "Amiga CDTV" amigacdtv "commodore amiga cdtv" "commodore - amiga cdtv")
set(APP_SYSTEM_cd32 "Amiga CD32" amigacd32 "commodore amiga cd32" "commodore - amiga cd32")
# The keyboard's default keys, as SDL names them (NONE for none), in libretro's order: B, Y, Select,
# Start, Up, Down, Left, Right, A, X, L, R, L2, R2, L3, R3. The keyboard is the Amiga's own.
# APP_BUTTON_NAMES names them in the menus, and APP_BUTTON_ORDER lists them by libretro's numbers.
set(APP_KEYS NONE NONE NONE NONE NONE NONE NONE NONE NONE NONE NONE NONE NONE NONE NONE NONE)
set(APP_BUTTON_NAMES "Fire" "Key Y" "Key Select" "Key Start" Up Down Left Right "Second Fire" "Key X" "Key L" "Key R"
	"Key L2" "Key R2" "Key L3" "Key R3")
set(APP_BUTTON_ORDER 0 8 4 5 6 7 3 2 9 1 10 11 12 13 14 15)
# Help texts that name the console's buttons and what the app draws over its picture.
set(APP_HELP_SWAP "Off: B is fire and A second fire. On: A and B swap, and X and Y.")
