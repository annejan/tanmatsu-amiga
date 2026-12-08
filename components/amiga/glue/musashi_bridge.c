// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later

/*
 * Thin C bridge between Musashi (C, its own m68k_register_t enum) and
 * m68k_intrf_musashi.cpp (C++, sees uae4all's FAME-style names).  Keeping the
 * two in separate translation units avoids the M68K_REG_* name clash.
 */
#include "m68k.h"
#include "m68kcpu.h"
#include "m68kops.h"

unsigned int *musashi_bridge_dar(void) { return m68ki_cpu.dar; }

void musashi_bridge_init(int cpu020)
{
	m68k_init();
	m68k_set_cpu_type(cpu020 ? M68K_CPU_TYPE_68EC020 : M68K_CPU_TYPE_68000);
}

void musashi_bridge_reset(void) { m68k_pulse_reset(); }
#if GLUE_FAST_EXEC + 0 >= 1
/*
 * m68k_execute() without the two things this configuration never uses:
 * the copy of D0-D7/A0-A7 to dar_save before every instruction and the
 * setjmp() per call.  Both only serve the bus error exception
 * (m68k_pulse_bus_error), which the glue never raises.  The rest is
 * Musashi's loop, statement for statement.
 */
extern int m68ki_initial_cycles;
int musashi_bridge_execute(int num_cycles)
{
	if (RESET_CYCLES) {
		int rc = RESET_CYCLES;
		RESET_CYCLES = 0;
		num_cycles -= rc;
		if (num_cycles <= 0)
			return rc;
	}
	SET_CYCLES(num_cycles);
	m68ki_initial_cycles = num_cycles;
	m68ki_check_interrupts();
	if (!CPU_STOPPED) {
#if GLUE_FAST_EXEC >= 2
		/* The same loop with the opcode, the cycle table and the address
		 * mask in locals: no handler changes REG_IR, the CPU type or the
		 * mask, so nothing is reloaded after the call. */
		const unsigned char *const cyc = CYC_INSTRUCTION;
		const uint mask = CPU_ADDRESS_MASK;
		do {
			uint pc = REG_PC, ir;
			REG_PPC = pc;
			REG_PC = pc + 2;
			ir = m68k_read_immediate_16(pc & mask);
			REG_IR = ir;
			m68ki_instruction_jump_table[ir]();
			USE_CYCLES(cyc[ir]);
		} while (GET_CYCLES() > 0);
#else
		do {
			REG_PPC = REG_PC;
			REG_IR = m68ki_read_imm_16();
			m68ki_instruction_jump_table[REG_IR]();
			USE_CYCLES(CYC_INSTRUCTION[REG_IR]);
		} while (GET_CYCLES() > 0);
#endif
		REG_PPC = REG_PC;
	} else
		SET_CYCLES(0);
	return m68ki_initial_cycles - GET_CYCLES();
}
#else
int  musashi_bridge_execute(int cycles) { return m68k_execute(cycles); }
#endif
#ifdef GLUE_PCBASE
uintptr_t musashi_pcbase;
void musashi_bridge_refresh_pc(void) { glue_pc_changed(ADDRESS_68K(REG_PC)); }
#else
void musashi_bridge_refresh_pc(void) { }
#endif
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
