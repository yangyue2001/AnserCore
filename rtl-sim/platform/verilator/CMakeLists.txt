# SPDX-FileCopyrightText: 2026 ECOS Team <ecos-all@ict.ac.cn>
# SPDX-License-Identifier: MulanPSL-2.0

set(rtl "${root}/out/verilog")
if(NOT EXISTS "${rtl}/SoC.sv")
    message(FATAL_ERROR "Missing SoC.sv; run just sv first")
endif()
execute_process(COMMAND verilator --getenv VERILATOR_ROOT
    OUTPUT_VARIABLE verilator_root OUTPUT_STRIP_TRAILING_WHITESPACE
    COMMAND_ERROR_IS_FATAL ANY)
find_package(verilator CONFIG REQUIRED HINTS "${verilator_root}")

set(sim "${CMAKE_CURRENT_SOURCE_DIR}/../..")
add_executable(ansercore verilator.cpp "${sim}/main.cpp"
    "${sim}/dpi_c/clint_dpi.cpp" "${sim}/dpi_c/plic_dpi.cpp"
    "${sim}/dpi_c/uart_dpi.cpp" "${sim}/dpi_c/memory_dpi.cpp"
    "${sim}/dpi_c/difftest_dpi.cpp")
set_target_properties(ansercore PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}"
    INTERPROCEDURAL_OPTIMIZATION TRUE)
target_link_libraries(ansercore PRIVATE rtlsim)
target_compile_options(ansercore PRIVATE -g -O3
    $<$<CXX_COMPILER_ID:Clang>:-Wno-unknown-warning-option>)
target_compile_definitions(ansercore PRIVATE EMU_TRACE_FST)

if(CONFIG_BACKEND STREQUAL "soft")
    target_sources(ansercore PRIVATE "${sim}/dpi_c/backend_dpi.cpp")
endif()
if(CONFIG_MMU STREQUAL "soft")
    target_sources(ansercore PRIVATE "${sim}/dpi_c/mmu_dpi.cpp")
endif()

file(GLOB_RECURSE sv CONFIGURE_DEPENDS "${rtl}/*.sv")
file(GLOB probes CONFIGURE_DEPENDS "${rtl}/probes.cpp")
target_sources(ansercore PRIVATE ${probes})
verilate(ansercore
    SOURCES ${sv}
    TOP_MODULE SoC PREFIX VTop TRACE_FST
    VERILATOR_ARGS --timescale 1ns/1ns --no-timing
        -O3 --x-assign fast --x-initial fast --noassert --autoflush
        -Wno-UNUSEDSIGNAL -Wno-DECLFILENAME -Wno-UNOPTFLAT)
