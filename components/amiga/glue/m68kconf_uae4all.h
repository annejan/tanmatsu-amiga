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
#ifdef GLUE_PCBASE
/* Opcode and immediate words through a cached host pointer (see below). */
#define M68K_SEPARATE_READS         1
#else
#define M68K_SEPARATE_READS         0
#endif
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
#ifdef GLUE_PCBASE
#define M68K_MONITOR_PC             2
#define M68K_SET_PC_CALLBACK(A)     glue_pc_changed(A)
#else
#define M68K_MONITOR_PC             0
#endif
#define M68K_INSTRUCTION_HOOK       0
#define M68K_EMULATE_PREFETCH       0
#define M68K_EMULATE_ADDRESS_ERROR  0
#define M68K_LOG_ENABLE             0
#define M68K_LOG_1010_1111          0
#define M68K_LOG_TRAP               0
#ifndef GLUE_USE_64_BIT
#define GLUE_USE_64_BIT 1
#endif
#define M68K_USE_64_BIT             GLUE_USE_64_BIT

#ifdef __cplusplus
extern "C" {
#endif
void musashi_uae4all_reset_instr(void);
int  musashi_uae4all_illegal(int opcode);
#ifdef __cplusplus
}
#endif

/*
 * GLUE_INLINE_MEM: memory access without a function call.
 *
 * Musashi (unchanged) calls m68k_read_memory_16(ADDRESS_68K(a)) and friends.
 * These macros turn each call into a static inline function that looks the
 * 64 KB bank up in musashi_mbase[] and reads host memory directly; banks
 * without real memory (custom chips, CIAs) go to the out-of-line
 * musashi_slow_* functions in m68k_intrf_musashi.cpp.  m68k.h's own
 * prototypes expand to redeclarations of the same inline functions.
 *
 * The address is already masked to 24 bits by ADDRESS_68K (68000 and 68EC020
 * both have address_mask 0x00ffffff), so the index is a plain shift.  Entry
 * 256 is bank 0 again, for the second word of a long at $FFFFFE.
 *
 * Memory is kept as host-endian 16-bit words (uae4all's FAME layout): a word
 * is one load, a byte at A is at host offset A^1.
 */
#ifdef GLUE_INLINE_MEM
#if M68K_EMULATE_020 || M68K_EMULATE_030 || M68K_EMULATE_040
#error "GLUE_INLINE_MEM needs a 24-bit address bus"
#endif
#include <stdint.h>
extern uintptr_t musashi_mbase[257];
unsigned int musashi_slow_read_8(unsigned int a);
unsigned int musashi_slow_read_16(unsigned int a);
unsigned int musashi_slow_read_32(unsigned int a);
void musashi_slow_write_8(unsigned int a, unsigned int v);
void musashi_slow_write_16(unsigned int a, unsigned int v);
void musashi_slow_write_32(unsigned int a, unsigned int v);

static inline unsigned int glue_rd8(unsigned int a)
{
	uintptr_t b = musashi_mbase[a >> 16];
	if (__builtin_expect(b != 0, 1))
		return *(const uint8_t *)(b + (a ^ 1));
	return musashi_slow_read_8(a);
}
static inline unsigned int glue_rd16(unsigned int a)
{
	uintptr_t b = musashi_mbase[a >> 16];
	if (__builtin_expect(b != 0, 1))
		return *(const uint16_t *)(b + a);
	return musashi_slow_read_16(a);
}
static inline unsigned int glue_rd32(unsigned int a)
{
	uintptr_t b = musashi_mbase[a >> 16];
	if (__builtin_expect(b != 0 && (a & 0xFFFE) != 0xFFFE, 1)) {
		const uint16_t *p = (const uint16_t *)(b + a);
		return ((unsigned int)p[0] << 16) | p[1];
	}
	return musashi_slow_read_32(a);
}
static inline void glue_wr8(unsigned int a, unsigned int v)
{
	uintptr_t b = musashi_mbase[a >> 16];
	if (__builtin_expect(b != 0, 1))
		*(uint8_t *)(b + (a ^ 1)) = (uint8_t)v;
	else
		musashi_slow_write_8(a, v);
}
static inline void glue_wr16(unsigned int a, unsigned int v)
{
	uintptr_t b = musashi_mbase[a >> 16];
	if (__builtin_expect(b != 0, 1))
		*(uint16_t *)(b + a) = (uint16_t)v;
	else
		musashi_slow_write_16(a, v);
}
static inline void glue_wr32(unsigned int a, unsigned int v)
{
	uintptr_t b = musashi_mbase[a >> 16];
	if (__builtin_expect(b != 0 && (a & 0xFFFE) != 0xFFFE, 1)) {
		uint16_t *p = (uint16_t *)(b + a);
		p[0] = (uint16_t)(v >> 16);
		p[1] = (uint16_t)v;
	} else
		musashi_slow_write_32(a, v);
}
#define m68k_read_memory_8(A)      glue_rd8(A)
#define m68k_read_memory_16(A)     glue_rd16(A)
#define m68k_read_memory_32(A)     glue_rd32(A)
#define m68k_write_memory_8(A, V)  glue_wr8(A, V)
#define m68k_write_memory_16(A, V) glue_wr16(A, V)
#define m68k_write_memory_32(A, V) glue_wr32(A, V)
#endif /* GLUE_INLINE_MEM */

