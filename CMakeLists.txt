cmake_minimum_required(VERSION 3.13)
project(arqAMI C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_EXTENSIONS ON)
if(NOT CMAKE_BUILD_TYPE)
	set(CMAKE_BUILD_TYPE Release)
endif()
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
add_compile_options(-Wall -Wextra -Wno-unused-parameter)

if(CMAKE_SYSTEM_PROCESSOR MATCHES "^arm" AND NOT CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64")
	include(CheckCSourceCompiles)
	check_c_source_compiles("#if !defined(__ARM_ARCH) || __ARM_ARCH < 7 || __ARM_ARCH_PROFILE == 'M'
#error not ARMv7-A or later
#endif
int main(void) { return 0; }" ARQ_AMI_THUMB2)
	# Thumb-2's smaller machine code improves i-cache locality and cuts the binary's size
	if(ARQ_AMI_THUMB2)
		add_compile_options(-mthumb)
		add_link_options(-mthumb)
	endif()
endif()

# Arqulators, from the arqulators submodule (git submodule update --init): the 68000, disk images, libretro.h and
# the libretro core's options, RetroArch's archive reading, and the app.
if(NOT EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/arqulators/CMakeLists.txt)
	message(FATAL_ERROR "arqAMI builds with the arqulators submodule: git submodule update --init")
endif()
add_subdirectory(arqulators)

find_package(Threads REQUIRED)
add_library(arq_ami STATIC src/ami/ami.c src/ami/chips.c src/ami/keyboard.c src/ami/ide.c src/ami/akiko.c src/ami/cdtv.c src/ami/cd.c src/ami/hard.c src/ami/whdload.c src/ami/cpu.c src/ami/cpu20.c)
target_include_directories(arq_ami PUBLIC src)
target_link_libraries(arq_ami PUBLIC arqulators-m68k arqulators-m68020 arqulators-cia arqulators-msm6242 arqulators-floppy arqulators-disc arqulators-lha arqulators-common Threads::Threads)
target_compile_options(arq_ami PRIVATE -O3 -falign-functions=64)
include(CheckIPOSupported)
check_ipo_supported(RESULT ipo)
if(ipo)
	set_property(TARGET arq_ami PROPERTY INTERPROCEDURAL_OPTIMIZATION TRUE)
endif()

# The headless runner
add_executable(amirun tests/amirun.c)
target_link_libraries(amirun arq_ami ZLIB::ZLIB)

# The machine's own parts on programs made in the test
enable_testing()
add_executable(amitest tests/amitest.c)
target_link_libraries(amitest arq_ami)
add_test(NAME ami COMMAND amitest)

# The libretro core, with Arqulators' libretro pieces (core options, files) and RetroArch's archive reading
# for games in a .zip or .7z
add_library(arq_ami_libretro SHARED libretro/libretro.c libretro/cds.c libretro/programs.c)
if(ANDROID)
	set_target_properties(arq_ami_libretro PROPERTIES OUTPUT_NAME arq_ami_libretro_android)
endif()
target_link_libraries(arq_ami_libretro arq_ami arqulators-disks arqulators-libretro arqulators-archive ZLIB::ZLIB m)
set_target_properties(arq_ami_libretro PROPERTIES PREFIX "")
target_link_options(arq_ami_libretro PRIVATE -Wl,--version-script=${ARQULATORS_LINK_SCRIPT} -Wl,--no-undefined)

# arq_ami, the standalone app: Arqulators' (arqulators/app) with the core linked in, named by app.cmake
option(ARQ_AMI_APP "Build arq_ami, the standalone SDL2 app" OFF)
if(ARQ_AMI_APP)
	arqulators_app(arq_ami-app DESCRIPTOR ${CMAKE_CURRENT_SOURCE_DIR}/app.cmake
		SOURCES libretro/libretro.c libretro/cds.c libretro/programs.c app/hooks.c INCLUDES ${CMAKE_CURRENT_SOURCE_DIR}/libretro
		LIBS arq_ami arqulators-disks arqulators-libretro)
endif()

# Drives the libretro core like a frontend and checks save states replay exactly
add_executable(coretest tests/coretest.c)
target_include_directories(coretest PRIVATE arqulators/libretro)
target_link_libraries(coretest ZLIB::ZLIB dl)
