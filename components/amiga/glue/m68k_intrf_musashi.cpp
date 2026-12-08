// SPDX-FileCopyrightText: 2005-2006 Chui and the uae4all authors
// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-2.0-or-later
// 
// After uae4all's src/m68k/fame/m68k_intrf.cpp, which it replaces.

/*
 * uae4all CPU interface (src/m68k/m68k_intrf.h) implemented on Musashi.
 *
 * Replaces src/m68k/fame/m68k_intrf.cpp + famec.cpp.  It mirrors the FAME
 * version function by function:
 *
 *   init_memmaps / map_zone   256 x 64 KB bank table (24-bit bus).  Banks
 *                             with real memory (chip, slow, ROM) are read
 *                             directly; the rest go through the addrbank
 *                             bget/wget/bput/wput handlers, as in FAME.
 *   m68k_go / m68k_run        main loop: run the CPU for the time to the next
 *                             chipset event, convert used CPU cycles to
 *                             chipset cycles, do_cycles(), do_specialties().
 *   uae4all_reset             CPU reset with SSP/PC from $F80000/$F80004.
 *   save_cpu / restore_cpu    savestate CPU chunk.
 *
 * The build defines USE_FAME_CORE + USE_FAME_CORE_C, so the rest of uae4all
 * keeps the FAME memory layout: RAM and ROM are stored as host-endian 16-bit
 * words (bytes swapped in pairs on a little-endian host).  A byte at Amiga
 * address A is therefore at host offset A^1, a word at A is one native load.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#include "sysconfig.h"
#include "sysdeps.h"
#include "debug_uae4all.h"
#include "config.h"
#include "uae.h"
#include "options.h"
#include "memory.h"
#include "custom.h"
#include "autoconf.h"
#include "ersatz.h"
#include "debug.h"
#include "compiler.h"
#include "gui.h"
#include "savestate.h"
#include "blitter.h"
#include "events.h"
#include "m68k/m68k_intrf.h"

/* ---- Musashi bridge (glue/musashi_bridge.c) ---------------------------- */
extern "C" {
unsigned int *musashi_bridge_dar(void);
void musashi_bridge_init(int cpu020);
void musashi_bridge_reset(void);
int  musashi_bridge_execute(int cycles);
void musashi_bridge_set_irq(unsigned level);
int  musashi_bridge_remaining(void);
void musashi_bridge_modify_timeslice(int c);
void musashi_bridge_end_timeslice(void);
int  musashi_bridge_stopped(void);
void musashi_bridge_refresh_pc(void);
unsigned musashi_bridge_get_pc(void);
void musashi_bridge_set_pc(unsigned v);
unsigned musashi_bridge_get_sr(void);
void musashi_bridge_set_sr(unsigned v);
unsigned musashi_bridge_get_asp(void);
void musashi_bridge_set_asp(unsigned v);
}

/* ---- headless/bench hook (glue/headless.cpp) --------------------------- */
void glue_frame_hook(void);
extern Uint32 uae4all_numframes;

/* ---- globals that the FAME interface provides to the rest of uae4all --- */
int uae4all_go_interrupt = 0;
unsigned mispcflags = 0;
signed int io_cycle_counter = 0;   /* custom.cpp writes IO_CYCLE; unused */

int m68k_speed = 5;
static double cycles_factor = 1.0;
/* The same as 16.16 fixed point: the ESP32-P4's FPU has no doubles. */
static unsigned cycles_factor_q16 = 65536;
static unsigned timeslice_shift = 6;
int next_positions[512];
int *next_vpos = &next_positions[0];
int in_m68k_go = 0;

unsigned int *musashi_dar = 0;

M68K_CONTEXT m68kcontext = {
	{ 0 }, { 8 },
	{ M68K_REG_ASP }, { M68K_REG_PC }, { M68K_REG_SR },
	{ }, 0, 0
};

static int musashi_executing = 0;
static int musashi_cpu020 = 0;

