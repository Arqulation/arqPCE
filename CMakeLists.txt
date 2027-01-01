cmake_minimum_required(VERSION 3.13)
# C only: nothing in arqPCE's build is C++ (Arqulators' app then draws with SDL's renderer).
project(arqPCE C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_EXTENSIONS ON)
if(NOT CMAKE_BUILD_TYPE)
	set(CMAKE_BUILD_TYPE Release)
endif()
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
add_compile_options(-Wall -Wextra -Wno-unused-parameter)

set(CORE_SOURCES
	src/pce.c
	src/memorybase.c
	src/hes.c
	src/farlink.c
	src/link.c
	src/cpu.c
	src/cpupart.c
	src/vdc.c
	src/video.c
	src/input.c
	src/cd/cd.c
	src/cd/drive.c
	src/cd/arcade.c
	src/snd/huc6280psg.c
	src/snd/mixer.c
	src/snd/msm5205.c
)
# Kept out of the whole program's optimization, which would slow cpu.c down (see cpupart.c)
set_source_files_properties(src/cpupart.c PROPERTIES COMPILE_OPTIONS -fno-lto)
# The PC-FX
set(FX_SOURCES src/fx/fx.c src/fx/jit.c src/fx/king.c src/fx/rainbow.c src/fx/sound.c src/fx/state.c src/fx/vdc.c)

