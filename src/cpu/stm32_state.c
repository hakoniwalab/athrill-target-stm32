#include "stm32_state.h"
#include "arm_common/arm_m_exception.h"

static uint32 registers(CpuRegisterType *reg, const AthrillStateIo *io)
{
	for (uint32 i = 0; i < CPU_REG_PC; i++) {
		ATHRILL_STATE_U32(io, reg, r[i], UINT32_MAX);
	}
	uint32 pc = ATHRILL_STATE_U32(io, reg, pc, UINT32_MAX);
	ATHRILL_STATE_U32(io, reg, apsr, UINT32_MAX);
	ATHRILL_STATE_U32(io, reg, itstate, 255U);
	for (uint32 i = 0; i < 32; i++) {
		ATHRILL_STATE_U32(io, reg, s[i], UINT32_MAX);
	}
	ATHRILL_STATE_U32(io, reg, fpscr, UINT32_MAX);
	return pc;
}

static void exceptions(ArmMStateType *m, const AthrillStateIo *io)
{
	ATHRILL_STATE_BOOL(io, m, handler_mode);
	ATHRILL_STATE_U32(io, m, sp_other, UINT32_MAX);
	ATHRILL_STATE_U32(io, m, control, UINT32_MAX);
	ATHRILL_STATE_U32(io, m, primask, UINT32_MAX);
	ATHRILL_STATE_U32(io, m, faultmask, UINT32_MAX);
	ATHRILL_STATE_U32(io, m, basepri, UINT32_MAX);
	ATHRILL_STATE_U32(io, m, ipsr, ARM_M_EXC_NUM - 1U);
	ATHRILL_STATE_BOOL(io, m, epsr_t);
	ATHRILL_STATE_BOOL(io, m, event);
	ATHRILL_STATE_BOOL(io, m, lockup);
	ATHRILL_STATE_BOOL(io, m, pending_check);
	/*
	 * MSR and CPS leave this flag to the next instruction in the interpreter, but native code settles it at once.
	 * Save what the next instruction makes of it, so that both give the same file.
	 */
	int priority_check = m->priority_check;
	if (priority_check && !m->pending_check &&
	    (m->pending_group == ARM_M_NO_PENDING || m->pending_group >= ArmMExecutionPriority(m))) {
		priority_check = FALSE;
	}
	priority_check = (int)io->value(io->context, "priority_check", ATHRILL_STATE_TYPE_BOOL, &priority_check, 1U);
	if (io->mode == ATHRILL_STATE_LOAD) {
		m->priority_check = priority_check;
	}
	ATHRILL_STATE_S32(io, m, pending_group);
	for (uint32 i = 0; i < ARM_M_EXC_IRQ0 + m->num_irq; i++) {
		ATHRILL_STATE_U8(io, m, active[i], UINT8_MAX);
		ATHRILL_STATE_U8(io, m, pending[i], UINT8_MAX);
		ATHRILL_STATE_U8(io, m, enabled[i], UINT8_MAX);
		ATHRILL_STATE_U8(io, m, priority[i], UINT8_MAX);
	}
	ATHRILL_STATE_U32(io, m, vtor, UINT32_MAX);
	/* 2U << aircr_prigroup must be a nonzero divisor. */
	ATHRILL_STATE_U32(io, m, aircr_prigroup, 30U);
	ATHRILL_STATE_U32(io, m, ccr, UINT32_MAX);
	ATHRILL_STATE_U32(io, m, scr, UINT32_MAX);
	ATHRILL_STATE_U32(io, m, cfsr, UINT32_MAX);
	ATHRILL_STATE_U32(io, m, hfsr, UINT32_MAX);
	ATHRILL_STATE_U32(io, m, bfar, UINT32_MAX);
	ATHRILL_STATE_U32(io, m, cpacr, UINT32_MAX);
	ATHRILL_STATE_U32(io, m, fpccr, UINT32_MAX);
	ATHRILL_STATE_U32(io, m, fpcar, UINT32_MAX);
	ATHRILL_STATE_U32(io, m, fpdscr, UINT32_MAX);
	ATHRILL_STATE_U32(io, m, mmfar, UINT32_MAX);
	ATHRILL_STATE_U32(io, m, mpu_ctrl, 7U);
	ATHRILL_STATE_U32(io, m, mpu_rnr, 255U);
	for (uint32 i = 0; i < m->mpu_regions; i++) {
		ATHRILL_STATE_U32(io, m, mpu_rbar[i], UINT32_MAX);
		ATHRILL_STATE_U32(io, m, mpu_rasr[i], ARM_M_MPU_RASR_MASK);
	}
}

void stm32_core_state(TargetCoreType *core, Stm32DeviceState *device, const AthrillStateIo *io)
{
	uint32 pc = registers(&core->reg, io);
	ATHRILL_STATE_BOOL(io, core, is_halt);
	if (!ATHRILL_STATE_BOOL(io, core, reset_pending) && pc == UINT32_MAX) {
		io->refuse(io->context, "PC matches an empty decode slot");
	}
	ATHRILL_STATE_BOOL(io, core, access_fault);
	ATHRILL_STATE_BOOL(io, core, exclusive_valid);
	ATHRILL_STATE_U32(io, core, exclusive_address, UINT32_MAX);
	ATHRILL_STATE_BOOL(io, core, wfe);
	ATHRILL_STATE_U64(io, core, internal_cycle);
	exceptions(&core->m, io);
	ArmMScsConfigType *scs = &core->scs;
	ArmMSysTickType *systick = &core->systick;
	ATHRILL_STATE_BOOL(io, scs, reset_requested);
	ATHRILL_STATE_U32(io, systick, csr, UINT32_MAX);
	ATHRILL_STATE_U32(io, systick, rvr, UINT32_MAX);
	ATHRILL_STATE_U32(io, systick, cvr, UINT32_MAX);
	ATHRILL_STATE_U32(io, systick, calib, UINT32_MAX);
	ATHRILL_STATE_U64(io, device, systick_last_clock);
	ATHRILL_STATE_U64(io, device, systick_remainder);
	ATHRILL_STATE_U32(io, device, demcr, UINT32_MAX);
	ATHRILL_STATE_U32(io, device, dwt_control, UINT32_MAX);
	ATHRILL_STATE_U32(io, device, dwt_cycle_count, UINT32_MAX);
	ATHRILL_STATE_U64(io, device, dwt_last_clock);
	ATHRILL_STATE_BOOL(io, device, system_reset_requested);
}