/* ---- memory map --------------------------------------------------------- */

struct musashi_bank {
	uintptr_t base;     /* host address of Amiga address 0 for this bank, or 0 */
	addrbank *ab;       /* handlers when base == 0 */
};
static musashi_bank mbank[256];

#ifdef GLUE_INLINE_MEM
/* Musashi reads and writes real memory inline through this table (see
 * m68kconf_uae4all.h); the functions below are then only the slow path. */
extern "C" { uintptr_t musashi_mbase[257]; }
#define m68k_read_memory_8   musashi_slow_read_8
#define m68k_read_memory_16  musashi_slow_read_16
#define m68k_read_memory_32  musashi_slow_read_32
#define m68k_write_memory_8  musashi_slow_write_8
#define m68k_write_memory_16 musashi_slow_write_16
#define m68k_write_memory_32 musashi_slow_write_32
#endif

void clear_fame_mem_dummy(void)
{
}

/*
 * uae4all has no serial port: SERDATR ($DFF018) reads 0, so "transmit buffer
 * empty" never comes and the AROS ROM spins in its serial debug output.
 * Report TBE|TSRE on CPU reads of SERDATR (custom.cpp itself is unchanged).
 */
#define SERDATR_IDLE 0x3000

static __inline__ unsigned mem_read16(unsigned a)
{
	const musashi_bank &b = mbank[(a >> 16) & 0xFF];
	if (b.base)
		return *(const uae_u16 *)(b.base + (a & 0xFFFFFF));
	unsigned v = b.ab->wget(a & 0xFFFFFF) & 0xFFFF;
	if ((a & 0x1FE) == 0x018 && b.ab == &custom_bank)
		v |= SERDATR_IDLE;
	return v;
}

static __inline__ void mem_write16(unsigned a, unsigned v)
{
	const musashi_bank &b = mbank[(a >> 16) & 0xFF];
	if (b.base)
		*(uae_u16 *)(b.base + (a & 0xFFFFFF)) = (uae_u16)v;
	else
		b.ab->wput(a & 0xFFFFFF, v & 0xFFFF);
}

extern "C" unsigned int m68k_read_memory_8(unsigned int a)
{
	const musashi_bank &b = mbank[(a >> 16) & 0xFF];
	if (b.base)
		return *(const uae_u8 *)(b.base + ((a & 0xFFFFFF) ^ 1));
	unsigned v = b.ab->bget(a & 0xFFFFFF) & 0xFF;
	if ((a & 0x1FF) == 0x018 && b.ab == &custom_bank)
		v |= SERDATR_IDLE >> 8;
	return v;
}

extern "C" unsigned int m68k_read_memory_16(unsigned int a)
{
	return mem_read16(a);
}

extern "C" unsigned int m68k_read_memory_32(unsigned int a)
{
	return (mem_read16(a) << 16) | mem_read16(a + 2);
}

extern "C" void m68k_write_memory_8(unsigned int a, unsigned int v)
{
	const musashi_bank &b = mbank[(a >> 16) & 0xFF];
	if (b.base)
		*(uae_u8 *)(b.base + ((a & 0xFFFFFF) ^ 1)) = (uae_u8)v;
	else
		b.ab->bput(a & 0xFFFFFF, v & 0xFF);
}

extern "C" void m68k_write_memory_16(unsigned int a, unsigned int v)
{
	mem_write16(a, v);
}

extern "C" void m68k_write_memory_32(unsigned int a, unsigned int v)
{
	mem_write16(a, v >> 16);
	mem_write16(a + 2, v);
}

/* Only referenced when m68kdasm.c is linked; kept for completeness. */
extern "C" unsigned int m68k_read_disassembler_16(unsigned int a) { return mem_read16(a); }
extern "C" unsigned int m68k_read_disassembler_32(unsigned int a) { return m68k_read_memory_32(a); }

