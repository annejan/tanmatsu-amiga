# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: GPL-3.0-or-later
#
# PC checks of the emulator core and the port's plain-C parts.
#
#   make hosttest (or make -C hosttest -j8 after tools/get-core.sh)
#                                   the five builds, keystest, statstest,
#                                   amenutest, starttest, statelayout, settingstest, drawtest, gapfadetest
#                                   padmousetest and looktest
#   hosttest/run.sh ...             see run.sh
#   hosttest/restart.sh ...         see restart.sh
#   hosttest/statetest.sh ...       see statetest.sh
#
# Six builds of esp32ami's core, from source trees mktrees.sh makes in
# build/src-<name> (from the submodules in external/, at the commits this
# repository pins):
#   up     upstream, unchanged (68000 fixed by flags, separate files)
#   tune   upstream + patches/20 (identical-output series), the app's flags
#   fix    upstream + ref/hang-fix-original.diff (the hang fixes as written)
#   pre40  the app's patches before 40 (10, 11, 20, 30, 31), the app's flags
#   app    core/ with the 68000 fixed (the app up to 0.5.0): patches 10, 11, 20, 30, 31, 40
#   a12    core/ with the CPU chosen at run time (the app from 0.6.0; HT_MODEL=1200: the A1200;
#          HT_CD=: the CD32, with the app's akiko.c)
# The front end (hosttest.c) links the port's views.c, overlay.c, stats.c
# and rofiles.c (the read-only guard) and PAX for the overlay's text.
# amenutest.sh plays the menu's pages by the keys, by a gamepad and by a
# mouse, with the port kit's tpk_menu, and draws them into build/out/menu.
# starttest.sh plays the app's start (main/main.c as it is): its questions
# by the keys, by a gamepad and by a mouse.

HERE    := $(dir $(abspath $(lastword $(MAKEFILE_LIST))))
PROJ    := $(abspath $(HERE)..)
B       := $(HERE)build
PORT    := $(PROJ)/components/port
# PAX as the build fetched it (make build first)
PAX     ?= $(PROJ)/managed_components/robotman2412__pax-gfx
CC      := gcc
WARN    := -Wall -Wextra -Wno-unused-parameter
BASE    := -O2 -g -DEMUDBG_OFF -DM68K_NO_BUS_ERRORS -DM68K_PROGRAM_READS
# The app's: the 68000 fixed, no FPU or SoftFloat, Musashi and mem.c in one unit
APPDEFS := -DAMI_68000_ONLY -DM68K_NO_FPU -DHT_TUNED

PAX_LIB := $(B)/pax/libpax_gfx.a
PAX_INC := -I$(PAX)/core/include -I$(PAX)/core/src/ptq/src

all: $(B)/ht-up $(B)/ht-tune $(B)/ht-fix $(B)/ht-pre40 $(B)/ht-app $(B)/keystest $(B)/statstest \
     $(B)/settingstest $(B)/drawtest $(B)/cdimagetest $(B)/gapfadetest $(B)/padmousetest $(B)/looktest
	mkdir -p $(B)/out $(B)/out/cd
	$(B)/cdimagetest $(B)/out/cd
	$(B)/keystest
	$(B)/statstest $(B)/out/statstest-log.txt
	$(B)/settingstest $(B)/out
	$(HERE)amenutest.sh $(B)/out/menu
	$(HERE)starttest.sh
	$(HERE)statelayout.sh
	$(B)/drawtest
	$(B)/gapfadetest
	$(B)/padmousetest
	$(B)/looktest

