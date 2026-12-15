# Hybrid Simulation Prototype

## Why give rtl-sim its own build rules?

The goal of [PR #28](https://github.com/Yakkhini/AnserCore/pull/28) is to
keep [just](Justfile) as the command runner and move source selection,
conditional compilation and library dependencies into a dedicated build
system.

The previous flow used Verilator's generated Makefile to compile and link
the simulator. It already supported incremental builds. What it couldn't
decide for us was which parts of our own C++ environment to build. The
Justfile had to assemble the source lists, compiler flags and libraries
before calling Verilator.

For example, SoftBackend needs SoftFloat and uses the same address
translation code as SoftMMU. When we replace the frontend's SoftMMU with
RTL, we can drop its DPI adapter, but SoftBackend will still need the
translation code for loads and stores. I'd like to define that rule once,
without repeating it in each simulator's build recipe.

## How the prototype works

The RTL frontend fetches instructions. SoftBackend executes them in C++.
DPI adapters connect the RTL to the software models and services.

```text
                           Session
                              |
          +-------------------+-------------------+
          |                   |                   |
       Platform            Services             Models
          |                   |                   |
      Verilator               +-- Memory          +-- SoftBackend
          |                   |   (Simple or     |   +-- SoftFloat
       SoC model              |    DRAMsim3)      +-- MMU
          |                   +-- DiffTest        +-- Devices
     RTL frontend             |   +-- RVISS           (CLINT, PLIC,
                              +-- LightSSS             UART)
```

[Session](rtl-sim/session/session.cpp) drives the simulation loop. Each
iteration advances the [platform](rtl-sim/platform/platform.hpp) by one tick
and then runs the service callbacks. The platform handles reset, clocking
and waveforms. When DiffTest is enabled, it uses RVISS as an independent
reference to check the simulated processor's architectural state.

## What CMake does

The prototype splits the build into two targets:

- [rtlsim](rtl-sim/CMakeLists.txt) builds the common models, services and
  session into an internal static library, `librtlsim.a`. It declares the
  dependencies selected by Kconfig, including SoftFloat and DRAMsim3.
- [ansercore](rtl-sim/platform/verilator/CMakeLists.txt) links that library
  with the Verilator model, runtime, platform adapter and DPI code.

With CMake, the executable inherits the library's required link dependencies.
That avoids duplicating flags, though it makes some of them less visible in
the executable's build file. Explicit GNU Make rules could also implement
this split.

Today the build still requires Verilator. For a future engine such as GSIM,
the aim is to change how we generate and drive the hardware model while
reusing the common C++ code and its build rules. The exact adapter and
linking mechanism will depend on the engine's interface.