/*
 * Optional 512 KB extended ROM at $E00000-$E7FFFF (UAE4ALL_EXTROM=file),
 * needed by the AROS m68k ROM pair (aros-rom.bin at $F80000 as kick.rom,
 * aros-ext.bin here).  uae4all itself only loads one Kickstart image, so this
 * is mapped on the CPU side only, in the same byte-swapped word layout.
 */
static uae_u8 *ext_rom = 0;

static void load_ext_rom(void)
{
	static int tried = 0;
	if (tried)
		return;
	tried = 1;
	const char *name = getenv("UAE4ALL_EXTROM");
	if (!name || !*name)
		return;
	FILE *f = fopen(name, "rb");
	if (!f) {
		fprintf(stderr, "cannot open extended ROM %s\n", name);
		return;
	}
	ext_rom = (uae_u8 *)calloc(1, 0x80000);
	size_t n = fread(ext_rom, 1, 0x80000, f);
	fclose(f);
	if (n == 0x40000)
		memcpy(ext_rom + 0x40000, ext_rom, 0x40000);
	for (unsigned i = 0; i < 0x80000; i += 2) {
		uae_u8 t = ext_rom[i];
		ext_rom[i] = ext_rom[i + 1];
		ext_rom[i + 1] = t;
	}
	fprintf(stderr, "extended ROM %s (%u KB) at $E00000\n", name, (unsigned)(n >> 10));
}

static void set_zone_1(unsigned bnr, addrbank *banco, unsigned realstart);
static void set_zone(unsigned bnr, addrbank *banco, unsigned realstart)
{
	set_zone_1(bnr, banco, realstart);
#ifdef GLUE_INLINE_MEM
	musashi_mbase[bnr] = mbank[bnr].base;
	if (bnr == 0)
		musashi_mbase[256] = mbank[0].base ? mbank[0].base - 0x1000000u : 0;
#endif
}

static void set_zone_1(unsigned bnr, addrbank *banco, unsigned realstart)
{
	if (ext_rom && bnr >= 0xE0 && bnr <= 0xE7) {
		mbank[bnr].base = (uintptr_t)ext_rom - (0xE0u << 16);
		mbank[bnr].ab = banco;
		return;
	}
	if (banco->baseaddr) {
		/* host = baseaddr + (bnr - realstart) * 64K + (addr - bnr * 64K) */
		mbank[bnr].base = (uintptr_t)banco->baseaddr
			+ (((uintptr_t)(bnr - realstart)) << 16)
			- (((uintptr_t)bnr) << 16);
	} else
		mbank[bnr].base = 0;
	mbank[bnr].ab = banco;
}

void init_memmaps(addrbank *banco)
{
	musashi_dar = musashi_bridge_dar();
	load_ext_rom();
	for (unsigned i = 0; i < 256; i++)
		set_zone(i, banco, i);
	musashi_bridge_refresh_pc();
}

void map_zone(unsigned addr, addrbank *banco, unsigned realstart)
{
	if (addr > 255)
		return;
	set_zone(addr, banco, realstart);
	musashi_bridge_refresh_pc();
}

/* ---- FAME API subset used by uae4all ----------------------------------- */

unsigned m68k_get_pc(void)
{
	return musashi_bridge_get_pc();
}

int m68k_get_register(m68k_register reg)
{
	if (reg <= M68K_REG_A7)
		return (int)musashi_dar[reg];
	switch (reg) {
	case M68K_REG_ASP: return (int)musashi_bridge_get_asp();
	case M68K_REG_PC:  return (int)musashi_bridge_get_pc();
	case M68K_REG_SR:  return (int)musashi_bridge_get_sr();
	default:           return 0;
	}
}

int m68k_set_register(m68k_register reg, unsigned value)
{
	if (reg <= M68K_REG_A7) {
		musashi_dar[reg] = value;
		return M68K_OK;
	}
	switch (reg) {
	case M68K_REG_ASP: musashi_bridge_set_asp(value); break;
	case M68K_REG_PC:  musashi_bridge_set_pc(value); break;
	case M68K_REG_SR:  musashi_bridge_set_sr(value); break;
	default: break;
	}
	return M68K_OK;
}

