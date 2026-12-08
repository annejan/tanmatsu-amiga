# uae4all (Amiga 500 emulator) with the Musashi 68000 core, as an ESP-IDF
# component.
#
# Both come unchanged from their submodules. glue/ puts Musashi behind
# uae4all's CPU interface (m68k_intrf.h) in place of the FAME core, which is
# not built. port/ is the badge: the part of SDL 1.2 that uae4all uses (from
# tanmatsu-descent), the display, the sound, the start-up and the logs.
set(U ${CMAKE_CURRENT_LIST_DIR}/uae4all/src)
set(M ${CMAKE_CURRENT_LIST_DIR}/Musashi)
set(GEN ${CMAKE_CURRENT_BINARY_DIR}/musashi)
if(NOT EXISTS ${U}/main.cpp OR NOT EXISTS ${M}/m68k_in.c)
    message(FATAL_ERROR "uae4all or Musashi is missing. Run: git submodule update --init")
endif()

# Musashi's opcode handlers are generated from m68k_in.c by m68kmake, a
# program for the build machine.
if(NOT EXISTS ${GEN}/m68kops.c)
    find_program(HOST_CC NAMES cc gcc clang REQUIRED)
    file(MAKE_DIRECTORY ${GEN})
    execute_process(COMMAND ${HOST_CC} -O2 -o ${GEN}/m68kmake ${M}/m68kmake.c RESULT_VARIABLE res)
    if(NOT res EQUAL 0)
        message(FATAL_ERROR "Could not build Musashi's m68kmake with ${HOST_CC}")
    endif()
    execute_process(COMMAND ${GEN}/m68kmake ${GEN} ${M}/m68k_in.c RESULT_VARIABLE res)
    if(NOT res EQUAL 0)
        message(FATAL_ERROR "m68kmake failed")
    endif()
endif()

# What a native build compiles, without the FAME core (m68k/fame/) and the
# start menu (menu/menu_main.cpp, port/amiga_tanmatsu.cpp instead).
set(uae_names
    savestate audio autoconf blitfunc blittable blitter cia savedisk
    compiler custom disk drawing ersatz gfxutil keybuf main md-support
    memory missing gui od-joy sound sdlgfx writelog zfile
    menu/fade menu/menu menu/menu_load menu/menu_save
    vkbd/vkbd
    lib7z/7zAlloc lib7z/7zBuf2 lib7z/7zBuf lib7z/7zCrc lib7z/7zDecode
    lib7z/7zExtract lib7z/7zFile lib7z/7zHeader lib7z/7zIn lib7z/7zItem
    lib7z/7zStream lib7z/Alloc lib7z/Bcj2 lib7z/Bra86 lib7z/BraIA64
    lib7z/Bra lib7z/LzFind lib7z/LzmaDec lib7z/LzmaEnc lib7z/lzma
)
# uae4all's blitter turns filled vector objects into outlines or nothing:
# the fill bit is cut off the blit function index, the fill table is never
# built, the fill carry is not reset per line, and line mode writes only
# with the D channel on. patches/uae4all-blitter-fill-line.patch fixes that.
# The submodule stays unchanged: the three files are patched into the build
# folder and compiled from there.
set(P ${CMAKE_CURRENT_BINARY_DIR}/uae4all-patched)
set(uae_patch ${CMAKE_CURRENT_LIST_DIR}/patches/uae4all-blitter-fill-line.patch)
set(uae_patched blitter blitfunc custom)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${uae_patch})
if(NOT EXISTS ${P}/stamp OR ${uae_patch} IS_NEWER_THAN ${P}/stamp)
    find_program(PATCH_TOOL patch REQUIRED)
    file(REMOVE_RECURSE ${P})
    file(MAKE_DIRECTORY ${P}/src)
    foreach(n ${uae_patched})
        file(COPY ${U}/${n}.cpp DESTINATION ${P}/src)
    endforeach()
    execute_process(COMMAND ${PATCH_TOOL} -p1 -s -d ${P} -i ${uae_patch} RESULT_VARIABLE res)
    if(NOT res EQUAL 0)
        message(FATAL_ERROR "${uae_patch} does not apply to uae4all")
    endif()
    file(TOUCH ${P}/stamp)
endif()

set(uae_srcs)
foreach(n ${uae_names})
    if(n IN_LIST uae_patched)
        list(APPEND uae_srcs ${P}/src/${n}.cpp)
    else()
        list(APPEND uae_srcs ${U}/${n}.cpp)
    endif()
endforeach()

# Without softfloat/softfloat.c: only the 68040's FPU uses it, and this
# configuration (glue/m68kconf_uae4all.h) has a 68000 and a 68EC020.
set(musashi_srcs ${M}/m68kcpu.c ${GEN}/m68kops.c)
set(glue_srcs glue/m68k_intrf_musashi.cpp glue/musashi_bridge.c)
set(port_srcs
    port/amiga_tanmatsu.cpp
    port/audio.c
    port/crashlog.c
    port/display.c
    port/sdl12_audio.c
    port/sdl12_core.c
    port/sdl12_events.c
    port/sdl12_video.c
    port/sdlog.c
    port/usb_hid.c
)

