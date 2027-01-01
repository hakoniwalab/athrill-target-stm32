#include "state_hash.h"

#include <stdio.h>
#include "arm_m_dwt.h"
#include "arm_m_scs_device.h"
#include "arm_common/arm_m_exception.h"
#include "cpu_config_ops.h"
#include "mpu.h"
#include "sha256.h"

#define CORE_STATE_BYTES (4U * ARM_M_EXC_NUM + 512U)

static uint8 *append_u32(uint8 *out, uint32 value)
{
	*out++ = (uint8)value;
	*out++ = (uint8)(value >> 8U);
	*out++ = (uint8)(value >> 16U);
	*out++ = (uint8)(value >> 24U);
	return out;
}

static uint8 *encode_core(uint8 *out, const TargetCoreType *core, Stm32DeviceState *device, uint64 clock)
{
	ArmMStateType m = core->m;
	ArmMSysTickType systick = core->systick;
	uint32 demcr = 0U;
	uint32 dwt_ctrl = 0U;
	uint32 dwt_cyccnt = 0U;
	uint32 i;

	/* The STM32 maps SysTick, CoreDebug and DWT to core 0. */
	if (core->core_id == 0U) {
		demcr = arm_m_scs_snapshot(device, clock, &m, &systick);
		arm_m_dwt_snapshot(device, clock, &dwt_ctrl, &dwt_cyccnt);
	}

	/* R13 is represented by both SP banks. R15 uses the architectural PC. */
	for (i = 0U; i < CPU_REG_SP; i++) {
		out = append_u32(out, core->reg.r[i]);
	}
	for (i = 0U; i < 32U; i++) {
		out = append_u32(out, core->reg.s[i]);
	}
	const uint32 words[] = {
		core->reg.r[CPU_REG_LR], core->reg.pc,
		ArmMSPMain(core), ArmMSPProcess(core), ArmMXPSR(core),
		m.primask, m.basepri, m.faultmask, m.control, core->reg.fpscr,
		m.handler_mode != 0, m.event != 0, m.lockup != 0,
		core->is_halt != 0, core->wfe != 0, core->reset_pending != 0,
		core->exclusive_valid != 0, core->exclusive_valid ? core->exclusive_address : 0U,
		m.num_irq, m.priority_bits, m.have_fp != 0,
		m.vtor, m.aircr_prigroup, m.ccr, m.scr, m.cfsr, m.hfsr, m.bfar, m.cpacr,
		m.fpccr, m.fpcar, m.fpdscr,
		core->scs.cpuid, core->scs.ccr_writable, core->scs.reset_requested != 0,
		systick.csr, systick.rvr, systick.cvr, systick.calib,
		demcr, dwt_ctrl, dwt_cyccnt,
	};
	_Static_assert((CPU_REG_SP + 32U) * 4U + sizeof(words) + 16U + 8U * ARM_M_MPU_MAX_REGIONS + 4U * ARM_M_EXC_NUM <= CORE_STATE_BYTES,
		"core state exceeds the serialization buffer");
	for (i = 0U; i < sizeof(words) / sizeof(words[0]); i++) {
		out = append_u32(out, words[i]);
	}
	/* Keep the original hash for the reset configuration. */
	uint32 changed = m.mmfar | m.mpu_ctrl | m.mpu_rnr | (m.mpu_regions ^ 8U);
	for (i = 0U; i < m.mpu_regions; i++) {
		changed |= m.mpu_rbar[i] | m.mpu_rasr[i];
	}
	if (changed) {
		out = append_u32(out, m.mmfar);
		out = append_u32(out, m.mpu_ctrl);
		out = append_u32(out, m.mpu_rnr);
		out = append_u32(out, m.mpu_regions);
		for (i = 0U; i < m.mpu_regions; i++) {
			out = append_u32(out, m.mpu_rbar[i]);
			out = append_u32(out, m.mpu_rasr[i]);
		}
	}
	for (i = 0U; i < ARM_M_EXC_NUM; i++) {
		*out++ = m.active[i];
		*out++ = m.pending[i];
		*out++ = m.enabled[i];
		*out++ = m.priority[i];
	}
	return out;
}

static void sha256_hex(const void *data, size_t size, char hex[65])
{
	static const char digits[] = "0123456789abcdef";
	uint8 digest[32];
	size_t i;

	athrill_sha256(data, size, digest);
	for (i = 0U; i < sizeof(digest); i++) {
		hex[2U * i] = digits[digest[i] >> 4U];
		hex[2U * i + 1U] = digits[digest[i] & 0xFU];
	}
	hex[64] = '\0';
}

static void print_memory_hashes(const MpuAddressRegionType *regions, uint32 count, FILE *stream)
{
	uint32 i;

	for (i = 0U; i < count; i++) {
		const MpuAddressRegionType *region = &regions[i];
		char hex[65];

		if (((region->type != READONLY_MEMORY) && (region->type != GLOBAL_MEMORY))
			|| (region->data == NULL)) {
			continue;
		}
		sha256_hex(region->data, region->size, hex);
		fprintf(stream, "STATE memory start=0x%" ATHRILL_ADDR_HEX_FORMAT
			" size=0x%" ATHRILL_ADDR_HEX_FORMAT " sha256=%s\n", region->start, region->size, hex);
	}
}

void stm32_print_state_hash(uint64 clock, FILE *stream)
{
	uint8 registers[CPU_CONFIG_CORE_NUM * CORE_STATE_BYTES];
	uint8 *end = registers;
	char hex[65];
	CoreIdType id;

	CpuType *cpu = &virtual_cpu;
	for (id = 0; id < cpu_config_get_core_id_num(); id++) {
		end = encode_core(end, &cpu->cores[id].core, &cpu->target_state.device, clock);
	}
	sha256_hex(registers, (size_t)(end - registers), hex);
	fprintf(stream, "STATE clock=%llu registers=%s\n", (unsigned long long)clock, hex);
	/* The MPU walks the dynamic map first, then the target's fixed map. */
	print_memory_hashes(mpu_address_map.dynamic_map, mpu_address_map.dynamic_map_num, stream);
	print_memory_hashes(mpu_address_map.map, MPU_CONFIG_REGION_NUM, stream);
}
