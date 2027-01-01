# What the standalone app (Arqulators' app/) is for this core: its names, Android package, look and the
# games it opens. CMake writes them into app-info.h for the C code.
set(APP_ID arq_pce)
set(APP_NAME arqPCE)
set(APP_WORDMARK ARQPCE)
set(APP_ACCENT Orange)
set(APP_JAVA_PACKAGE org.arq_pce.app)
set(APP_JAVA_CLASS Arq_pce)
# Its version, and how it's built: the CMake option that turns it on, and its target.
set(APP_VERSION 1.1.1)
set(APP_BUILD_OPTION ARQ_PCE_APP)
set(APP_BUILD_TARGET arq_pce-app)
# For the desktop: what it is, and the files it opens.
set(APP_COMMENT "PC Engine, TurboGrafx-16, SuperGrafx and PC-FX emulator")
set(APP_MIME application/x-cue application/x-chd application/zip)
# The console's screen: the window is a multiple of it before a game says its own.
set(APP_WINDOW 292 224)
# The game list's files (archives too), and what's looked for inside an archive.
set(APP_EXTENSIONS pce sgx hes cue chd ccd iso m3u mds ecm zip 7z)
set(APP_ARCHIVED pce sgx hes cue ccd iso mds ecm)
# The systems: each one's key (its folder setting is <key>_folder), name, and the folder names it's
# found by in the Games folder (its key and these, any case).
set(APP_SYSTEMS pcengine pcenginecd supergrafx pcfx)
set(APP_SYSTEM_pcengine "PC Engine" pce tg16 turbografx "nec pc engine" "turbografx-16")
set(APP_SYSTEM_pcenginecd "PC Engine CD" pcecd tg16cd tgcd turbografxcd "nec pc engine cd" "turbografx-cd")
set(APP_SYSTEM_supergrafx "SuperGrafx" sgx "nec supergrafx")
set(APP_SYSTEM_pcfx "PC-FX" "pc-fx" "nec pc-fx")
# The keyboard's default keys, as SDL names them (NONE for none), in libretro's order: B, Y, Select,
# Start, Up, Down, Left, Right, A, X, L, R, L2, R2, L3, R3. APP_BUTTON_NAMES names them in the menus,
# - for one the core doesn't use, and APP_BUTTON_ORDER lists them by libretro's numbers.
set(APP_KEYS Z A BACKSPACE RETURN UP DOWN LEFT RIGHT X S Q W NONE NONE NONE NONE)
set(APP_BUTTON_NAMES II III Select Run "D-Pad Up" "D-Pad Down" "D-Pad Left" "D-Pad Right" I IV V VI "Switch 1" "Switch 2" - -)
# I, II, III to VI, Run, Select, then the D-pad.
set(APP_BUTTON_ORDER 8 0 1 9 10 11 3 2 4 5 6 7 12 13 14 15)
# Help texts that name the console's buttons and what the app draws over its picture.
set(APP_HELP_SWAP "Off: I is the right button, as on the consoles. On: I and II swap, and III and IV.")