int m68k_fetch(unsigned address, unsigned memory_space)
{
	return (int)mem_read16(address);
}

void m68k_release_timeslice(void)
{
	if (musashi_executing)
		musashi_bridge_end_timeslice();
}

void m68k_stop_emulating(void)
{
	if (musashi_executing)
		musashi_bridge_end_timeslice();
}

/*
 * custom.cpp SET_INTERRUPT writes the pending levels as a bit mask
 * (bit n = level n) into M68KCONTEXT.interrupts[0].  Musashi takes a level.
 * Like FAME's IO_CYCLE = 24, shorten the running timeslice so an unmasked
 * interrupt is taken soon (Musashi samples the IPL at m68k_execute entry and
 * on SR changes).
 */
void musashi_set_irq_mask(unsigned mask)
{
	unsigned level = 0;
	for (int l = 7; l > 0; l--)
		if (mask & (1u << l)) { level = l; break; }
	musashi_bridge_set_irq(level);
	if (level && musashi_executing && level > ((musashi_bridge_get_sr() >> 8) & 7)) {
		int rem = musashi_bridge_remaining();
		if (rem > 24)
			musashi_bridge_modify_timeslice(24 - rem);
	}
}

int m68k_raise_irq(int level, int vector)
{
	m68kcontext.interrupts[0] = m68kcontext.interrupts[0] | (1u << level);
	return M68K_OK;
}

int m68k_lower_irq(int level)
{
	m68kcontext.interrupts[0] = m68kcontext.interrupts[0] & ~(1u << level);
	return M68K_OK;
}

/* ---- Musashi callbacks (see m68kconf_uae4all.h) ------------------------ */

extern "C" void musashi_uae4all_reset_instr(void)
{
	/*
	 * Same as FAME in uae4all (reset_handler = NULL): the RESET instruction
	 * does not touch the chipset.  Calling customreset() here, as UAE's own
	 * core does, sets currcycle = 0 without rebuilding the event table, so
	 * the next hsync lands ~45M cycles away and the machine stalls.
	 */
}

extern "C" int musashi_uae4all_illegal(int opcode)
{
	/* Musashi has already advanced the PC past the opcode word. */
	unsigned pc = musashi_bridge_get_pc() - 2;

	if (cloanto_rom && (opcode & 0xF100) == 0x7100) {
		_68k_dreg((opcode >> 9) & 7) = (uae_s8)(opcode & 0xFF);
		return 1;
	}
	if (!musashi_cpu020 && opcode == 0x4E7B && get_long(0x10) == 0
	    && (pc & 0xF80000) == 0xF80000) {
		write_log("Your Kickstart requires a 68020 CPU (run with UAE4ALL_CPU=020). Giving up.\n");
		fprintf(stderr, "Kickstart needs a 68020: set UAE4ALL_CPU=020\n");
		set_special(SPCFLAG_BRK);
		quit_program = 1;
		m68k_stop_emulating();
		return 1;
	}
	return 0;   /* real illegal instruction: Musashi takes vector 4 */
}

/* ---- main loop (mirrors fame/m68k_intrf.cpp) ---------------------------- */

static int do_specialties(int cycles)
{
	if (mispcflags & SPCFLAG_COPPER)
		do_copper();

	while ((mispcflags & SPCFLAG_BLTNASTY) && cycles > 0) {
		int c = blitnasty();
		if (!c) {
			cycles -= 2 * CYCLE_UNIT;
			if (cycles < CYCLE_UNIT)
				cycles = 0;
			c = 1;
		}
		do_cycles(c * CYCLE_UNIT);
		if (mispcflags & SPCFLAG_COPPER)
			do_copper();
	}

	if (mispcflags & SPCFLAG_BRK) {
		unset_special(SPCFLAG_BRK);
		return 1;
	}
	return 0;
}

