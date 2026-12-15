# Hybrid simulation: where should the build rules live?

This branch is a prototype for [PR #28](https://github.com/Yakkhini/AnserCore/pull/28).
The question is whether `rtl-sim` should own the build rules for its models
and services, while `just` continues to expose the commands developers use.

The existing Verilator and Make flow already supports incremental builds.
What changes in this prototype is that several C++ models share dependencies
that have little to do with how Verilator generates the RTL model.

## How the simulator runs

[Session](rtl-sim/session/session.cpp) owns the simulation loop. Each iteration
advances the [Platform](rtl-sim/platform/platform.hpp) by one tick and then
calls the services' rising-edge handlers. During a tick, the RTL can call
back into C++ through DPI.

```text
Session
  |
  +-- Platform::tick()
  |     |
  |     +-- VerilatorPlatform evaluates the SoC (RTL frontend)
  |           |
  |           +-- execution requests ---- DPI --> SoftBackend
  |           +-- fetch translation ----- DPI --> SoftMMU
  |           +-- AXI memory requests --- DPI --> memory service
  |           +-- commit probes --------- DPI --> DiffTest
  |
  +-- service callbacks
```

SoftBackend executes instructions. When DiffTest is enabled, it compares
the DUT against a separately loaded RVISS reference. RVISS does not execute
instructions on behalf of the frontend.

The distinction matters for reuse. A different simulator would need to
implement clocking, reset and tracing, and might need a different way to
call the software models. The instruction semantics, address translation
and device behavior should not have to change with that interface.

## How the build follows those boundaries

The [Justfile](Justfile) coordinates dependency setup, RTL generation and
the simulator build. West pins third-party sources. Mill runs Chisel to
produce SystemVerilog and probes. CMake reads the Kconfig selections from
`.config` and describes two targets for Ninja to build:

```text
ansercore (executable)
  |
  +-- main.cpp, VerilatorPlatform, DPI adapters
  +-- generated SoC model, probes, Verilator runtime and FST tracing
  |
  +-- rtlsim (internal static library)
        |
        +-- Session and services, including optional RVISS comparison
        +-- CLINT, PLIC and UART models
        +-- SoftBackend ---------> Berkeley SoftFloat
        +-- translation model <--- used by SoftBackend and SoftMMU
        +-- memory service ------> simple memory or DRAMsim3
```

Two examples explain why the targets are separate:

- **Address translation.** SoftBackend translates loads and stores even
  though the frontend has its own translation interface. The
  [library rules](rtl-sim/CMakeLists.txt) compile the shared translation
  model once if either consumer needs it. The
  [Verilator rules](rtl-sim/platform/verilator/CMakeLists.txt) include
  `mmu_dpi.cpp` only for the frontend's software MMU.
- **External libraries.** SoftFloat is a link dependency of SoftBackend.
  DRAMsim3 is needed only for the timing memory backend. RVISS is selected
  at runtime through [the reference loader](rtl-sim/service/difftest/ref/ref.cpp).
  These decisions belong with the models and services, not in the command
  that invokes Verilator.

## Why try CMake?

CMake lets the executable link against `rtlsim` without repeating the
library's include paths, feature definitions and link dependencies in the
Verilator recipe. Its `verilate()` integration also tracks the generated
model sources and runtime. Ninja executes the resulting build graph.

The trade-off is visibility. For example, `EMU_DRAMSIM3` is public because
it changes declarations in shared headers. The executable inherits that
definition even though its own build file never mentions it. By contrast,
`EMU_TRACE_FST` stays private to the Verilator target. To inspect the
actual compiler and linker commands for the GNU configuration, use
`ninja -C out/sim/gcc -t commands ansercore`.

The same separation could be implemented with explicit GNU Make rules.
The review question is whether CMake's dependency handling is worth the
extra indirection for these two targets.

Only Verilator with SoftBackend and SoftMMU is implemented here. Configuring
the project still requires generated RTL and Verilator. A second engine
such as GSIM would test which interfaces are actually reusable; this
prototype does not assume it supports the same DPI callbacks.
