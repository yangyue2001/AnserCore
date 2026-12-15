# Hybrid Simulation Prototype

For [PR #28](https://github.com/Yakkhini/AnserCore/pull/28), I propose keeping
`just` as the command runner and giving `rtl-sim` its own build rules.
The goal is to define how to build the **common simulation environment once**,
then let each simulation engine supply its hardware model and adapter.

## 1. Motivation: who builds the simulator today?

Before this PR, we already had a build system. We used the one Verilator
generated for us:

```text
just compile
  |-- Mill / Chisel  -> SystemVerilog
  |-- shell recipe   -> collect RTL and C++ sources, flags and libraries
  |-- verilator      -> generate the C++ model and VTop.mk
  +-- make -f VTop.mk
        |-- compile the model and Verilator runtime
        |-- compile our simulator sources
        +-- link ansercore
```

This is a good fit for one Verilator executable. Make already tracks file
dependencies and supports incremental compilation. The limitation is that
the only build target tying our C++ code together belongs to Verilator.
If we want to run the same memory service and software backend with another
engine, what should we reuse from that flow?

We can call another tool from a Justfile. The harder part is deciding what
to pass to it. Consider the inputs a recipe would have to assemble as the
hardware and simulator configurations grow:

```text
# Illustrative recipe logic, not the current Justfile
if software_backend:
    common_sources += backend sources
    includes       += SoftFloat headers
    libraries      += SoftFloat
    definitions    += EMU_SOFT_BACKEND
if software_backend or software_mmu:
    common_sources += translation model
if dram == dramsim3:
    includes       += DRAMsim3 headers
    libraries      += DRAMsim3
    definitions    += EMU_DRAMSIM3

if engine == verilator:
    select DPI adapters, generated probes, runtime and trace options
    pass common inputs and Verilator inputs to the Verilator build
if engine == gsim:
    select the model format, callbacks and runtime required by GSIM
    pass common inputs and GSIM inputs to its build
```

We could share these lists in a shell script. But the script would still
need to keep sources, headers, definitions and link flags consistent across
consumers. For example, adding DRAMsim3 to a link command is insufficient
if the executable and the library see different declarations in
[dram.hpp](rtl-sim/service/memory/dram/dram.hpp).

This is where I would draw the line: **a recipe should say which build to
run; a build target should say what a component needs.** The configuration
choices remain, but each dependency has one place to be maintained.

## 2. Architecture: what can be shared?

There are two independent choices here. The **execution backend** runs
processor instructions (SoftBackend today, RTL later). The **simulation
engine** evaluates the hardware design (Verilator today, GSIM planned).
Changing the engine should not require rewriting instruction semantics.

```text
                              Session
                                 |
            +--------------------+--------------------+
            |                    |                    |
         Platform             Services              Models
            |                    |                    |
   VerilatorPlatform             +-- Memory           +-- SoftBackend
            |                    |   +-- Simple       |   +-- SoftFloat
        SoC model                |   +-- DRAMsim3     +-- MMU
            |                    +-- DiffTest         +-- Devices
       RTL frontend              |   +-- RVISS            +-- CLINT
                                 +-- LightSSS             +-- PLIC
                                                          +-- UART
```

This is a map of responsibilities. Simple memory and DRAMsim3 are
alternatives; RVISS is an optional reference, not the execution backend.

| Layer | Responsibility | What depends on the engine? |
| --- | --- | --- |
| [Session](rtl-sim/session/session.cpp) | Own the simulation lifecycle, advance one tick, invoke service callbacks and handle termination. | Calls the Platform interface rather than the generated model directly. |
| [Platform](rtl-sim/platform/platform.hpp) | Drive reset, clocks, model evaluation, tracing and shutdown. | The [Verilator implementation](rtl-sim/platform/verilator/verilator.cpp) owns the generated model. |
| [Services](rtl-sim/service/service.cpp) | Provide memory, differential checking and LightSSS support. | Timing, commit sampling and process cloning need a compatible platform. |
| [Models](rtl-sim/model) | Implement instruction execution, address translation and device behavior. | Model code should not need generated RTL headers. |
| [Adapters](rtl-sim/dpi_c) | Translate hardware requests and commit events into C++ calls. | The current path uses DPI; another engine may require a different bridge. |

For example, the frontend and backend use the same translation algorithm
through different entry points:

```text
RTL fetch  -> MMU DPI adapter ------+
                                    +--> Mmu::translate()
SoftBackend load/store -------------+
```

Replacing the frontend MMU removes the first path. It does not remove the
second. This is a concrete reason to separate a model from its adapter.

## 3. Build requirements: what belongs to each target?

The [Justfile](Justfile) keeps the workflow visible. Setup uses West to
fetch [pinned sources](deps/west.yml) and invokes each dependency's build.
`just compile` runs RTL generation followed by the simulator build.
`just sim-build` reuses existing RTL after C++ edits.

The prototype uses two CMake targets. The executable links the library;
the library does not compile the Verilator model.

```text
Kconfig -> .config                    Mill / Chisel
              |                            |
              v                            v
       common C++ sources          SoC SystemVerilog + probes
              |                            |
              v                            v
        librtlsim.a               Verilator model + runtime
              |                            |
              +------------+---------------+
                           |
             main + platform + DPI adapters
                           |
                           v
                       ansercore
```

| Decision | [Common library](rtl-sim/CMakeLists.txt) | [Verilator executable](rtl-sim/platform/verilator/CMakeLists.txt) |
| --- | --- | --- |
| SoftBackend | Compile the execution model and declare the SoftFloat dependency. | Include the backend DPI adapter. |
| Translation | Compile the MMU model once if either software consumer needs it. | Include the MMU DPI adapter only for SoftMMU. |
| Memory | Select the memory API and, for DRAMsim3, its headers and archive. | Use the same API as the library. |
| DiffTest | Compare architectural state and load [RVISS](rtl-sim/service/difftest/ref/ref.cpp) at runtime when requested. | Compile commit probes and forward events. |
| Waveforms | No FST implementation required. | Enable FST in both the model and platform adapter. |

## 4. Design considerations: why a library and a build system?

An internal static library gives the engine a concrete input: link
`rtlsim` instead of reconstructing the source list for Session, services
and models. It needs no separate repository or system installation.
Different engines can reuse the same archive when the ABI, toolchain and
configuration match. Otherwise they can still reuse the same build rules.

The archive alone is not enough. It does not package SoftFloat or DRAMsim3
inside it, or tell a consumer which macros affect public headers. The final
link still has to resolve those libraries. A project-owned build target
can carry those requirements alongside the archive.

**Why CMake here?** The executable declares `target_link_libraries(ansercore PRIVATE rtlsim)`. CMake carries the required libraries to the final link
and propagates public definitions such as `EMU_DRAMSIM3`. The Verilator
target keeps `EMU_TRACE_FST` private and uses `verilate()` for generated
sources and runtime support. Ninja executes the resulting build graph.

**What becomes less explicit?** Reading the executable's build file alone
does not reveal every compiler flag. We can keep the public settings small,
document why each one crosses the boundary, and inspect the generated
commands with `ninja -C out/sim/gcc -t commands ansercore` for the GNU
configuration. The prototype still collects some sources by directory;
explicit source lists are another option if reviewability matters more
than automatic discovery.

An explicit GNU Makefile under `rtl-sim/` could also build the archive and
retain Verilator's native Make flow. We would maintain the shared compile
and link settings ourselves. I favor giving these rules a home in
`rtl-sim` either way. Whether CMake is worth the extra indirection is a
separate decision.

## 5. Planned extensions: changing hardware and simulation engines

The prototype runs with SoftBackend, SoftMMU and Verilator. The following
are planned changes, not combinations that can be selected and run today.

### Move execution and translation into RTL

| Change | Remove from the software build | Keep |
| --- | --- | --- |
| RTL MMU with SoftBackend | Frontend MMU DPI adapter | Translation model for software loads and stores |
| RTL backend with SoftMMU | Software execution model, backend adapter and its SoftFloat dependency | Translation model and frontend MMU adapter |
| Both in RTL | Both software adapters and the translation model if unused | Session, memory, devices and differential checking |

Each transition must also change the Chisel design. Replacing SoftBackend
requires validating the RTL commit signals used by DiffTest, not just
removing C++ files.

### Support a second simulation engine

The proposed build selects one engine path for a given configuration.
The two paths below show alternatives, not two engines running together.

```text
                       Common C++ build
                              |
                         librtlsim.a
                       /              \
                      /                \
    Verilator path (current)         GSIM path (planned)
    ------------------------         -------------------
    SystemVerilog from Chisel        Accepted design input
    Verilator model + runtime        GSIM model + runtime
    Platform + DPI adapters          Platform + callback adapters
                 |                               |
                 v                               v
       Link with rtlsim                Integrate with rtlsim
                 |                               |
                 v                               v
       Verilator simulator             GSIM simulator
```

Today CMake always enters the Verilator subdirectory, so configuration
still requires Verilator and generated RTL. The next step would be to
select an engine before loading its build rules. Only that engine should
require its own tools, input format and generated files.

For GSIM, we first need to verify the model input format and whether its
runtime can link a host C++ library directly. If it cannot, the adapter
must use the integration mechanism GSIM provides. We also need to validate
reset callbacks, clock ordering, memory responses and commit sampling.

The test for this design is specific: **can we add the GSIM path without
copying the SoftFloat, translation and memory selection rules into a
second recipe?** That is the benefit I want from a dedicated build system.
