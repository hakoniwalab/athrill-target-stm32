#include "athrill_idle_spin_halt.h"
#include "cpu.h"
#include "thumb_exec.h"
#include "arm_common/arm_m_exception.h"

static std_bool arm_halt_ready(CoreIdType core_id)
{
	return stm32_halt_ready(&virtual_cpu.cores[core_id].core);
}

static std_bool arm_is_branch_to_self(CoreIdType core_id, AthrillAddrType pc)
{
	return thumb_is_branch_to_self(&virtual_cpu.cores[core_id].core, pc);
}

static const AthrillIdleSpinHaltTargetOps arm_idle_spin_halt_ops = {
	.name = "Armv7-M",
	/* NuttX's idle function, the default before the core owned the idle halt. */
	.default_idle_function = "up_idle",
	.is_branch_to_self = arm_is_branch_to_self,
	.halt_ready = arm_halt_ready,
};

void stm32_idle_spin_halt_init(void)
{
	athrill_idle_spin_halt_register_target(&arm_idle_spin_halt_ops);
}
