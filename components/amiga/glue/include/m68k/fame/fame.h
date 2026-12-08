// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later

/*
 * fame.h shim: lets the unchanged uae4all sources (built with
 * USE_FAME_CORE + USE_FAME_CORE_C) talk to the Musashi 68000 core.
 *
 * src/m68k/m68k_intrf.h does `#include "m68k/fame/fame.h"`.  The build puts
 * glue/include in front of uae4all's src/ on the include path, so this file
 * is found instead of the real FAME header.  It supplies the small subset of
 * the FAME API and of the FAME context struct that uae4all touches outside
 * the CPU core:
 *
 *   M68KCONTEXT.dreg[n] / .areg[n]     -> Musashi D0-D7 / A0-A7 (lvalues)
 *   M68KCONTEXT.sr / .asp / .pc        -> Musashi SR / inactive SP / PC
 *   M68KCONTEXT.interrupts[0] = mask   -> custom.cpp SET_INTERRUPT: pending
 *                                         IRQ levels as a bit mask
 *   M68KCONTEXT.execinfo               -> FAME status bits, bit 0x80 = STOP
 *   m68k_get_pc / m68k_set_register / m68k_get_register,
 *   m68k_stop_emulating / m68k_release_timeslice,
 *   m68k_raise_irq / m68k_lower_irq
 *
 * The implementation is in glue/m68k_intrf_musashi.cpp.
 */
#ifndef __FAME_H__
#define __FAME_H__

#ifndef __cplusplus
#error "uae4all is C++; this shim needs C++"
#endif

#define M68K_OK 0
#define M68K_RUNNING 1
#define M68K_AUTOVECTORED_IRQ -1
#define M68K_SPURIOUS_IRQ -2

typedef enum
{
	M68K_REG_D0 = 0, M68K_REG_D1, M68K_REG_D2, M68K_REG_D3,
	M68K_REG_D4, M68K_REG_D5, M68K_REG_D6, M68K_REG_D7,
	M68K_REG_A0, M68K_REG_A1, M68K_REG_A2, M68K_REG_A3,
	M68K_REG_A4, M68K_REG_A5, M68K_REG_A6, M68K_REG_A7,
	M68K_REG_ASP,
	M68K_REG_PC,
	M68K_REG_SR
} m68k_register;

unsigned m68k_get_pc(void);
int      m68k_get_register(m68k_register reg);
int      m68k_set_register(m68k_register reg, unsigned value);
int      m68k_raise_irq(int level, int vector);
int      m68k_lower_irq(int level);
void     m68k_release_timeslice(void);
void     m68k_stop_emulating(void);
int      m68k_fetch(unsigned address, unsigned memory_space);

/* Musashi keeps D0-D7/A0-A7 in one array (m68ki_cpu.dar); set at init. */
extern unsigned int *musashi_dar;

/* Pending-interrupt bit mask written by custom.cpp. */
void musashi_set_irq_mask(unsigned mask);

struct musashi_reg_array {
	int base;
	unsigned int &operator[](int n) const { return musashi_dar[base + n]; }
};

/* SR, the inactive stack pointer and the PC: read/write through Musashi. */
struct musashi_reg_proxy {
	m68k_register reg;
	operator unsigned() const { return (unsigned)m68k_get_register(reg); }
	musashi_reg_proxy &operator=(unsigned v) { m68k_set_register(reg, v); return *this; }
	musashi_reg_proxy &operator=(const musashi_reg_proxy &o) { return *this = (unsigned)o; }
	musashi_reg_proxy &operator+=(unsigned v) { return *this = (unsigned)*this + v; }
};

struct musashi_irq_slot {
	unsigned char mask;
	operator unsigned char() const { return mask; }
	musashi_irq_slot &operator=(unsigned v) { mask = (unsigned char)v; musashi_set_irq_mask(mask); return *this; }
};

struct musashi_irq_array {
	musashi_irq_slot slot[8];
	musashi_irq_slot &operator[](int n) { return slot[n]; }
};

typedef struct musashi_fame_context
{
	musashi_reg_array dreg;
	musashi_reg_array areg;
	musashi_reg_proxy asp;
	musashi_reg_proxy pc;
	musashi_reg_proxy sr;
	musashi_irq_array interrupts;
	unsigned short execinfo;
	unsigned cycles_counter;
} M68K_CONTEXT;

#endif