idf_component_register(
    SRCS ${uae_srcs} ${musashi_srcs} ${glue_srcs} ${port_srcs}
    INCLUDE_DIRS port
    PRIV_INCLUDE_DIRS shim
    PRIV_REQUIRES
        badge-bsp
        badge_hid
        bootloader_support
        esp_driver_i2s
        esp_driver_ppa
        esp_lcd
        esp_mm
        esp_pm
        esp_timer
        esp_system
        fatfs
        freertos
        zlib
    LDFRAGMENTS linker.lf
)

# uae4all's build flags (as Makefile.linux has them), with the paths on the
# SD card. USE_FAME_CORE chooses the memory layout that the glue expects.
# DOUBLEBUFFER: the picture is flipped, and uae4all asks for the pixels
# again after each flip (port/sdl12_video.c hands out two pictures in turn).
# Not EMULATED_JOYSTICK: that is for handhelds without a keyboard, and takes
# Return, Esc, Tab, Backspace, Space and the arrows away from the Amiga.
set(uae_defs
    USE_SDL DOUBLEBUFFER
    "GCCCONSTFUNC=__attribute__((const))" USE_UNDERSCORE REGPARAM=
    OPTIMIZED_FLAGS SHM_SUPPORT_LINKS=0 OS_WITHOUT_MEMORY_MANAGEMENT VKBD_ALWAYS
    "ROM_PATH_PREFIX=\"/sd/amiga/\"" "DATA_PREFIX=\"/sd/amiga/data/\"" "SAVE_PREFIX=\"/sd/amiga/\""
    NO_DEFAULT_THROTTLE USE_ZFILE NO_THREADS USE_LIB7Z
    EXACT_CURRENT_HPOS USE_FAME_CORE USE_FAME_CORE_C
)
# glue/include comes before uae4all's own folders: its m68k/fame/fame.h
# stands in for FAME's.
set(uae_incs
    ${CMAKE_CURRENT_LIST_DIR}/glue/include ${CMAKE_CURRENT_LIST_DIR}/glue/include-stub
    ${U} ${U}/include ${U}/menu ${U}/vkbd ${CMAKE_CURRENT_LIST_DIR}/shim ${CMAKE_CURRENT_LIST_DIR}/port
)
set(uae_cxx_opts "-std=gnu++11;-fpermissive;-fno-exceptions;-w;-O2;-fno-strict-aliasing")
foreach(src ${uae_srcs} ${CMAKE_CURRENT_LIST_DIR}/glue/m68k_intrf_musashi.cpp
            ${CMAKE_CURRENT_LIST_DIR}/port/amiga_tanmatsu.cpp)
    set_property(SOURCE ${src} APPEND PROPERTY COMPILE_DEFINITIONS ${uae_defs})
    set_property(SOURCE ${src} APPEND PROPERTY INCLUDE_DIRECTORIES ${uae_incs})
endforeach()
set_property(SOURCE ${uae_srcs} ${CMAKE_CURRENT_LIST_DIR}/glue/m68k_intrf_musashi.cpp
    APPEND PROPERTY COMPILE_OPTIONS ${uae_cxx_opts})
set_property(SOURCE port/amiga_tanmatsu.cpp APPEND PROPERTY COMPILE_OPTIONS "-std=gnu++20;-w")

# The glue's speed options (glue/m68kconf_uae4all.h and glue/musashi_bridge.c
# say what each does): memory access inline through a bank table, opcode
# words through a cached pointer, an execute loop without the per-instruction
# register copy. Measured on a PC: 17% fewer instructions per frame, the same
# picture and sound.
set(glue_defs GLUE_INLINE_MEM GLUE_PCBASE GLUE_FAST_EXEC=2 GLUE_USE_64_BIT=0)
set_property(SOURCE ${musashi_srcs} ${CMAKE_CURRENT_LIST_DIR}/glue/musashi_bridge.c
    ${CMAKE_CURRENT_LIST_DIR}/glue/m68k_intrf_musashi.cpp APPEND PROPERTY
    COMPILE_DEFINITIONS ${glue_defs})

# Musashi, with the configuration in glue/m68kconf_uae4all.h
set_property(SOURCE ${musashi_srcs} ${CMAKE_CURRENT_LIST_DIR}/glue/musashi_bridge.c APPEND PROPERTY
    COMPILE_DEFINITIONS "MUSASHI_CNF=\"m68kconf_uae4all.h\"")
set_property(SOURCE ${musashi_srcs} ${CMAKE_CURRENT_LIST_DIR}/glue/musashi_bridge.c APPEND PROPERTY
    INCLUDE_DIRECTORIES ${GEN} ${CMAKE_CURRENT_LIST_DIR}/glue ${M})
set_property(SOURCE ${musashi_srcs} ${CMAKE_CURRENT_LIST_DIR}/glue/musashi_bridge.c APPEND PROPERTY
    COMPILE_OPTIONS "-w;-O2")

# exit() goes back to the launcher (port/amiga_tanmatsu.cpp)
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=exit")
# Every load of the Kickstart ROM reads the chosen file (the same file):
# uae4all_init_rom(const char*)
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=_Z16uae4all_init_romPKc")
if(NOT AMIGA_RELEASE)
    # port/crashlog.c keeps the registers of a crash for the next run.
    target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=esp_panic_handler")
endif()
