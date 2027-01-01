/*
 * The memory windows (see memory_window.h).
 */
#include "memory_window.h"
#include "mpu.h"
#include "arm_common/arm_m_exception.h"

static std_bool window_holds(const MemoryWindowType *w, uint32 addr, uint32 size)
{
	return ((addr - w->start) < w->size) && ((w->size - (addr - w->start)) >= size);
}

/* The plain memory region holding [addr, addr + size) into *found; FALSE: none. */
static std_bool find_region(const MpuAddressMapType *map, uint32 addr, uint32 size, MemoryWindowType *found)
{
	uint32 i;

	for (i = 0U; i < map->dynamic_map_num; i++) {
		const MpuAddressRegionType *r = &map->dynamic_map[i];

		/* plain memory, without address aliasing */
		if ((r->ops != &default_memory_operation) || (r->data == NULL)
			|| (r->mask != MPU_ADDRESS_REGION_MASK_ALL)) {
			continue;
		}
		found->start = (uint32)r->start;
		found->size = (uint32)r->size;
		found->data = r->data;
		found->writable = (r->type != READONLY_MEMORY);
		if (window_holds(found, addr, size)) {
			return TRUE;
		}
	}
	return FALSE;
}

/* Only readable data and executable code get a window. Keep ROM read-only. */
static std_bool clip(const TargetCoreType *core, MemoryWindowType *w, uint32 addr, uint32 access)
{
	const ArmMStateType *m = &core->m;
	uint64 end = (uint64)w->start + w->size;
	ArmMMPURange range;

	if (!(m->mpu_ctrl & ARM_M_MPU_ENABLE)) {
		return TRUE;
	}
	range = ArmMMPUWindow(m, addr, ArmMPrivileged(m));
	if (!(range.rights & access)) {
		return FALSE;
	}
	if (range.start > w->start) {
		w->data += range.start - w->start;
		w->start = (uint32)range.start;
	}
	if (range.end < end) {
		end = range.end;
	}
	w->size = (uint32)(end - w->start);
	if (access == ARM_M_MPU_READ && !(range.rights & ARM_M_MPU_WRITE)) {
		w->writable = FALSE;
	}
	return TRUE;
}

std_bool memory_window_region(const TargetCoreType *core, uint32 addr, MemoryWindowType *region)
{
	return find_region(core->context.mpu, addr, 1U, region) &&
		clip(core, region, addr, ARM_M_MPU_READ);
}

uint32 memory_window_regions(const TargetCoreType *core, MemoryWindowType *regions, uint32 max)
{
	const MpuAddressMapType *map = core->context.mpu;
	uint32 i;
	uint32 n = 0U;

	for (i = 0U; (i < map->dynamic_map_num) && (n < max); i++) {
		const MpuAddressRegionType *r = &map->dynamic_map[i];

		/* plain memory, without address aliasing (as find_region) */
		if ((r->ops != &default_memory_operation) || (r->data == NULL)
			|| (r->mask != MPU_ADDRESS_REGION_MASK_ALL)) {
			continue;
		}
		uint64 next = r->start;
		uint64 end = next + r->size;
		while (next < end && n < max) {
			MemoryWindowType *w = &regions[n];

			w->start = (uint32)next;
			w->size = (uint32)(end - next);
			w->data = r->data + (next - r->start);
			w->writable = (r->type != READONLY_MEMORY);
			if (clip(core, w, w->start, ARM_M_MPU_READ)) {
				next += w->size;
				n++;
			}
			else {
				ArmMMPURange range = ArmMMPUWindow(&core->m, w->start, ArmMPrivileged(&core->m));
				next = range.end;
			}
		}
	}
	return n;
}

uint8 *memory_window_lookup(TargetCoreType *core, uint32 addr, uint32 size)
{
	MemoryWindowType found;
	MemoryWindowType *memory_windows = core->context.memory_windows;

	if (window_holds(&memory_windows[1], addr, size)) {
		found = memory_windows[1];
	}
	else if (!find_region(core->context.mpu, addr, size, &found) ||
		!clip(core, &found, addr, ARM_M_MPU_READ) || !window_holds(&found, addr, size)) {
		return NULL;
	}
	memory_windows[1] = memory_windows[0];
	memory_windows[0] = found;
	return &found.data[addr - found.start];
}

uint8 *memory_window_code_lookup(TargetCoreType *core, uint32 addr, uint32 size)
{
	MemoryWindowType found;

	if (!find_region(core->context.mpu, addr, size, &found) ||
		!clip(core, &found, addr, ARM_M_MPU_EXEC) || !window_holds(&found, addr, size)) {
		return NULL;
	}
	core->context.memory_code_window = found;
	return &found.data[addr - found.start];
}
