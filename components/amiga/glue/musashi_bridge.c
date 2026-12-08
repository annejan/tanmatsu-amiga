// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later

/*
 * Thin C bridge between Musashi (C, its own m68k_register_t enum) and
 * m68k_intrf_musashi.cpp (C++, sees uae4all's FAME-style names).  Keeping the
 * two in separate translation units avoids the M68K_REG_* name clash.
 */
#include "m68k.h"
#include "m68kcpu.h"

unsigned int *musashi_bridge_dar(void) { return m68ki_cpu.dar; }

void musashi_bridge_init(int cpu020)
{
	m68k_init();
	m68k_set_cpu_type(cpu020 ? M68K_CPU_TYPE_68EC020 : M68K_CPU_TYPE_68000);
}

void musashi_bridge_reset(void) { m68k_pulse_reset(); }
int  musashi_bridge_execute(int cycles) { return m68k_execute(cycles); }
void musashi_bridge_set_irq(unsigned level) { m68k_set_irq(level); }
int  musashi_bridge_remaining(void) { return m68k_cycles_remaining(); }
void musashi_bridge_modify_timeslice(int c) { m68k_modify_timeslice(c); }
void musashi_bridge_end_timeslice(void) { m68k_end_timeslice(); }
int  musashi_bridge_stopped(void) { return (CPU_STOPPED & STOP_LEVEL_STOP) != 0; }
void musashi_bridge_unstop(void) { CPU_STOPPED &= ~STOP_LEVEL_STOP; }

unsigned musashi_bridge_get_pc(void) { return m68k_get_reg(NULL, M68K_REG_PC); }
void musashi_bridge_set_pc(unsigned v) { m68k_set_reg(M68K_REG_PC, v); }
unsigned musashi_bridge_get_sr(void) { return m68k_get_reg(NULL, M68K_REG_SR); }
void musashi_bridge_set_sr(unsigned v) { m68k_set_reg(M68K_REG_SR, v); }

/* FAME "ASP" = the stack pointer that is not in A7 right now. */
unsigned musashi_bridge_get_asp(void)
{
	return FLAG_S ? REG_USP : REG_ISP;
}
void musashi_bridge_set_asp(unsigned v)
{
	if (FLAG_S)
		REG_USP = v;
	else
		REG_ISP = v;
}
