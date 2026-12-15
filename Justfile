# SPDX-FileCopyrightText: 2026 ECOS Team <ecos-all@ict.ac.cn>
#
# SPDX-License-Identifier: MulanPSL-2.0

set dotenv-load
set dotenv-filename := ".config"

PRJ_ROOT := env("PRJ_ROOT", justfile_directory())

BUILD_DIR := PRJ_ROOT / "out"
INSTALL_DIR := PRJ_ROOT / "install"

BUILD_JOBS := if env("CONFIG_BUILD_JOBS", "0") == "0" { num_cpus() } else { env("CONFIG_BUILD_JOBS") }

# Fetch and build dependencies under install/, then launch menuconfig
setup: deps menuconfig

# Fetch and install simulator libraries without changing .config
deps:
    #!/usr/bin/env zsh
    set -euo pipefail
    cd "{{ PRJ_ROOT }}"
    mkdir -p "{{ INSTALL_DIR }}/bin" "{{ INSTALL_DIR }}/repo" "{{ INSTALL_DIR }}/include" "{{ INSTALL_DIR }}/lib"
    if [[ ! -f .west/config ]]; then
        west init --local deps
    fi
    west update dramsim3 softfloat

    softfloat="{{ INSTALL_DIR }}/repo/berkeley-softfloat-3"
    build="$softfloat/build/Linux-x86_64-GCC"
    make -C "$build" -j "{{ BUILD_JOBS }}" SPECIALIZE_TYPE=RISCV
    mkdir -p "{{ INSTALL_DIR }}/include/softfloat"
    cp -f "$softfloat"/source/include/{softfloat,softfloat_types}.h "{{ INSTALL_DIR }}/include/softfloat/"
    cp -f "$build/softfloat.a" "{{ INSTALL_DIR }}/lib/libsoftfloat.a"

    cd "{{ INSTALL_DIR }}/repo/DRAMsim3"
    mkdir -p build && cd build
    cmake -DCOSIM=1 -DCMAKE_POLICY_VERSION_MINIMUM=3.5 ..
    make -j "{{ BUILD_JOBS }}"
    cp -f ../src/cosimulation.h "{{ INSTALL_DIR }}/include/cosimulation.h"
    cp -f libdramsim3.a "{{ INSTALL_DIR }}/lib/libdramsim3.a"

# Configure build and simulator options interactively (saved to .config)
menuconfig:
    menuconfig Kconfig

# Generate SystemVerilog files under out/verilog
sv:
    #!/usr/bin/env zsh
    set -eu
    args=(--difftest)
    case "${CONFIG_BACKEND:-}" in
        soft) ;;
        rtl) args+=(--hardware-backend) ;;
        *) echo "Missing or invalid CONFIG_BACKEND; run just menuconfig" >&2; exit 1 ;;
    esac
    case "${CONFIG_MMU:-}" in
        soft) ;;
        rtl) args+=(--hardware-mmu) ;;
        *) echo "Missing or invalid CONFIG_MMU; run just menuconfig" >&2; exit 1 ;;
    esac
    mill -i ansercore.runMain soc.Main "$args[@]"
    echo "SystemVerilog files are generated."

# Build the simulator using existing RTL (after just sv)
sim-build:
    #!/usr/bin/env zsh
    set -euo pipefail
    build="{{ BUILD_DIR }}/sim/$CONFIG_SIM_COMPILER"
    cmake -S "{{ PRJ_ROOT }}/rtl-sim" -B "$build" -G Ninja -DCMAKE_CXX_COMPILER="$CONFIG_SIM_CXX"
    cmake --build "$build" --parallel "{{ BUILD_JOBS }}"
    mkdir -p "{{ INSTALL_DIR }}/bin"
    cmake -E copy_if_different "$build/ansercore" "{{ INSTALL_DIR }}/bin/ansercore"

# Generate RTL and build the AnserCore simulator
compile: sv sim-build

# Build (if needed) and run the AnserCore RTL simulator
core-sim: compile
    {{ INSTALL_DIR }}/bin/ansercore ${CONFIG_SIM_ARGS:-}

# Clean build outputs under out
clean:
    rm -rf out
