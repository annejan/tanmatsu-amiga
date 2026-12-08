// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later

/*
 * Musashi configuration for uae4all (selected with -DMUSASHI_CNF).
 * Sets the options uae4all needs, then pulls in Musashi's own m68kconf.h
 * for every option left at its default (all of them are #ifndef-guarded).
 *
 * CPU: plain 68000 (A500).  EC020 is compiled in as well so that a 68020-only
 * Kickstart (A1200 3.x) can be run with UAE4ALL_CPU=020; other models are off.
 */
#ifndef M68KCONF_UAE4ALL_H
#define M68KCONF_UAE4ALL_H

#define M68K_EMULATE_010            0
#define M68K_EMULATE_EC020          1
#define M68K_EMULATE_020            0
#define M68K_EMULATE_030            0
#define M68K_EMULATE_040            0
#define M68K_EMULATE_PMMU           0

/* All reads go through m68k_read_memory_xx (uae4all memory banks). */
#define M68K_SEPARATE_READS         0
#define M68K_SIMULATE_PD_WRITES     0

/* Amiga interrupts are autovectored (levels 1-6 from the custom chips). */
#define M68K_EMULATE_INT_ACK        0
#define M68K_INT_ACK_CALLBACK(A)    0

#define M68K_EMULATE_BKPT_ACK       0
#define M68K_BKPT_ACK_CALLBACK()

#define M68K_EMULATE_TRACE          0

/* RESET instruction: reset the custom chips/CIAs like UAE's own core does. */
#define M68K_EMULATE_RESET          2
#define M68K_RESET_CALLBACK()       musashi_uae4all_reset_instr()

/* Illegal instruction hook: Cloanto ROM opcodes (as FAME's uae_chk_handler). */
#define M68K_ILLG_HAS_CALLBACK      2
#define M68K_ILLG_CALLBACK(opcode)  musashi_uae4all_illegal(opcode)

#define M68K_CMPILD_HAS_CALLBACK    0
#define M68K_RTE_HAS_CALLBACK       0
#define M68K_TAS_HAS_CALLBACK       0
#define M68K_TRAP_HAS_CALLBACK      0
#define M68K_EMULATE_FC             0
#define M68K_MONITOR_PC             0
#define M68K_INSTRUCTION_HOOK       0
#define M68K_EMULATE_PREFETCH       0
#define M68K_EMULATE_ADDRESS_ERROR  0
#define M68K_LOG_ENABLE             0
#define M68K_LOG_1010_1111          0
#define M68K_LOG_TRAP               0
#define M68K_USE_64_BIT             1

#ifdef __cplusplus
extern "C" {
#endif
void musashi_uae4all_reset_instr(void);
int  musashi_uae4all_illegal(int opcode);
#ifdef __cplusplus
}
#endif

#include "m68kconf.h"

#endif
