import re


def config_text(dtb, jit):
    return (
        "DEVICE_CPU_FREQ 216\nDEBUG_FUNC_ENABLE_SKIP_CLOCK 0\n"
        "DEVICE_CONFIG_STATE_HASH 1\nDEVICE_CONFIG_CONSOLE_STDIN 0\n"
        f"DEVICE_CONFIG_DEVICE_TREE {dtb.resolve()}\n"
        f"DEVICE_CONFIG_STM32_JIT {jit}\n"
    )


def state_lines(diagnostics):
    return re.findall(rb"^(?:SAMPLES?|FINAL|STATE) [^\n]*\n", diagnostics, re.M)