$(B)/.trees: $(HERE)mktrees.sh $(wildcard $(PROJ)/patches/*.diff) $(HERE)ref/hang-fix-original.diff $(PROJ)/core/.patched
	$(HERE)mktrees.sh
	touch $@

$(PAX_LIB):
	cmake -S $(PAX) -B $(B)/pax -DPAX_STATIC=ON -DCMAKE_BUILD_TYPE=Release >/dev/null
	cmake --build $(B)/pax -j8 --target pax_gfx >/dev/null

# One core build: $(1) name, rebuilt when a source of that core changes
# (a patch applied by hand to core/ too), $(2) source root, $(3) 1 for the one unit, $(4) defines
define core
$(1)_AMI  := $(2)/esp32ami/components/amiga
$(1)_M68K := $(2)/esp32emu/components/musashi
$(1)_INC  := -I$$($(1)_AMI)/include -I$$($(1)_AMI) -I$$($(1)_M68K) -I$$($(1)_M68K)/musashi -I$$($(1)_M68K)/generated -I$(2)/esp32emu/components/emudbg/include
$(1)_DEFS := $(BASE) $(4)
# (HT_CD32: the app's Akiko and CD reader too)
$(1)_CD32 := $(if $(findstring HT_CD32,$(4)),$(PORT)/akiko.c $(PORT)/cdtv.c $(PORT)/cdimage.c $(PORT)/fmv.c)
$(B)/ht-$(1): $(B)/.trees $$(wildcard $$($(1)_AMI)/*.[ch] $$($(1)_AMI)/include/*.h $$($(1)_M68K)/*.[ch] $$($(1)_M68K)/musashi/*.[ch] $$($(1)_M68K)/generated/*.[ch]) $(HERE)hosttest.c $(PORT)/views.c $(PORT)/overlay.c $(PORT)/stats.c $(PORT)/rofiles.c $(PAX_LIB) $$($(1)_CD32)
	mkdir -p $(B)/obj-$(1)
	set -e; cd $(B)/obj-$(1); \
	srcs="$$$$(ls $$($(1)_AMI)/*.c | grep -v -e '/jit.c$$$$' -e '/jit_rv.c$$$$' -e '/cpu_unit.c$$$$' $(if $(filter 1,$(3)),-e '/mem.c$$$$'))"; \
	if [ "$(3)" = 1 ]; then srcs="$$$$srcs $$($(1)_AMI)/cpu_unit.c"; \
	else srcs="$$$$srcs $$($(1)_M68K)/musashi/m68kcpu.c $$($(1)_M68K)/generated/m68kops.c"; fi; \
	case "$(4)" in *M68K_NO_FPU*) ;; *) srcs="$$$$srcs $$($(1)_M68K)/musashi/softfloat/softfloat.c";; esac; \
	for s in $$$$srcs $$($(1)_M68K)/musashi/m68kdasm.c $$($(1)_M68K)/m68k_dbg.c $(2)/esp32emu/components/emudbg/emudbg.c; do $(CC) $$($(1)_DEFS) -w $$($(1)_INC) -c $$$$s -o $$$$(basename $$$$s .c).o & done; wait
	$(CC) $$($(1)_DEFS) $(WARN) -Werror $$($(1)_INC) -I$(PORT) $(PAX_INC) -o $$@ $(HERE)hosttest.c \
	    $(PORT)/views.c $(PORT)/overlay.c $(PORT)/stats.c $(PORT)/rofiles.c $$($(1)_CD32) $(B)/obj-$(1)/*.o $(PAX_LIB) \
	    -Wl,--wrap=fopen -Wl,--wrap=remove -Wl,--wrap=rename -lm -lpthread -lz
endef

$(eval $(call core,up,$(B)/src-up,0,))
$(eval $(call core,tune,$(B)/src-tune,1,$(APPDEFS)))
$(eval $(call core,fix,$(B)/src-fix,0,))
$(eval $(call core,pre40,$(B)/src-pre40,1,$(APPDEFS)))
$(eval $(call core,app,$(PROJ)/core,1,$(APPDEFS) -DHT_STATES))
# The app's core with the CPU chosen at run time (68000 or the A1200's 68EC020)
$(eval $(call core,a12,$(PROJ)/core,1,-DM68K_RUNTIME -DHT_STATES -DHT_CD32))

$(B)/keystest: $(HERE)keystest.c $(PORT)/keys.c $(PORT)/keys.h
	mkdir -p $(B)
	$(CC) -O1 -g $(WARN) -Werror -I$(PORT) -I$(PROJ)/core/esp32ami/components/amiga/include -o $@ $(HERE)keystest.c $(PORT)/keys.c

$(B)/statstest: $(HERE)statstest.c $(PORT)/stats.c $(PORT)/stats.h
	mkdir -p $(B)
	$(CC) -O1 -g $(WARN) -Werror -I$(PORT) -o $@ $(HERE)statstest.c $(PORT)/stats.c

$(B)/cdimagetest: $(HERE)cdimagetest.c $(PORT)/cdimage.c $(PORT)/cdimage.h
	mkdir -p $(B)
	$(CC) -O1 -g $(WARN) -Werror -I$(PORT) -o $@ $(HERE)cdimagetest.c $(PORT)/cdimage.c

$(B)/settingstest: $(HERE)settingstest.c $(PORT)/settings.c $(PORT)/settings.h $(PORT)/drawrate.h
	mkdir -p $(B)
	$(CC) -O1 -g $(WARN) -Werror -I$(PORT) -o $@ $(HERE)settingstest.c $(PORT)/settings.c

# usb_hid.c as it is, with stand-ins for the USB host (the BSP's and the
# port kit's own headers: managed_components, as starttest.sh)
$(B)/padmousetest: $(HERE)padmousetest.c $(PORT)/padmouse.c $(PORT)/padmouse.h $(PORT)/usb_hid.c $(PORT)/usb_hid.h
	mkdir -p $(B)
	$(CC) -O1 -g $(WARN) -Werror -fsanitize=address,undefined -I$(HERE)startstubs \
	    -I$(PROJ)/managed_components/badgeteam__badge-bsp -I$(PROJ)/managed_components/badgeteam__hid-host/include \
	    -I$(PROJ)/port-kit/components/tpk_badge_hid/include -I$(PROJ)/port-kit/components/tpk_menu/include \
	    -I$(PORT) -I$(PROJ)/core/esp32ami/components/amiga/include \
	    -o $@ $(HERE)padmousetest.c $(PORT)/usb_hid.c $(PORT)/padmouse.c -lm

# usb_hid.c and startask.c as they are, with the port kit's own USB code and
# menu and the kit's stand-ins for ESP-IDF (port-kit/test/stubs), as the
# kit's test_look.c is built. The linker drops what starts the USB host.
KIT      := $(PROJ)/port-kit
MANAGED  := $(PROJ)/managed_components
$(B)/looktest: $(HERE)looktest.c $(PORT)/usb_hid.c $(PORT)/usb_hid.h $(PORT)/startask.c $(PORT)/startask.h $(PORT)/padmouse.c \
               $(KIT)/components/tpk_badge_hid/src/badge_hid_host.c $(wildcard $(KIT)/components/tpk_menu/src/*.[ch])
	mkdir -p $(B)
	$(CC) -std=gnu17 -O1 -g -D_GNU_SOURCE $(WARN) -Werror -Wno-sign-compare -Wno-missing-field-initializers -Wno-unused-function \
	    -fsanitize=address,undefined -ffunction-sections -fdata-sections -Wl,--gc-sections \
	    -DESP_LOG_WARN=2 -DESP_LOG_ERROR=1 '-Desp_log_level_set(tag,level)=((void)0)' \
	    -I$(KIT)/test/stubs -iquote $(MANAGED)/espressif__usb_host_hid/include -I$(MANAGED)/badgeteam__hid-host/include \
	    -I$(MANAGED)/badgeteam__badge-bsp -I$(KIT)/components/tpk_badge_hid/include -I$(KIT)/components/tpk_badge_hid/src \
	    -I$(KIT)/components/tpk_menu/include -I$(KIT)/components/tpk_menu/src \
	    -I$(PORT) -I$(PROJ)/core/esp32ami/components/amiga/include \
	    -o $@ $(HERE)looktest.c $(PORT)/usb_hid.c $(PORT)/startask.c $(PORT)/padmouse.c \
	    $(KIT)/components/tpk_menu/src/tpk_menu.c $(KIT)/components/tpk_menu/src/tpk_menu_draw.c \
	    $(KIT)/components/tpk_menu/src/tpk_menu_font.c -lm

$(B)/gapfadetest: $(HERE)gapfadetest.c $(PORT)/gapfade.c $(PORT)/gapfade.h
	mkdir -p $(B)
	$(CC) -O1 -g $(WARN) -Werror -I$(PORT) -o $@ $(HERE)gapfadetest.c $(PORT)/gapfade.c -lm

$(B)/drawtest: $(HERE)drawtest.c $(PORT)/drawrate.c $(PORT)/drawrate.h
	mkdir -p $(B)
	$(CC) -O1 -g $(WARN) -Werror -I$(PORT) -o $@ $(HERE)drawtest.c $(PORT)/drawrate.c -lm

clean:
	rm -rf $(B)

# Short names: make -C hosttest ht-a12
ht-%: $(B)/ht-% ;

.PHONY: all clean
