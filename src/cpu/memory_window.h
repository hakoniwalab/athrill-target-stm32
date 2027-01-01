/*
 * Direct access to plain memory (the ROM and RAM regions of memory.txt) for
 * the hot paths: instruction fetch and data loads and stores. Instruction
 * fetch remembers its own region (the code window), data accesses the last
 * two they used (data in RAM, constants in flash), so neither evicts the
 * other's; an access inside one goes to the host memory without the bus and
 * the bus map search. Device registers and anything else take the bus
 * as before.
 */
#ifndef ATHRILL_STM32_MEMORY_WINDOW_H
#define ATHRILL_STM32_MEMORY_WINDOW_H

#include "target_cpu.h"
#include "arm_common/arm_m_mpu.h"

static inline void memory_window_invalidate(TargetCoreType *core)
{
	core->context.memory_windows[0].size = 0U;
	core->context.memory_windows[1].size = 0U;
	core->context.memory_code_window.size = 0U;
	core->context.mpu_generation++;
}

/* The memory region holding [addr, addr + size) in a window, or NULL; it becomes window 0. */
uint8 *memory_window_lookup(TargetCoreType *core, uint32 addr, uint32 size);
/* The plain memory region holding addr into *region, the windows unchanged; FALSE: none. */
std_bool memory_window_region(const TargetCoreType *core, uint32 addr, MemoryWindowType *region);
/* All plain memory regions, in the bus's order, at most max into regions; returns how many. */
uint32 memory_window_regions(const TargetCoreType *core, MemoryWindowType *regions, uint32 max);
/* The same for instruction fetch: the region becomes the code window. */
uint8 *memory_window_code_lookup(TargetCoreType *core, uint32 addr, uint32 size);

/* The host address of instruction bytes [addr, addr + size) if they are plain memory, or NULL. */
static inline uint8 *memory_window_code_pointer(TargetCoreType *core, uint32 addr, uint32 size)
{
	const MemoryWindowType *w = &core->context.memory_code_window;

	if (((addr - w->start) < w->size) && ((w->size - (addr - w->start)) >= size)) {
		return &w->data[addr - w->start];
	}
	return memory_window_code_lookup(core, addr, size);
}

/* The host address of [addr, addr + size) if it is plain memory, or NULL. */
static inline uint8 *memory_window_pointer(TargetCoreType *core, uint32 addr, uint32 size)
{
	const MemoryWindowType *w = &core->context.memory_windows[0];

	if (((addr - w->start) < w->size) && ((w->size - (addr - w->start)) >= size)) {
		return &w->data[addr - w->start];
	}
	return memory_window_lookup(core, addr, size);
}

/* The same for a write: NULL also for ROM (the bus then refuses the write). */
static inline uint8 *memory_window_write_pointer(TargetCoreType *core, uint32 addr, uint32 size)
{
	const MemoryWindowType *w = &core->context.memory_windows[0];

	if (w->writable && ((addr - w->start) < w->size) && ((w->size - (addr - w->start)) >= size)) {
		return &w->data[addr - w->start];
	}
	if (memory_window_lookup(core, addr, size) == NULL) {
		return NULL;
	}
	return w->writable ? &w->data[addr - w->start] : NULL;
}

/* Whether the code window (the last memory_window_code_pointer) is ROM: its instructions cannot change. */
static inline std_bool memory_window_code_is_rom(const TargetCoreType *core)
{
	return !core->context.memory_code_window.writable;
}

#endif /* ATHRILL_STM32_MEMORY_WINDOW_H */
