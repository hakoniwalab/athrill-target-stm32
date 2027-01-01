cmake_minimum_required(VERSION 3.16)
project(athrill3 VERSION 1.2.0 LANGUAGES C CXX)

# MSVC: link the C runtime statically (/MT), so athrill3.exe needs no VC++
# redistributable. Set before any target, it covers the athrill and
# athrill-device targets too, and matches vcpkg's x64-windows-static libyaml.
# (CMP0091 is NEW with cmake_minimum_required 3.15 or later.)
if(MSVC)
  set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

# The Athrill sources are C11 with GNU extensions. GCC 15 defaults to C23, where
# bool is a keyword and std_types.h's typedef no longer compiles.
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)
include(GNUInstallDirs)
include(CTest)
find_package(Threads REQUIRED)

# The Athrill core (toppers/athrill, branch cpp) next to this checkout.
set(ATHRILL_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../athrill" CACHE PATH "Athrill core checkout")
get_filename_component(ATHRILL_SOURCE_DIR "${ATHRILL_SOURCE_DIR}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
# The common part of Athrill's Arm targets (hakoniwalab/athrill-arm-common) next to this checkout.
set(ATHRILL_ARM_COMMON_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../athrill-arm-common" CACHE PATH "athrill-arm-common checkout")
get_filename_component(ATHRILL_ARM_COMMON_DIR "${ATHRILL_ARM_COMMON_DIR}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
set(ATHRILL_ADDRESS_WIDTH 32 CACHE STRING "Athrill bus address width" FORCE)
# GDB remote debugging (athrill3 -g<port>): on when the core has the GDB RSP
# server (toppers/athrill 3.1.0 or later) and the host has POSIX sockets.
set(_stm32_gdb_rsp_api "${ATHRILL_SOURCE_DIR}/src/debugger/rsp/gdb_rsp_target.h")
if(EXISTS "${_stm32_gdb_rsp_api}" AND UNIX)
  set(_stm32_gdb_rsp_default ON)
else()
  set(_stm32_gdb_rsp_default OFF)
endif()
option(ATHRILL_ENABLE_GDB_RSP "Enable GDB remote debugging (athrill3 -g<port>)" ${_stm32_gdb_rsp_default})
if(ATHRILL_ENABLE_GDB_RSP AND NOT EXISTS "${_stm32_gdb_rsp_api}")
  message(FATAL_ERROR "ATHRILL_ENABLE_GDB_RSP needs an Athrill core with src/debugger/rsp "
    "(toppers/athrill 3.1.0 or later); update the core or set it OFF")
endif()
if(ATHRILL_ENABLE_GDB_RSP AND NOT UNIX)
  message(FATAL_ERROR "GDB remote debugging needs POSIX sockets; set ATHRILL_ENABLE_GDB_RSP OFF")
endif()
unset(_stm32_gdb_rsp_default)
unset(_stm32_gdb_rsp_api)
# The STM32 device tree provides the console input hooks.
set(ATHRILL_TARGET_HAS_CONSOLE_INPUT ON)
set(ATHRILL_TARGET_HAS_INITIAL_MPU_MAP ON)
set(ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE ON)
set(ATHRILL_TARGET_HAS_STATE ON)
add_compile_definitions(ATHRILL_TARGET_HAS_STATE)
include("${ATHRILL_SOURCE_DIR}/cmake/AthrillCore.cmake")
add_subdirectory(examples/host-functions)
set(ATHRILL_TARGET_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/src")
option(ATHRILL_ENABLE_EXDEV "Enable external device loading" ON)
set(ATHRILL_DEVICE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../athrill-device" CACHE PATH
    "hakoniwalab/athrill-device checkout with the Devicetree framework")
get_filename_component(ATHRILL_DEVICE_DIR "${ATHRILL_DEVICE_DIR}" ABSOLUTE
    BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
set(ATHRILL_DEVICE_AVAILABLE OFF)
if(EXISTS "${ATHRILL_DEVICE_DIR}/include/athrill_device_if.h")
  set(ATHRILL_DEVICE_AVAILABLE ON)
endif()
if(ATHRILL_DEVICE_AVAILABLE)
  add_subdirectory("${ATHRILL_DEVICE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/athrill-device")
endif()
if(NOT ATHRILL_DEVICE_AVAILABLE)
  message(FATAL_ERROR "athrill-device is required: it holds the STM32 models (targets/stm32)")
endif()
# The STM32 peripheral models live in athrill-device (hakoniwalab/athrill-device#13
# step 3) and are compiled here until they are athrill-device models (step 4).
set(STM32_MODELS_DIR "${ATHRILL_DEVICE_DIR}/targets/stm32")

# Batched execution (cpu_supply_clocks): the core runs up to this many instructions between device ticks.
add_compile_definitions(ATHRILL_TARGET_BATCH_CLOCKS=1024U)
add_library(athrill_stm32_config INTERFACE)
target_compile_definitions(athrill_stm32_config INTERFACE
    CPUEMU_CLOCK_BUG_FIX SEARCH_REGION_OPTIMIZE DISABLE_BUS_ACCESS_LOG
    OPTIMIZE_USE_ONLY_1CPU MINIMUM_DEVICE_CONFIG DISABLE_DEVICE_VDEV DISABLE_CAN)
target_link_libraries(athrill_stm32_config INTERFACE Threads::Threads ${CMAKE_DL_LIBS})
if(UNIX)
  target_link_libraries(athrill_stm32_config INTERFACE m)
endif()
if(ATHRILL_ENABLE_EXDEV)
  target_compile_definitions(athrill_stm32_config INTERFACE EXDEV_ENABLE)
endif()

# Hard-coded model values the SVD does not hold (athrill-device targets/stm32/config/stm32_*_config.h):
# a directory with your own copies of these headers comes before the defaults.
# The defaults live in their own directory, not next to the sources, because a
# quoted #include searches the source's directory before the include path.
set(ATHRILL_STM32_CONFIG_DIR "" CACHE PATH "Directory with user model configuration headers (stm32_*_config.h)")
set(STM32_INCLUDES)
if(ATHRILL_STM32_CONFIG_DIR)
  get_filename_component(ATHRILL_STM32_CONFIG_DIR "${ATHRILL_STM32_CONFIG_DIR}" ABSOLUTE)
  list(APPEND STM32_INCLUDES "${ATHRILL_STM32_CONFIG_DIR}")
endif()
list(APPEND STM32_INCLUDES "${STM32_MODELS_DIR}/config")
list(APPEND STM32_INCLUDES
    "${ATHRILL_SRC_DIR}" "${ATHRILL_SRC_DIR}/lib/dwarf" "${ATHRILL_SRC_DIR}/bus"
    "${ATHRILL_SRC_DIR}/cpu" "${ATHRILL_SRC_DIR}/device/mpu"
    "${ATHRILL_SRC_DIR}/debugger/interaction" "${ATHRILL_SRC_DIR}/debugger/interaction/inc"
    "${ATHRILL_SRC_DIR}/debugger/executor" "${ATHRILL_SRC_DIR}/main"
    "${ATHRILL_TARGET_SOURCE_DIR}/cpu" "${ATHRILL_TARGET_SOURCE_DIR}/cpu/config"
    "${ATHRILL_TARGET_SOURCE_DIR}/cpu/decoder" "${ATHRILL_ARM_COMMON_DIR}/include"
    "${ATHRILL_TARGET_SOURCE_DIR}/device" "${ATHRILL_TARGET_SOURCE_DIR}/device/peripheral"
    "${STM32_MODELS_DIR}"
    "${ATHRILL_TARGET_SOURCE_DIR}/debugger/interaction/inc")
function(stm32_target name)
  athrill_apply_common_settings(${name})
  target_include_directories(${name} PRIVATE ${STM32_INCLUDES})
  target_link_libraries(${name} PRIVATE athrill_stm32_config)
endfunction()

add_library(athrill_main STATIC ${ATHRILL_MAIN_SOURCES})
stm32_target(athrill_main)
target_link_libraries(athrill_main PUBLIC ${ATHRILL_HAKONIWA_LIBRARIES})

add_library(athrill_cui STATIC ${ATHRILL_CUI_SOURCES})
target_include_directories(athrill_cui PRIVATE "${ATHRILL_SRC_DIR}/debugger/executor/concrete_executor/target")
stm32_target(athrill_cui)

# Source-based code coverage of the CPU (clang), see tools/coverage.sh.
option(ATHRILL_STM32_COVERAGE "Build the CPU with code coverage" OFF)

add_library(athrill_stm32_cpu STATIC
  src/cpu/config/cpu_config.c
  src/cpu/host_function_arm.c
  src/cpu/idle_spin_halt_arm.c
  src/cpu/thumb_exec.c
  src/cpu/thumb_fast.c
  src/cpu/memory_window.c
  src/cpu/stm32_state.c
  src/cpu/thumb_exec16.c
  src/cpu/thumb_exec32.c
  src/cpu/thumb_gen16.c
  src/cpu/thumb_gen32.c
  src/cpu/decoder/t32_decode16.c
  src/cpu/decoder/t32_decode32.c
  ${ATHRILL_JIT_SOURCES}
  "${ATHRILL_SRC_DIR}/lib/dbg_log.c")
stm32_target(athrill_stm32_cpu)
if(ATHRILL_STM32_COVERAGE)
  target_compile_options(athrill_stm32_cpu PRIVATE -fprofile-instr-generate -fcoverage-mapping -O0)
endif()

set(DEVICE_SOURCES ${ATHRILL_DEVICE_COMMON_SOURCES} ${ATHRILL_DEVICE_THREAD_SOURCES}
  src/device/device.c
  src/device/state_hash.c
  src/device/peripheral/arm_m_scs_device.c
  src/device/peripheral/arm_m_dwt.c
  src/device/target_host.c
  src/debugger/executor/concrete_executor/dbg_target_cpu.c
  src/debugger/executor/concrete_executor/dbg_target_serial.c)
list(APPEND DEVICE_SOURCES src/device/device_tree.c)
if(ATHRILL_ENABLE_EXDEV)
  list(APPEND DEVICE_SOURCES ${ATHRILL_DEVICE_EXDEV_SOURCES})
  # The syscall device (athrill_syscall_device.c) is POSIX only; core calls it only on Linux.
  if(NOT WIN32)
    list(APPEND DEVICE_SOURCES ${ATHRILL_DEVICE_EXDEV_POSIX_SOURCES})
  endif()
endif()
add_library(athrill_stm32_device STATIC ${DEVICE_SOURCES})
target_include_directories(athrill_stm32_device PRIVATE
  "${ATHRILL_SRC_DIR}/device/peripheral/target" "${ATHRILL_SRC_DIR}/device/peripheral/serial/fifo"
  "${ATHRILL_APL_DIR}/include" "${ATHRILL_DEVICE_DIR}/src")
stm32_target(athrill_stm32_device)
target_link_libraries(athrill_stm32_device PRIVATE athrill_device athrill_stm32_cpu)

add_library(athrill_bus STATIC ${ATHRILL_BUS_SOURCES})
stm32_target(athrill_bus)
add_library(athrill_loader STATIC ${ATHRILL_LOADER_SOURCES})
stm32_target(athrill_loader)
add_library(athrill_mpu STATIC ${ATHRILL_MPU_SOURCES} src/cpu/config/mpu_config.c)
target_include_directories(athrill_mpu PRIVATE "${ATHRILL_SRC_DIR}/device/peripheral/serial/fifo" "${ATHRILL_SRC_DIR}/lib/dwarf/data_type")
stm32_target(athrill_mpu)
set(STD_SOURCES ${ATHRILL_STD_COMMON_SOURCES})
if(NOT WIN32)
  list(APPEND STD_SOURCES ${ATHRILL_STD_POSIX_SOURCES})
endif()
add_library(athrill_std STATIC ${STD_SOURCES})
stm32_target(athrill_std)

add_executable(athrill3 "${ATHRILL_MAIN_ENTRY_SOURCE}")
stm32_target(athrill3)
set(STM32_EXECUTABLE_LIBRARIES athrill_main athrill_cui athrill_stm32_cpu
  athrill_stm32_device athrill_bus athrill_loader athrill_mpu athrill_std athrill_stm32_config)
target_link_libraries(athrill3 PRIVATE ${STM32_EXECUTABLE_LIBRARIES})
if(ATHRILL_HAKONIWA_RPATH)
  set_target_properties(athrill3 PROPERTIES BUILD_RPATH "${ATHRILL_HAKONIWA_RPATH}" INSTALL_RPATH "${ATHRILL_HAKONIWA_RPATH}")
endif()
if(ATHRILL_STM32_COVERAGE)
  target_link_options(athrill3 PRIVATE -fprofile-instr-generate)
endif()
install(TARGETS athrill3 RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
# The same as a library, for athrill3 --machine --cpu (docs/multi-instance.md in the core).
if(ATHRILL_BUILD_CPU_MODULE)
  athrill_add_cpu_module(athrill-cpu-stm32 ${STM32_EXECUTABLE_LIBRARIES})
  stm32_target(athrill-cpu-stm32)
endif()

if(BUILD_TESTING)
  add_test(NAME athrill3-usage COMMAND athrill3)
  # Generated decoders on a few known instructions (docs/decoder.md).
  add_executable(decode_dump test/decoder/decode_dump.c
    src/cpu/decoder/t32_decode16.c src/cpu/decoder/t32_decode32.c)
  target_include_directories(decode_dump PRIVATE src/cpu/decoder)
  add_test(NAME decoder-known COMMAND decode_dump 4770 f000d000 f8d00004 fb91f0f2 eeb70bc0 f3ef8008)
  set_tests_properties(decoder-known PROPERTIES PASS_REGULAR_EXPRESSION
    "BX_T1.*BL_i_T1.*LDR_i_T3.*SDIV_T1.*VCVT_sd_T1.*MRS_T1_AS")
  # The DWT cycle counter (the timer is an athrill-device model).
  add_executable(test_arm_m_dwt test/device/test_dwt_main.c test/device/test_arm_m_dwt.c
    src/device/peripheral/arm_m_dwt.c)
  stm32_target(test_arm_m_dwt)
  target_include_directories(test_arm_m_dwt PRIVATE src/device)
  target_link_libraries(test_arm_m_dwt PRIVATE athrill_stm32_config)
  add_test(NAME device-arm-m-dwt COMMAND test_arm_m_dwt)
  add_executable(test_v6c_sensors test/device/test_v6c_sensors.c
    test/fixtures/sensor/bmi055.c test/fixtures/sensor/icm42688p.c test/fixtures/sensor/ms5611.c)
  stm32_target(test_v6c_sensors)
  target_include_directories(test_v6c_sensors PRIVATE test/fixtures test/fixtures/peripheral test/fixtures/sensor test/fixtures/memory src/device)
  target_link_libraries(test_v6c_sensors PRIVATE athrill_stm32_config)
  add_test(NAME device-v6c-sensors COMMAND test_v6c_sensors)
  # The fast executors against the generic ones (src/cpu/thumb_fast.c).
  add_executable(test_thumb_fast test/cpu/test_thumb_fast.c src/cpu/thumb_fast.c src/cpu/thumb_exec16.c
    src/cpu/thumb_exec32.c src/cpu/thumb_gen16.c src/cpu/thumb_gen32.c
    src/cpu/decoder/t32_decode16.c src/cpu/decoder/t32_decode32.c)
  stm32_target(test_thumb_fast)
  add_test(NAME cpu-thumb-fast COMMAND test_thumb_fast)
  if(ATHRILL_ENABLE_JIT)
    add_executable(test_stm32_jit_diff
      test/cpu/test_stm32_jit_diff.c src/cpu/memory_window.c
      src/cpu/thumb_exec.c src/cpu/thumb_fast.c src/cpu/thumb_exec16.c src/cpu/thumb_exec32.c
      src/cpu/thumb_gen16.c src/cpu/thumb_gen32.c
      src/cpu/decoder/t32_decode16.c src/cpu/decoder/t32_decode32.c
      ${ATHRILL_JIT_SOURCES} "${ATHRILL_SRC_DIR}/lib/dbg_log.c")
    stm32_target(test_stm32_jit_diff)
    target_compile_definitions(test_stm32_jit_diff PRIVATE ATHRILL_STM32_JIT_DIFF_TEST)
    add_test(NAME stm32-jit-diff COMMAND test_stm32_jit_diff)
    set_tests_properties(stm32-jit-diff PROPERTIES TIMEOUT 120)
  endif()
  add_library(test_host_function_library SHARED test/cpu/test_host_function_library.c)
  target_include_directories(test_host_function_library PRIVATE "${ATHRILL_SRC_DIR}/inc")
  add_executable(test_host_function
    test/cpu/test_host_function.c
    src/cpu/host_function_arm.c
    "${ATHRILL_SRC_DIR}/main/athrill_host_function.c"
    "${ATHRILL_SRC_DIR}/lib/shared_library.c")
  stm32_target(test_host_function)
  target_compile_definitions(test_host_function PRIVATE
    TEST_HOST_LIBRARY="$<TARGET_FILE:test_host_function_library>")
  target_link_libraries(test_host_function PRIVATE ${CMAKE_DL_LIBS})
  add_dependencies(test_host_function test_host_function_library)
  add_test(NAME cpu-host-function COMMAND test_host_function)
  # The bare-metal tests print on USART3 (the console by default). The USART
  # is an athrill-device model built from a Devicetree, so they run with the
  # Pixhawk 4 board (F7, USART3 enabled); nothing else of the board is used.
  set(STM32_TEST_DTB "${ATHRILL_DEVICE_DIR}/boards/pixhawk4/pixhawk4.dtb")
  set(STM32_TEST_HELLO_DIR "${CMAKE_CURRENT_SOURCE_DIR}/test/hello")
  file(READ "${STM32_TEST_HELLO_DIR}/device_config.txt" _hello_config)
  file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/test-hello-config.txt"
    "${_hello_config}DEVICE_CONFIG_DEVICE_TREE ${STM32_TEST_DTB}\n")
  # Bare-metal hello world (test/hello, prebuilt ELF from the Docker toolchain).
  add_test(NAME hello-usart3
    COMMAND athrill3 -c1 -m "${STM32_TEST_HELLO_DIR}/memory.txt"
            -d "${CMAKE_CURRENT_BINARY_DIR}/test-hello-config.txt"
            -t 100000 "${STM32_TEST_HELLO_DIR}/hello.elf")
  set_tests_properties(hello-usart3 PROPERTIES PASS_REGULAR_EXPRESSION "Hello, Athrill STM32!")
  add_executable(test_machine_single_instance test/machine/test_machine_single_instance.cpp)
  stm32_target(test_machine_single_instance)
  # The loader takes its debug information reader from athrill_cui, which comes before it, and GNU ld
  # reads static libraries once, in order (athrill3 already takes those objects through its command
  # line code): these programs let it go through the libraries again.
  if(APPLE OR MSVC)
    set(STM32_MACHINE_TEST_LIBRARIES ${STM32_EXECUTABLE_LIBRARIES})
  else()
    set(STM32_MACHINE_TEST_LIBRARIES -Wl,--start-group ${STM32_EXECUTABLE_LIBRARIES} -Wl,--end-group)
  endif()
  target_link_libraries(test_machine_single_instance PRIVATE ${STM32_MACHINE_TEST_LIBRARIES})
  if(ATHRILL_STM32_COVERAGE)
    target_link_options(test_machine_single_instance PRIVATE -fprofile-instr-generate)
  endif()
  set(machine_test_args "${STM32_TEST_HELLO_DIR}/memory.txt"
    "${CMAKE_CURRENT_BINARY_DIR}/test-hello-config.txt" "${STM32_TEST_HELLO_DIR}/hello.elf")
  add_test(NAME machine-single-instance COMMAND test_machine_single_instance race ${machine_test_args})
  add_test(NAME machine-single-instance-missing-memory COMMAND test_machine_single_instance missing-memory ${machine_test_args})
  set_tests_properties(machine-single-instance machine-single-instance-missing-memory PROPERTIES TIMEOUT 30)
  if(ATHRILL_ENABLE_MULTI_INSTANCE)
    add_executable(test_machine_multi_instance test/machine/test_machine_multi_instance.cpp)
    stm32_target(test_machine_multi_instance)
    target_link_libraries(test_machine_multi_instance PRIVATE ${STM32_MACHINE_TEST_LIBRARIES})
    if(ATHRILL_STM32_COVERAGE)
      target_link_options(test_machine_multi_instance PRIVATE -fprofile-instr-generate)
    endif()
    if(NOT WIN32)
      add_executable(test_console_endpoint test/machine/test_console_endpoint.cpp)
      stm32_target(test_console_endpoint)
      target_link_libraries(test_console_endpoint PRIVATE ${STM32_MACHINE_TEST_LIBRARIES})
      if(ATHRILL_STM32_COVERAGE)
        target_link_options(test_console_endpoint PRIVATE -fprofile-instr-generate)
      endif()
      add_test(NAME machine-console-endpoint COMMAND test_console_endpoint)
      set_tests_properties(machine-console-endpoint PROPERTIES TIMEOUT 30)
    endif()
  endif()
  # The shell-script tests run with sh; on Windows the one from Git for Windows,
  # and without it those tests are not registered.
  set(STM32_TEST_SH sh)
  if(WIN32)
    find_program(STM32_TEST_SH_EXECUTABLE NAMES sh
      HINTS "$ENV{ProgramFiles}/Git/bin" "$ENV{ProgramFiles}/Git/usr/bin")
    set(STM32_TEST_SH "${STM32_TEST_SH_EXECUTABLE}")
    if(NOT STM32_TEST_SH_EXECUTABLE)
      set(STM32_TEST_SH "")
      message(STATUS "shell-script tests not registered: no sh (Git for Windows)")
    endif()
  endif()
  # A real STM32 IWDG timeout resets the CPU and peripheral model graph once;
  # the control keeps refreshing it for more than five timeout periods. The
  # prebuilt bare-metal ELFs are regenerated by test/wdt-reset/build.sh.
  if(STM32_TEST_SH)
    add_test(NAME iwdg-system-reset
      COMMAND ${STM32_TEST_SH} "${CMAKE_CURRENT_SOURCE_DIR}/test/wdt-reset/run-iwdg.sh"
              $<TARGET_FILE:athrill3> "${ATHRILL_DEVICE_DIR}")
    set_tests_properties(iwdg-system-reset PROPERTIES PASS_REGULAR_EXPRESSION "PASS" TIMEOUT 60)
    if(ATHRILL_ENABLE_MULTI_INSTANCE AND NOT WIN32)
      add_test(NAME px4-two-machines-syntax
        COMMAND ${STM32_TEST_SH} -n "${CMAKE_CURRENT_SOURCE_DIR}/examples/px4-two-machines/run.sh")
    endif()
  endif()
  # Console input from the debugger (test/console, #64): "serial 0 AB" reaches
  # USART3 through the console UART model and the firmware echoes it.
  find_package(Python3 COMPONENTS Interpreter)
  if(Python3_FOUND)
    if(ATHRILL_ENABLE_MULTI_INSTANCE)
      get_target_property(state_includes athrill_stm32_device INCLUDE_DIRECTORIES)
      get_target_property(state_defines athrill_stm32_device COMPILE_DEFINITIONS)
      get_target_property(state_config athrill_stm32_config INTERFACE_COMPILE_DEFINITIONS)
      list(APPEND state_includes "${ATHRILL_DEVICE_DIR}/include")
      list(APPEND state_defines ${state_config} ATHRILL_TARGET_HAS_STATE ATHRILL_TARGET_BATCH_CLOCKS=1024U
        ATHRILL_ENABLE_MULTI_INSTANCE ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE)
      list(REMOVE_DUPLICATES state_defines)
      list(TRANSFORM state_includes PREPEND "-I")
      list(TRANSFORM state_defines PREPEND "-D")
      set(state_args
        --spec "${CMAKE_CURRENT_SOURCE_DIR}/docs" ${state_includes} ${state_defines}
        --root stm32_state.c stm32_core_state TargetCoreType,CpuRegisterType,ArmMStateType,ArmMScsConfigType,ArmMSysTickType,Stm32DeviceState
        --root device.c target_cpu_state TargetCpuStateType
        "${ATHRILL_TARGET_SOURCE_DIR}/cpu/stm32_state.c" "${ATHRILL_TARGET_SOURCE_DIR}/device/device.c")
      add_test(NAME state-fields COMMAND Python3::Interpreter -B "${ATHRILL_DEVICE_DIR}/tools/state_fields.py" ${state_args})
      add_test(NAME state-fields-mutations COMMAND Python3::Interpreter -B
        "${CMAKE_CURRENT_SOURCE_DIR}/test/snapshot/test_state_fields.py"
        "${ATHRILL_DEVICE_DIR}/tools/state_fields.py" ${state_args})
      set_tests_properties(state-fields state-fields-mutations PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 60)
      # off, 0: translate at once, default: only hot code
      set(jits off)
      if(ATHRILL_ENABLE_JIT)
        list(APPEND jits 0 default)
      endif()
      foreach(guest guest guest-m7)
        foreach(jit ${jits})
          foreach(spin 0 1)
            foreach(skip 0 1)
              add_test(NAME snapshot-${guest}-jit-${jit}-spin-${spin}-skip-${skip} COMMAND Python3::Interpreter -B
                "${CMAKE_CURRENT_SOURCE_DIR}/test/snapshot/run.py" $<TARGET_FILE:athrill3>
                ${guest}.elf ${jit} ${spin} ${skip})
              set_tests_properties(snapshot-${guest}-jit-${jit}-spin-${spin}-skip-${skip} PROPERTIES TIMEOUT 120)
            endforeach()
          endforeach()
        endforeach()
      endforeach()
      add_test(NAME test-file-console COMMAND Python3::Interpreter -B
        "${CMAKE_CURRENT_SOURCE_DIR}/test/test_files.py" $<TARGET_FILE:athrill3>
        "${CMAKE_CURRENT_SOURCE_DIR}/test/console/console.test" 3)
      set_tests_properties(test-file-console PROPERTIES PROCESSORS 3 TIMEOUT 60
        ENVIRONMENT "STM32_DEVICE_CONFIG=${CMAKE_CURRENT_BINARY_DIR}/test-hello-config.txt")
      if(NOT WIN32)
        # The test makes files beside its input: it gets a copy
        file(COPY test/console/copies.test test/console/console.elf test/console/memory.txt
          DESTINATION "${CMAKE_CURRENT_BINARY_DIR}/test-file-copies/console")
        add_test(NAME test-file-copies COMMAND Python3::Interpreter -B
          "${ATHRILL_SOURCE_DIR}/test/test_files/copies.py" $<TARGET_FILE:athrill3>
          "${CMAKE_CURRENT_BINARY_DIR}/test-file-copies/console/copies.test")
        set_tests_properties(test-file-copies PROPERTIES PROCESSORS 3 TIMEOUT 120
          ENVIRONMENT "STM32_DEVICE_CONFIG=${CMAKE_CURRENT_BINARY_DIR}/test-hello-config.txt")
      endif()
      if(ATHRILL_ENABLE_JIT)
        set(_machine_jit --jit 1 --compare-interpreter)
      else()
        set(_machine_jit --jit 0)
      endif()
      add_test(NAME machine-multi-instance COMMAND Python3::Interpreter -B
        "${CMAKE_CURRENT_SOURCE_DIR}/test/machine/test_machine_multi_instance.py"
        $<TARGET_FILE:test_machine_multi_instance> $<TARGET_FILE:athrill3>
        "${STM32_TEST_HELLO_DIR}" "${STM32_TEST_DTB}" ${_machine_jit})
      find_program(STM32_TEST_ARM_GCC arm-none-eabi-gcc)
      if(STM32_TEST_ARM_GCC)
        set(_machine_variant --compiler "${STM32_TEST_ARM_GCC}")
      else()
        set(_machine_variant --second-dtb "${ATHRILL_DEVICE_DIR}/boards/nucleo-h743zi/nucleo-h743zi.dtb")
      endif()
      add_test(NAME machine-multi-instance-different COMMAND Python3::Interpreter -B
        "${CMAKE_CURRENT_SOURCE_DIR}/test/machine/test_machine_multi_instance.py"
        $<TARGET_FILE:test_machine_multi_instance> $<TARGET_FILE:athrill3>
        "${STM32_TEST_HELLO_DIR}" "${STM32_TEST_DTB}" ${_machine_variant} ${_machine_jit})
      add_test(NAME machine-multi-instance-survivor COMMAND Python3::Interpreter -B
        "${CMAKE_CURRENT_SOURCE_DIR}/test/machine/test_machine_multi_instance.py"
        $<TARGET_FILE:test_machine_multi_instance> $<TARGET_FILE:athrill3>
        "${STM32_TEST_HELLO_DIR}" "${STM32_TEST_DTB}" ${_machine_variant} ${_machine_jit} --survivor --rounds 1)
      if(ATHRILL_ENABLE_JIT)
        add_test(NAME machine-multi-instance-invalidate COMMAND Python3::Interpreter -B
          "${CMAKE_CURRENT_SOURCE_DIR}/test/machine/test_machine_multi_instance.py"
          $<TARGET_FILE:test_machine_multi_instance> $<TARGET_FILE:athrill3>
          "${STM32_TEST_HELLO_DIR}" "${STM32_TEST_DTB}" ${_machine_variant} --survivor --invalidate --rounds 1)
        add_test(NAME machine-multi-instance-mixed COMMAND Python3::Interpreter -B
          "${CMAKE_CURRENT_SOURCE_DIR}/test/machine/test_machine_multi_instance.py"
          $<TARGET_FILE:test_machine_multi_instance> $<TARGET_FILE:athrill3>
          "${STM32_TEST_HELLO_DIR}" "${STM32_TEST_DTB}" ${_machine_variant} --second-jit 0 --compare-interpreter)
        set_tests_properties(machine-multi-instance-invalidate machine-multi-instance-mixed PROPERTIES TIMEOUT 330)
      endif()
      set_tests_properties(machine-multi-instance machine-multi-instance-different
        machine-multi-instance-survivor PROPERTIES TIMEOUT 330)
      if(ATHRILL_ENABLE_JIT)
        set(_machine_cli_jit 1)
      else()
        set(_machine_cli_jit 0)
      endif()
      set(_machine_cli_compiler)
      if(STM32_TEST_ARM_GCC)
        set(_machine_cli_compiler --compiler "${STM32_TEST_ARM_GCC}")
      endif()
      set(_machine_cli_cases A B C D)
      if(NOT WIN32)
        list(APPEND _machine_cli_cases E)
      endif()
      foreach(case IN LISTS _machine_cli_cases)
        add_test(NAME machine-cli-${case} COMMAND Python3::Interpreter -B
          "${CMAKE_CURRENT_SOURCE_DIR}/test/machine/test_machine_cli.py"
          ${case} $<TARGET_FILE:athrill3> "${STM32_TEST_HELLO_DIR}" "${STM32_TEST_DTB}"
          --program $<TARGET_FILE:test_machine_multi_instance> --jit ${_machine_cli_jit} ${_machine_cli_compiler})
        set_tests_properties(machine-cli-${case} PROPERTIES TIMEOUT 180)
      endforeach()
      set(_machine_console_cases A3 B2 B3 B4)
      if(NOT WIN32)
        list(APPEND _machine_console_cases A1 A2 B5 C1)
      endif()
      foreach(case IN LISTS _machine_console_cases)
        add_test(NAME machine-console-${case} COMMAND Python3::Interpreter -B
          "${CMAKE_CURRENT_SOURCE_DIR}/test/machine/test_machine_console.py"
          ${case} $<TARGET_FILE:athrill3> "${STM32_TEST_HELLO_DIR}" "${STM32_TEST_DTB}"
          --jit ${_machine_cli_jit})
        set_tests_properties(machine-console-${case} PROPERTIES TIMEOUT 60)
      endforeach()
      if(NOT WIN32)
        add_test(NAME px4-two-machines-config COMMAND Python3::Interpreter -B
          "${CMAKE_CURRENT_SOURCE_DIR}/test/machine/test_px4_two_machines.py")
        set_tests_properties(px4-two-machines-config PROPERTIES TIMEOUT 30)
        set(_machine_console_tcp_cases B1 B6 B7 C2 C3 C4 C5 D1 D2 D3 D4 D5
          E1 E2 E3 E4 E5 E6 E7 E8 G1 G2 H1 H2 H3 H4 H5 I1 I2)
        set(_machine_console_tcp_time_scale 1)
        if("${CMAKE_C_FLAGS} ${CMAKE_CXX_FLAGS}" MATCHES "-fsanitize=([^ \t]*,)?thread([, \t]|$)")
          set(_machine_console_tcp_time_scale 5)
        endif()
        math(EXPR _machine_console_tcp_timeout "120 * ${_machine_console_tcp_time_scale}")
        foreach(case IN LISTS _machine_console_tcp_cases)
          add_test(NAME machine-console-${case} COMMAND Python3::Interpreter -B
            "${CMAKE_CURRENT_SOURCE_DIR}/test/machine/test_machine_console_tcp.py"
            ${case} $<TARGET_FILE:athrill3> "${STM32_TEST_HELLO_DIR}" "${STM32_TEST_DTB}"
            --jit ${_machine_cli_jit} ${_machine_cli_compiler})
          set_tests_properties(machine-console-${case} PROPERTIES TIMEOUT ${_machine_console_tcp_timeout} SKIP_RETURN_CODE 77)
          if(_machine_console_tcp_time_scale GREATER 1)
            set_property(TEST machine-console-${case} PROPERTY ENVIRONMENT "ATHRILL_TEST_TIME_SCALE=${_machine_console_tcp_time_scale}")
          endif()
        endforeach()
        if(TARGET athrill-console)
          foreach(case F1 F2 F3 F4 F5 F6 F-arguments F-no-such-machine F-pipe)
            add_test(NAME machine-console-${case} COMMAND Python3::Interpreter -B
              "${CMAKE_CURRENT_SOURCE_DIR}/test/machine/test_athrill_console.py"
              ${case} $<TARGET_FILE:athrill3> $<TARGET_FILE:athrill-console>
              "${STM32_TEST_HELLO_DIR}" "${STM32_TEST_DTB}" --jit ${_machine_cli_jit})
            set_tests_properties(machine-console-${case} PROPERTIES TIMEOUT ${_machine_console_tcp_timeout})
            if(_machine_console_tcp_time_scale GREATER 1)
              set_property(TEST machine-console-${case} PROPERTY ENVIRONMENT "ATHRILL_TEST_TIME_SCALE=${_machine_console_tcp_time_scale}")
            endif()
          endforeach()
        endif()
      endif()
    else()
      add_test(NAME machine-console-B8 COMMAND Python3::Interpreter -B
        "${CMAKE_CURRENT_SOURCE_DIR}/test/machine/test_machine_console.py"
        B8 $<TARGET_FILE:athrill3> "${STM32_TEST_HELLO_DIR}" "${STM32_TEST_DTB}")
      set_tests_properties(machine-console-B8 PROPERTIES TIMEOUT 30)
      add_test(NAME machine-cli-F COMMAND Python3::Interpreter -B
        "${CMAKE_CURRENT_SOURCE_DIR}/test/machine/test_machine_cli.py"
        F $<TARGET_FILE:athrill3> "${STM32_TEST_HELLO_DIR}" "${STM32_TEST_DTB}")
      set_tests_properties(machine-cli-F PROPERTIES TIMEOUT 30)
    endif()
    add_test(NAME hello-state-hash
      COMMAND Python3::Interpreter -I "${CMAKE_CURRENT_SOURCE_DIR}/test/hello/test_state_hash.py"
              $<TARGET_FILE:athrill3> "${CMAKE_CURRENT_BINARY_DIR}/test-hello-config.txt")
    set_tests_properties(hello-state-hash PROPERTIES TIMEOUT 30)
    add_test(NAME ardupilot-dos-oracle
      COMMAND Python3::Interpreter -I
              "${CMAKE_CURRENT_SOURCE_DIR}/test/ardupilot/test_dos_oracle.py")
    add_test(NAME sd-file-reader
      COMMAND Python3::Interpreter -I
              "${CMAKE_CURRENT_SOURCE_DIR}/test/sd/test_get_sd_file.py")
    add_test(NAME console-check
      COMMAND Python3::Interpreter -I
              "${CMAKE_CURRENT_SOURCE_DIR}/test/console/test_console_check.py")
    add_test(NAME console-input
      COMMAND Python3::Interpreter -I "${CMAKE_CURRENT_SOURCE_DIR}/test/console/run.py"
              $<TARGET_FILE:athrill3> "${CMAKE_CURRENT_BINARY_DIR}/test-hello-config.txt")
    set_tests_properties(console-input PROPERTIES PASS_REGULAR_EXPRESSION "\nPASS" TIMEOUT 60)
  endif()
  # GDB remote debugging (test/gdb): breakpoint, registers, step and memory
  # on the hello world, when an Arm-capable gdb is installed.
  if(ATHRILL_ENABLE_GDB_RSP)
    find_program(STM32_TEST_GDB NAMES gdb-multiarch arm-none-eabi-gdb)
    if(STM32_TEST_GDB)
      add_test(NAME gdb-remote-hello
        COMMAND ${STM32_TEST_SH} "${CMAKE_CURRENT_SOURCE_DIR}/test/gdb/run.sh" $<TARGET_FILE:athrill3>
                "${STM32_TEST_GDB}" "${CMAKE_CURRENT_BINARY_DIR}/test-hello-config.txt" 23457)
      set_tests_properties(gdb-remote-hello PROPERTIES PASS_REGULAR_EXPRESSION "^PASS|\nPASS" TIMEOUT 60)
    else()
      message(STATUS "gdb-remote-hello not registered: no gdb-multiarch or arm-none-eabi-gdb")
    endif()
  endif()
  # Instruction tests (test/insn): every encoding of the instructions run
  # through athrill-arm-common, compared with the output of the same
  # program on QEMU (test/insn/build.sh makes the ELFs and the expected output).
  if(STM32_TEST_SH)
    foreach(t insn dp dp2 ls br mx sy dsp fpm fpa fpc exc)
      add_test(NAME insn-${t} COMMAND ${STM32_TEST_SH} "${CMAKE_CURRENT_SOURCE_DIR}/test/insn/run.sh" $<TARGET_FILE:athrill3> ${t})
      set_tests_properties(insn-${t} PROPERTIES ENVIRONMENT "INSN_DEVICE_TREE=${STM32_TEST_DTB}")
    endforeach()
    # Every instruction test also with the pseudo-code only (DEVICE_CONFIG_ARM_FP_MODE and _EXEC_MODE strict).
    foreach(t insn dp dp2 ls br mx sy dsp fpm fpa fpc exc)
      add_test(NAME insn-${t}-strict COMMAND ${STM32_TEST_SH} "${CMAKE_CURRENT_SOURCE_DIR}/test/insn/run.sh" $<TARGET_FILE:athrill3> ${t} strict)
      set_tests_properties(insn-${t}-strict PROPERTIES ENVIRONMENT "INSN_DEVICE_TREE=${STM32_TEST_DTB}")
    endforeach()
  endif()

  find_program(STM32_ARM_GCC arm-none-eabi-gcc)
  if(Python3_FOUND AND STM32_ARM_GCC)
    set(mpu_modes fast strict)
    if(ATHRILL_ENABLE_MULTI_INSTANCE)
      list(APPEND mpu_modes snapshot)
    endif()
    foreach(mode IN LISTS mpu_modes)
      add_test(NAME cpu-mpu-${mode} COMMAND Python3::Interpreter -B
        "${CMAKE_CURRENT_SOURCE_DIR}/test/insn/test_mpu.py" $<TARGET_FILE:athrill3>
        "${STM32_ARM_GCC}" "${STM32_TEST_DTB}" ${mode})
    endforeach()
  endif()

  # Runtime files such as log.txt and model images belong to the build tree.
  # A separate directory per test also keeps parallel CTest runs independent.
  get_property(ATHRILL_STM32_TESTS DIRECTORY PROPERTY TESTS)
  foreach(test_name IN LISTS ATHRILL_STM32_TESTS)
    set(test_work_dir "${CMAKE_CURRENT_BINARY_DIR}/test-work/${test_name}")
    file(MAKE_DIRECTORY "${test_work_dir}")
    set_tests_properties(${test_name} PROPERTIES WORKING_DIRECTORY "${test_work_dir}")
  endforeach()
endif()