static void uae4all_reset(void)
{
	musashi_bridge_reset();
	m68kcontext.interrupts[0] = 0;
	m68kcontext.execinfo = 0;
	mispcflags = 0;
	_68k_areg(7) = get_long(0x00f80000);
	_68k_setpc(get_long(0x00f80004));
	_68k_sreg = 0x2700;
	mispcflags = 0;
}

static void m68k_run(void)
{
	unsigned cycles;
	Uint32 last_frame = uae4all_numframes;
	const char *dbg = getenv("UAE4ALL_DEBUG_PC");
	unsigned debug_pc = dbg ? (unsigned)atoi(dbg) : 0;
	const int debug_slice = getenv("UAE4ALL_DEBUG_SLICE") != NULL;

	for (;;) {
		int slice = (int)((nextevent - currcycle) >> timeslice_shift);
		if (debug_slice && (slice > 20000 || slice < 0))
			fprintf(stderr, "slice=%d next=%lu curr=%lu\n", slice, nextevent, currcycle);
		musashi_executing = 1;
		int used = musashi_bridge_execute(slice);
		musashi_executing = 0;
		m68kcontext.cycles_counter += used;

		cycles = ((unsigned)(((unsigned long long)(unsigned)used * cycles_factor_q16) >> 16)) << 8;

		/* NO_SHORT_EVENTS + PROTECT_INFINITE, as in the FAME version */
		unsigned cuentalo = 0;
		do {
			do_cycles(cycles);
			if (mispcflags)
				if (do_specialties(cycles))
					return;
			cycles = 2048;
			cuentalo++;
			if (cuentalo > 1024) {
				quit_program = 2;
				return;
			}
		} while ((nextevent - currcycle) <= 2048);

		if (uae4all_numframes != last_frame) {
			last_frame = uae4all_numframes;
			if (debug_pc && (last_frame % debug_pc) == 0)
				fprintf(stderr, "frame %u PC=%06X SR=%04X A7=%06X irq=%02X D7=%08X A5=%08X\n", last_frame,
					musashi_bridge_get_pc(), musashi_bridge_get_sr(), _68k_areg(7),
					(unsigned)m68kcontext.interrupts[0], _68k_dreg(7), _68k_areg(5));
			glue_frame_hook();
		}
	}
}

void m68k_go(int may_quit)
{
	gui_purge_events();
	if (in_m68k_go || !may_quit)
		return;

	in_m68k_go++;
	quit_program = 2;
	for (;;) {
		if (quit_program > 0) {
			if (quit_program == 1)
				break;
			quit_program = 0;
			if (savestate_state == STATE_RESTORE) {
				restore_state(savestate_filename);
				mispcflags = 0;
			}
			reset_all_systems();
			customreset();
			handle_active_events();
			if (mispcflags)
				do_specialties(0);
		}

		if (!savestate_state)
			uae4all_reset();
		savestate_restore_finish();
		m68k_run();
	}
	in_m68k_go--;
}

void init_m68k(void)
{
	const char *cpu = getenv("UAE4ALL_CPU");
	musashi_cpu020 = cpu && strstr(cpu, "20") != NULL;
	musashi_dar = musashi_bridge_dar();
	musashi_bridge_init(musashi_cpu020);
	fprintf(stderr, "uae4all: Musashi core, CPU %s\n", musashi_cpu020 ? "68EC020" : "68000");
}

