# STM32 target configuration

This page covers parameters read by the Athrill STM32 target. Command-line options, the memory configuration, the
device-configuration grammar, and common parameters such as clock skipping and host functions are in the
[Athrill core configuration reference](https://github.com/toppers/athrill/blob/master/docs/configuration.md).

Each machine has one Cortex-M7 core. Choose a board with `DEVICE_CONFIG_DEVICE_TREE`, for example an STM32F765
Pixhawk 4 or an STM32H743 Pixhawk 6C. For PX4 on Pixhawk 4, set `DEVICE_CPU_FREQ 216` and
`DEVICE_CONFIG_STM32_BOOT_ADDR 0x08008000`. Paths are relative to the process working directory.

## Devicetree-built devices

Use `DEVICE_CONFIG_DEVICE_TREE path/to/board.dtb` to select the board from athrill-device
(`boards/<board>/*.dtb`). Without a DTB, Athrill runs the CPU and its controllers without board devices.

Optional model plugins are explicit, zero-based mappings,
`DEVICE_CONFIG_DEVICE_PLUGIN_<n>` with `n` from 0. Enumeration stops
at the first absent index, and a plugin cannot override a built-in compatible:

```text
DEVICE_CONFIG_DEVICE_PLUGIN_0 hakoniwa%2Csensor-device=/opt/athrill/libhako_sensor_device.so
```

`%2C` represents the compatible's comma because the unchanged Athrill
configuration tokenizer treats a literal comma as a field separator.

Host-only values such as the F-RAM and SD image paths remain in
`device_config.txt`. At startup they are logged on `DEVICE_TREE_HOST` lines
with the exact DTB SHA-256.

## Common core parameter used by the target

| Key | STM32 behavior | Default and dependency | Example line |
| --- | --- | --- | --- |
| `DEVICE_CPU_FREQ` | MHz used by STM32 peripheral timing, the SDMMC clock, sensor timing, and PWM conversion, as well as by the core. Use a positive decimal value. | The core defaults to 100 MHz. Board initialization warns if the setting is missing. Set the firmware frequency explicitly. | `DEVICE_CPU_FREQ 216` |

Other common keys frequently used here are `DEBUG_FUNC_ENABLE_SKIP_CLOCK`, `DEVICE_CONFIG_IDLE_FUNCTION`,
`DEVICE_CONFIG_SPIN_HALT`, `DISABLE_SYMBOL_UNDERSCORE`, and the host-function keys. STM32 defaults the core idle
function to `up_idle`; `DEVICE_CONFIG_IDLE_FUNCTION none` disables that optimization. Its branch-to-self detector
supports the generic spin-halt key. See the core page for values, dependencies, and examples.

## Boot and CPU execution

| Key | Meaning and accepted values | Default and dependency | Example line |
| --- | --- | --- | --- |
| `DEVICE_CONFIG_STM32_BOOT_ADDR` | Address of the vector table. Hexadecimal is preferred; decimal is also accepted. On the first clock after load, word 0 becomes MSP and word 1 becomes PC (bit 0 cleared), and VTOR is set to this address. | `0x08000000`. The memory map must cover both words. For an application linked after a bootloader, use its application vector address. | `DEVICE_CONFIG_STM32_BOOT_ADDR 0x08008000` |
| `DEVICE_CONFIG_ARM_EXEC_MODE` | `fast` uses the target's checked fast Thumb executors where available; `strict` routes all Thumb instructions through the generic Arm pseudo-code. Any other string warns and selects `fast`. | `fast`. | `DEVICE_CONFIG_ARM_EXEC_MODE strict` |
| `DEVICE_CONFIG_ARM_FP_MODE` | `fast` uses host floating-point operations in cases that give the required bits and otherwise falls back; `strict` uses the generic Arm floating-point pseudo-code. Any other string warns and selects `fast`. | `fast`. | `DEVICE_CONFIG_ARM_FP_MODE strict` |
| `DEVICE_CONFIG_STM32_JIT` | Set to `1` to enable the compiled JIT. | Off by default. Build with `ATHRILL_ENABLE_JIT=ON`. | `DEVICE_CONFIG_STM32_JIT 1` |
| `DEVICE_CONFIG_STM32_JIT_THRESHOLD` | Eligible arrivals at a block start before translation. Set to 0 to allow translation on the first arrival. | `16`. Values above 60000 are ignored. | `DEVICE_CONFIG_STM32_JIT_THRESHOLD 0` |
| `DEVICE_CONFIG_DEVICE_TICK_SKIP` | Set to `1` to skip device ticks when the model reports no work before its next event. | Off by default. Build with `ATHRILL_DEVICE_ENABLE_TICK_SKIP=ON`. | `DEVICE_CONFIG_DEVICE_TICK_SKIP 1` |

## Board and sensor source

The DTB selects the models. F-RAM, SD and bench settings apply only when the corresponding models are present.
The old `DEVICE_CONFIG_STM32_BOARD` key is ignored with a DTB and causes an error without one.

| Key | Meaning and accepted values | Default and dependency | Example line |
| --- | --- | --- | --- |
| `DEVICE_CONFIG_DEVICE_TREE` | Board DTB, including the NVIC line count and priority bits. | Absent: no board devices. | `DEVICE_CONFIG_DEVICE_TREE ../athrill-device/boards/pixhawk6c/pixhawk6c.dtb` |
| `DEVICE_CONFIG_STM32_FRAM_FILE` | Host backing file for the FM25V02A F-RAM. The target creates it if needed, reads existing bytes, and sizes it to the 32 KiB chip. | Absent: the selected board's F-RAM starts zeroed and is not persisted. | `DEVICE_CONFIG_STM32_FRAM_FILE fram.bin` |
| `DEVICE_CONFIG_SDCARD_IMAGE` | Raw writable host image for the selected board's SDHC card (SDMMC1 on v5, SDMMC2 with IDMA on v6C). It must exist and be at least 512 KiB; usable size is rounded down to a 512 KiB multiple. | Absent or unusable: empty card slot. This key takes precedence over `DEVICE_CONFIG_STM32_SDCARD_IMAGE`. | `DEVICE_CONFIG_SDCARD_IMAGE sd.img` |
| `DEVICE_CONFIG_STM32_ACTUATOR_FILE` | Text trace of PWM output changes after the selected board's ordered timer channels have passed through the shared waveform-to-actuator path. Each line has the output, timer, channel, pulse width in microseconds, and normalized command. | Absent: no trace file; actuator delivery is unchanged. The file is truncated when the board is attached. | `DEVICE_CONFIG_STM32_ACTUATOR_FILE actuators.txt` |
| `DEVICE_CONFIG_STM32_SENSOR_BENCH` | Nonzero supplies deterministic, fixed-seed measurements for a stationary, level vehicle at Tokyo Station when no sensor device is present. | `0`; without a device or bench, the chips return constant inert values and no GPS. The samples reach firmware through the board's sensor chips. | `DEVICE_CONFIG_STM32_SENSOR_BENCH 1` |

Select the sensor source through the board's `value-source` nodes and the appropriate device plugin.
`DEVICE_CONFIG_STM32_SENSOR_DEVICE` is a legacy setting. Multi-instance runs reject it.
See [Hakoniwa](hakoniwa.md) and the [device guide](https://github.com/hakoniwalab/athrill-device) for plugin settings.

## DShot ESCs

On [DShot boards](dshot.md), `DEVICE_CONFIG_DSHOT_ESC_FILE` records one line per frame.
`DEVICE_CONFIG_ESC_MOTOR_POLES` overrides the pole count with an even number from 2 to 64.
`DEVICE_CONFIG_ESC_MOTOR_STOP` overrides the board's stop schedule. For example, `2@40000` stops the
third motor at 40000 virtual milliseconds. Count from zero in PWM order and join multiple stops with `+`.

## UARTs

STM32 UART numbers run from 1 to 8. Console input can come from the terminal, debugger, file or a machine console.
A UART on a simulated serial bus (`athrill,bus`) cannot also have a child chip or a host link. It keeps console
output but disables console input, RX-file input and instant transmit.

| Key | Meaning and accepted values | Default and dependency | Example line |
| --- | --- | --- | --- |
| `DEVICE_CONFIG_STM32_CONSOLE_UART` | Decimal UART number for console input and output. A value outside 1–8 leaves no console UART. | `3` (USART3). | `DEVICE_CONFIG_STM32_CONSOLE_UART 7` |
| `DEVICE_CONFIG_STM32_UART_RX_FILE` | Binary input file for the selected console UART. Bytes arrive at UART frame times while the receiver is enabled (CR1 UE and RE), whether the firmware reads by interrupt, DMA or polling; data appended after EOF is polled. As on the chip, a byte that arrives before the firmware reads the UART can be lost (PX4's NuttX drops one during its console setup), so start the file after the firmware is reading with `DEVICE_CONFIG_STM32_UART_RX_DELAY_MS` (the PX4 examples use 1000). | Absent: no file input. | `DEVICE_CONFIG_STM32_UART_RX_FILE console-in.bin` |
| `DEVICE_CONFIG_STM32_UART_RX_DELAY_MS` | Virtual milliseconds after reset before bytes from `DEVICE_CONFIG_STM32_UART_RX_FILE` start arriving. This lets deterministic boot checks wait for a shell or telemetry port to open. | `0`; file input starts immediately. | `DEVICE_CONFIG_STM32_UART_RX_DELAY_MS 1500` |
| `DEVICE_CONFIG_STM32_UART_TX_FILE` | Binary output file for bytes transmitted by the selected console UART, without Athrill's own console text. | Absent: no capture. When present, the file is opened with truncation at reset. | `DEVICE_CONFIG_STM32_UART_TX_FILE console-out.bin` |
| `DEVICE_CONFIG_STM32_UART_TX_INSTANT` | Nonzero makes the console UART send each character at once: `TXE` and `TC` are set without the frame time, and transmit DMA sends every byte at once. A firmware that polls its console then does not wait. Reception and the other UARTs keep the frame time of `BRR`. | `0`: the console UART takes the frame time of each character at its baud rate, as the chip does. | `DEVICE_CONFIG_STM32_UART_TX_INSTANT 1` |
| `DEVICE_CONFIG_STM32_UART_TX_DMA` | Nonzero enables the target's memory-to-UART-TDR DMA path. | `0`. Enable it for firmware whose UART output uses DMA; ordinary register transmission is always modeled. | `DEVICE_CONFIG_STM32_UART_TX_DMA 1` |
| `DEVICE_CONFIG_STM32_UART<n>_TCP_PORT` | For `n` from 1 through 8, a decimal TCP port from 1 through 65535. Athrill listens on `127.0.0.1`, accepts one client at a time, receives through that UART, and sends its output to the client. | Absent or zero: no listener for that UART. A bind/listen failure also disables it. A host link replaces a child chip. Choose a free UART. | `DEVICE_CONFIG_STM32_UART2_TCP_PORT 5760` |

For UDP, use these lines in place of the TCP key on that UART:

```text
DEVICE_CONFIG_STM32_UART2_UDP_PEER_1 127.0.0.1@14550
DEVICE_CONFIG_STM32_UART2_UDP_LISTEN_PORT 14551
```

Number up to eight peers consecutively from 1. The listen port is optional and requires a peer.
In a [multi-instance run](two-machines.md), Athrill adds the machine index for that CPU type to the local TCP
or UDP listen port. Peer addresses stay as written. The resulting port must fit in 1–65535.

## Tracing and sampling

`DEVICE_CONFIG_STATE_HASH 1` writes the final clock, register SHA-256 and hashes of mapped ROM and RAM regions
to stderr in a single-machine run. With several machines, check each machine's diagnostics.
Use this option only with memory maps without `MMAP` lines. It defaults to off.

| Key | Meaning and accepted values | Default and dependency | Example line |
| --- | --- | --- | --- |
| `DEVICE_CONFIG_ARM_PC_TRACE_FILE` | File to which one hexadecimal instruction PC is written per line. | No trace. Must be paired with a nonzero count; the file is truncated when opened. | `DEVICE_CONFIG_ARM_PC_TRACE_FILE athrill-pc-trace.txt` |
| `DEVICE_CONFIG_ARM_PC_TRACE_COUNT` | Decimal number of instruction PCs to record. The trace closes after exactly this many records. | No trace. Must be paired with a file path and must be nonzero. | `DEVICE_CONFIG_ARM_PC_TRACE_COUNT 20000000` |
| `DEVICE_CONFIG_ARM_PC_TRACE_SKIP` | Decimal number of instruction PCs to skip before recording. | `0`. Requires an enabled PC trace; useful for a narrow trace around a late divergence without writing the boot prefix. | `DEVICE_CONFIG_ARM_PC_TRACE_SKIP 3000000000` |
| `DEVICE_CONFIG_ARM_PC_TRACE_CLOCKS` | Nonzero prefixes every recorded PC with its decimal virtual clock. | `0` (one hexadecimal PC per line). Requires an enabled PC trace. | `DEVICE_CONFIG_ARM_PC_TRACE_CLOCKS 1` |
| `DEBUG_PC_SAMPLE_START` | Decimal instruction-clock threshold after which the target records a PC sample every 1000 executed instruction clocks. PCs are accumulated in 64-byte blocks and printed at exit with the final CPU state. | Absent: sampling is disabled, although the final state and empty sample summary are still printed. | `DEBUG_PC_SAMPLE_START 1000000` |