if(CMAKE_SYSTEM_PROCESSOR MATCHES "^arm" AND NOT CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64")
	include(CheckCSourceCompiles)
	check_c_source_compiles("#if !defined(__ARM_ARCH) || __ARM_ARCH < 7 || __ARM_ARCH_PROFILE == 'M'
#error not ARMv7-A or later
#endif
int main(void) { return 0; }" ARQ_PCE_THUMB2)
	# Thumb-2's smaller machine code fits the instruction cache better
	if(ARQ_PCE_THUMB2)
		add_compile_options(-mthumb)
		add_link_options(-mthumb)
	endif()
endif()

# Arqulators, from the arqulators submodule (git submodule update --init): libretro.h and the libretro
# core's options, RetroArch's archive reading, and the app.
if(NOT EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/arqulators/CMakeLists.txt)
	message(FATAL_ERROR "arqPCE builds with the arqulators submodule: git submodule update --init")
endif()
add_subdirectory(arqulators)

add_library(arq_pce STATIC ${CORE_SOURCES} ${FX_SOURCES})
target_include_directories(arq_pce PUBLIC src)
target_link_libraries(arq_pce PUBLIC m arqulators-v810)
target_compile_options(arq_pce PRIVATE -O3 -falign-functions=64)
# Where the PC-FX's recompiler can't be, its blocks are rows of operations that a C function runs
target_compile_definitions(arq_pce PUBLIC V810JIT_OPS=1)
include(CheckIPOSupported)
check_ipo_supported(RESULT ipo)
if(ipo)
	set_property(TARGET arq_pce PROPERTY INTERPROCEDURAL_OPTIMIZATION TRUE)
endif()

# The PC-FX's own runner, and its save states with bytes changed at random
add_executable(fxfuzz tests/fxfuzz.c)
target_include_directories(fxfuzz PRIVATE src libretro)
target_link_libraries(fxfuzz arq_pce arqulators-disc)
add_executable(jittest tests/jittest.c)
target_include_directories(jittest PRIVATE src libretro)
target_link_libraries(jittest arq_pce arqulators-disc)
add_executable(fxrun tests/fxrun.c)
target_include_directories(fxrun PRIVATE src libretro)
target_link_libraries(fxrun arq_pce arqulators-disc)

# Headless runner for games and test ROMs
add_executable(pcerun tests/pcerun.c)
target_include_directories(pcerun PRIVATE libretro)
target_link_libraries(pcerun arq_pce arqulators-disc)
# The same, watching what a disc's program does (pcerun.c's --trace)
add_executable(pcetrace tests/pcerun.c tests/trace.c ${CORE_SOURCES})
target_compile_definitions(pcetrace PRIVATE PCE_TRACE)
target_include_directories(pcetrace PRIVATE src libretro)
target_link_libraries(pcetrace arqulators-disc m)

# The HuC6280 against SingleStepTests' files
add_executable(ssttest tests/ssttest.c)
target_include_directories(ssttest PRIVATE src)

# Two consoles on a link cable: any two games, and cards made up for it
add_executable(linkrun tests/linkrun.c)
target_link_libraries(linkrun arq_pce)
add_executable(linktest tests/linktest.c)
target_link_libraries(linktest arq_pce)
add_executable(farrun tests/farrun.c)
target_link_libraries(farrun arq_pce)

# The controllers, read as programs read them
add_executable(padtest tests/padtest.c)
target_link_libraries(padtest arq_pce)
# The timer, interrupts, HuCard banks and the SuperGrafx's priorities
add_executable(chiptest tests/chiptest.c)
target_link_libraries(chiptest arq_pce)
# The CD-ROM² unit, with a disc made up for it
add_executable(cdtest tests/cdtest.c)
target_link_libraries(cdtest arq_pce)
# Save states with bytes changed at random
add_executable(statefuzz tests/statefuzz.c)
target_include_directories(statefuzz PRIVATE libretro)
target_link_libraries(statefuzz arq_pce arqulators-disc)

# The sound generator against its manual
add_executable(psgtest tests/psgtest.c)
target_link_libraries(psgtest arq_pce)

# The libretro core, with Arqulators' libretro pieces (core options) and RetroArch's archive reading for
# games in a .zip or .7z (arqulators-archive)
find_package(Threads REQUIRED)
add_library(arq_pce_libretro SHARED libretro/libretro.c libretro/discs.c libretro/extras.c libretro/pcfx.c)
if(ANDROID)
	set_target_properties(arq_pce_libretro PROPERTIES OUTPUT_NAME arq_pce_libretro_android)
endif()
target_link_libraries(arq_pce_libretro arq_pce arqulators-libretro arqulators-disc arqulators-archive ZLIB::ZLIB m Threads::Threads)
set_target_properties(arq_pce_libretro PROPERTIES PREFIX "")
if(APPLE)
	# Apple's linker has no version script; it exports by name and refuses undefined names by itself
	target_link_options(arq_pce_libretro PRIVATE -Wl,-exported_symbol,_retro_*)
else()
	target_link_options(arq_pce_libretro PRIVATE -Wl,--version-script=${ARQULATORS_LINK_SCRIPT} -Wl,--no-undefined)
endif()

# arq_pce, the standalone app: Arqulators' (arqulators/app) with the core linked in, named by app.cmake
option(ARQ_PCE_APP "Build arq_pce, the standalone SDL2 app" OFF)
if(ARQ_PCE_APP)
	arqulators_app(arq_pce-app DESCRIPTOR ${CMAKE_CURRENT_SOURCE_DIR}/app.cmake
		SOURCES libretro/libretro.c libretro/discs.c libretro/extras.c libretro/pcfx.c app/hooks.c arqulators/app/hooks/cdreader.c INCLUDES ${CMAKE_CURRENT_SOURCE_DIR}/libretro
		LIBS arq_pce arqulators-libretro arqulators-disc arqulators-archive Threads::Threads)
endif()

# Drives the libretro core like a frontend and checks save states replay exactly
add_executable(coretest tests/coretest.c)
target_include_directories(coretest PRIVATE arqulators/libretro)
target_link_libraries(coretest ZLIB::ZLIB dl)

# What the core adds to the console: turbo buttons, cheats and the rest
add_executable(extratest tests/extratest.c)
target_include_directories(extratest PRIVATE arqulators/libretro)
target_link_libraries(extratest dl)
add_dependencies(extratest arq_pce_libretro)

# The tests that need no files of anyone else's: ctest --test-dir build
enable_testing()
add_test(NAME psg COMMAND psgtest)
# The PC-FX's processor. Its test needs __float128, which not every machine has.
include(CheckCSourceCompiles)
check_c_source_compiles("int main(void) { __float128 x = 1.0Q; return (int) x; }" ARQ_PCE_FLOAT128)
if(ARQ_PCE_FLOAT128)
	add_executable(kingtest tests/kingtest.c)
target_include_directories(kingtest PRIVATE src libretro)
target_link_libraries(kingtest arq_pce arqulators-disc)
add_test(NAME king COMMAND kingtest)
add_executable(rainbowtest tests/rainbowtest.c)
target_include_directories(rainbowtest PRIVATE src libretro)
target_link_libraries(rainbowtest arq_pce arqulators-disc)
add_test(NAME rainbow COMMAND rainbowtest)
endif()
add_test(NAME fxstates COMMAND fxfuzz)
add_test(NAME fxjit COMMAND jittest)
add_test(NAME fxblocks COMMAND jittest)
set_tests_properties(fxblocks PROPERTIES ENVIRONMENT "ARQPCE_JIT=2")
add_test(NAME pads COMMAND padtest)
add_test(NAME link COMMAND linktest)
add_test(NAME chips COMMAND chiptest)
add_test(NAME cd COMMAND cdtest)
add_test(NAME extras COMMAND extratest $<TARGET_FILE:arq_pce_libretro>)