void check_prefs_changed_cpu(void)
{
	int i;
	switch (m68k_speed) {
	case 6:
		timeslice_shift = 9;
		cycles_factor = 1.86;
		cycles_factor_q16 = (unsigned)(cycles_factor * 65536.0);
		for (i = 0; i < 4; i++) next_vpos[i] = 4;
		next_vpos[4] = 5;
		for (i = 5; i < 20; i++) next_vpos[i] = 20;
		for (i = 20; i < 280; i++) next_vpos[i] = i + 1;
		for (i = 280; i < 306; i++) next_vpos[i] = 306;
		for (i = 306; i < 311; i++) next_vpos[i] = i + 1;
		for (i = 311; i < 512; i++) next_vpos[i] = 510;
		break;
	case 5:
	case 4:
		timeslice_shift = (m68k_speed == 5) ? 6 : 7;
		cycles_factor = (4.0 / 3.0);
		cycles_factor_q16 = (unsigned)(cycles_factor * 65536.0);
		for (i = 0; i < 4; i++) next_vpos[i] = 4;
		next_vpos[4] = 5;
		for (i = 5; i < 40; i++) next_vpos[i] = 40;
		for (i = 40; i < 280; i++) next_vpos[i] = i + 1;
		for (i = 280; i < 312; i++) next_vpos[i] = 510;
		break;
	case 3:
	case 2:
		timeslice_shift = (m68k_speed == 3) ? 7 : 8;
		cycles_factor = (7.0 / 6.0);
		cycles_factor_q16 = (unsigned)(cycles_factor * 65536.0);
		for (i = 0; i < 4; i++) next_vpos[i] = 4;
		next_vpos[4] = 5;
		for (i = 5; i < 20; i++) next_vpos[i] = 20;
		for (i = 20; i < 280; i++) next_vpos[i] = i + 1;
		for (i = 280; i < 306; i++) next_vpos[i] = 306;
		for (i = 306; i < 311; i++) next_vpos[i] = i + 1;
		for (i = 311; i < 512; i++) next_vpos[i] = 510;
		break;
	case 1:
		timeslice_shift = 7;
		cycles_factor = 1.0;
		cycles_factor_q16 = (unsigned)(cycles_factor * 65536.0);
		for (i = 0; i < 512; i++) next_vpos[i] = i + 1;
		break;
	default:
		timeslice_shift = 8;
		cycles_factor = 1.0;
		cycles_factor_q16 = (unsigned)(cycles_factor * 65536.0);
		for (i = 0; i < 512; i++) next_vpos[i] = i + 1;
	}
	next_vpos[511] = 0;
}

/* ---- CPU save/restore (same chunk layout as the FAME version) ---------- */

#define CPUMODE_HALT 1

uae_u8 *restore_cpu(uae_u8 *src)
{
	int i, model, flags;
	uae_u32 l;

	model = restore_u32();
	flags = restore_u32();
	for (i = 0; i < 8; i++)
		_68k_dreg(i) = restore_u32();
	for (i = 0; i < 8; i++)
		_68k_areg(i) = restore_u32();
	_68k_setpc(restore_u32());
	restore_u32();                  /* prefetch */
	uae_u32 asp = restore_u32();
	restore_u32();                  /* isp */
	_68k_sreg = restore_u16();      /* sets S, may swap A7 */
	_68k_mspreg = asp;
	l = restore_u32();
	mispcflags = (l & CPUMODE_HALT) ? SPCFLAG_STOP : 0;
	write_log("CPU %d%s%03d, PC=%08.8X\n",
		  model / 1000, flags & 1 ? "EC" : "", model % 1000, _68k_getpc());
	return src;
}

uae_u8 *save_cpu(int *len)
{
	uae_u8 *dstbak, *dst;
	int i;

	dstbak = dst = (uae_u8 *)malloc(4 + 4 + 15 * 4 + 4 + 4 + 4 + 4 + 2 + 4 + 4 + 4 + 4 + 4 + 4 + 4);
	save_u32(68000);
	save_u32(1);
	for (i = 0; i < 8; i++)
		save_u32(_68k_dreg(i));
	for (i = 0; i < 8; i++)
		save_u32(_68k_areg(i));
	save_u32(_68k_getpc());
	save_u32(0);
	save_u32(_68k_mspreg);
	save_u32(_68k_areg(7));
	save_u16(_68k_sreg);
	save_u32(musashi_bridge_stopped() ? CPUMODE_HALT : 0);
	*len = dst - dstbak;
	return dstbak;
}