/*
 * GLUE_PCBASE: opcode and immediate words through one cached pointer,
 * musashi_pcbase = host address of Amiga address 0 for the region the PC is
 * in.  Musashi calls M68K_SET_PC_CALLBACK on every jump, return, exception
 * and 32-bit branch (not on 8/16-bit branches: those stay inside a region,
 * and every bank of one region has the same base).  The glue refreshes it
 * when the memory map changes.  0 = the PC is in a bank without memory.
 */
#ifdef GLUE_PCBASE
#ifndef GLUE_INLINE_MEM
#error "GLUE_PCBASE needs GLUE_INLINE_MEM"
#endif
extern uintptr_t musashi_pcbase;
static inline void glue_pc_changed(unsigned int a)
{
	musashi_pcbase = musashi_mbase[a >> 16];
}
static inline unsigned int glue_imm16(unsigned int a)
{
	uintptr_t b = musashi_pcbase;
	if (__builtin_expect(b != 0, 1))
		return *(const uint16_t *)(b + a);
	return musashi_slow_read_16(a);
}
static inline unsigned int glue_imm32(unsigned int a)
{
	uintptr_t b = musashi_pcbase;
	if (__builtin_expect(b != 0, 1)) {
		const uint16_t *p = (const uint16_t *)(b + a);
		return ((unsigned int)p[0] << 16) | p[1];
	}
	return musashi_slow_read_32(a);
}
#define m68k_read_immediate_16(A)  glue_imm16(A)
#define m68k_read_immediate_32(A)  glue_imm32(A)
/* Musashi does not mask the address of a PC-relative read (m68ki_read_pcrel_*
 * in m68kcpu.h), and a negative displacement from a low PC gives $FFxxxxxx:
 * the bank table has entries for 24 bits only. */
static inline unsigned int glue_pcrel8(unsigned int a)  { return glue_rd8(a & 0x00ffffffu); }
static inline unsigned int glue_pcrel16(unsigned int a) { return glue_rd16(a & 0x00ffffffu); }
static inline unsigned int glue_pcrel32(unsigned int a) { return glue_rd32(a & 0x00ffffffu); }
#define m68k_read_pcrelative_8(A)  glue_pcrel8(A)
#define m68k_read_pcrelative_16(A) glue_pcrel16(A)
#define m68k_read_pcrelative_32(A) glue_pcrel32(A)
#endif /* GLUE_PCBASE */

/*
 * GLUE_ALWAYS_INLINE: every "static inline" helper of m68kcpu.h (immediate
 * fetch, effective address, memory access) is inlined into every opcode
 * handler.  Without it GCC stops inlining in the 2000-handler m68kops.c when
 * its unit growth limit is reached, and the helpers become calls.
 */
#ifdef GLUE_ALWAYS_INLINE
#define inline __inline__ __attribute__((always_inline))
#endif

#include "m68kconf.h"

#endif
