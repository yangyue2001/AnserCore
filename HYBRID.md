# Hybrid Simulation Prototype

This branch is a design example for [PR #28](https://github.com/Yakkhini/AnserCore/pull/28).
It combines an RTL frontend with a software execution backend and MMU.
The proposal is to **keep just as the command runner and give rtl-sim its
own build rules**. CMake and Ninja are one implementation of that proposal.

## 1. Motivation

The mainline build already supports incremental compilation. The question
is where to describe dependencies as the simulator grows.

In the original flow, the [Justfile](Justfile) assembled the source list,
compiler flags and libraries for Verilator. Verilator generated a Makefile
that built the executable. This works well when most sources belong to a
single simulator and nearly every configuration needs the same files.

The hybrid design changes that assumption. For example, replacing the
frontend's software MMU with RTL would remove its DPI adapter, but the
software backend would still need address translation for loads and stores.
A build rule that treats "MMU enabled" as a single switch would miss this
distinction. The rule should be visible next to the code that depends on it
and reusable by every simulator that hosts those models.

## 2. Architecture

The diagram groups components by responsibility. It is not a C++ ownership
tree: the MMU, for example, is shared code used by two callers.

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

[Session](rtl-sim/session/session.cpp) creates the services and makes the
session available before creating the platform, because reset can already
trigger DPI callbacks. Memory must be ready before DiffTest copies the
program image to the reference. In the main loop, Session advances the
platform by one tick, then invokes the active services' rising-edge handlers.

- **Platform** drives reset, clocking, model evaluation and waveforms.
  The [Verilator implementation](rtl-sim/platform/verilator/verilator.cpp)
  owns the generated model. Session talks to the [Platform interface](rtl-sim/platform/platform.hpp).
- **Services** manage simulation-wide tasks: memory, differential checking
  and LightSSS. The [service registry](rtl-sim/service/service.cpp) connects
  option parsing with service creation.
- **Models** implement instruction execution, address translation and
  device behavior. The [DPI adapters](rtl-sim/dpi_c) translate signals and
  callbacks into C++ calls. They are separate from the model algorithms.

Two paths illustrate what crosses that boundary:

```text
RTL fetch --> MMU DPI -------------------------+
                                               +--> Mmu::translate()
RTL --> backend DPI --> SoftBackend --> memory -+
                            |
                            +--> FP operations --> SoftFloat

DUT commit probes --> DiffTest --> compare with RVISS (optional)
```

SoftBackend executes instructions for the DUT. RVISS is a separately loaded
reference used to check architectural state. The simulator can run without it.

## 3. Build Requirements

The build has two kinds of work: generating the hardware model and building
the software that drives it. Editing a device model should not require the
developer to rerun Chisel. Changing the hardware configuration does require
regenerating the RTL and matching adapters.

```text
just setup     --> West: fetch pinned sources --> build and install libraries
               --> menuconfig: save .config

just compile   --> just sv: Mill + Chisel --> SoC SystemVerilog and probes
               --> just sim-build: CMake + Ninja
                         |
                         +-- rtlsim (librtlsim.a)
                         |     Session, services, software models
                         |
                         +-- ansercore (executable)
                               main, VerilatorPlatform, DPI, probes,
                               generated SoC model, runtime and FST tracing
                               + links rtlsim
```

The following decisions happen at different stages:

| Dependency | Selection rule | Where it matters |
| --- | --- | --- |
| SoftFloat | SoftBackend needs floating-point operations | Compile backend sources with its headers and link the archive |
| MMU model | SoftBackend **or** SoftMMU needs translation | Compile the implementation once into rtlsim |
| MMU DPI adapter | Only the frontend's SoftMMU uses this interface | Compile into the simulator executable |
| DRAMsim3 | Selected instead of simple memory | Keep the memory API and linked library consistent |
| RVISS | DiffTest enabled at runtime | Load the reference dynamically; no fixed link dependency |
| Verilator | Current simulation engine | Generate the model and compile its runtime, probes and trace support |

West pins revisions in [deps/west.yml](deps/west.yml). Installing a library
during setup does not mean every simulator configuration links it.

## 4. Design Considerations

### What if the rules stay in the Justfile?

We could keep calling Verilator's generated Makefile. The extra work in the
recipe would be deciding what to pass to it. Even for the MMU example,
the recipe would need two separate conditions. In pseudocode:

```text
if software_backend or software_mmu:
    add mmu.cpp to common sources

if software_mmu:
    add mmu_dpi.cpp to the engine adapter sources
```

A second engine could reuse the first list but might not use DPI at all.
Each engine would need the right subset of source files, include paths,
definitions and link flags. Copying the conditions into both recipes risks
drift. Sharing shell arrays avoids duplication, but then the shell code
must define how each group of sources exports its dependencies to callers.

That is the point at which I would give the common code a build target of
its own. The Justfile can still show exactly when we fetch dependencies,
generate RTL, build the simulator and launch it. The build system describes
which files and libraries each target needs.

### Why an internal static library?

The [rtlsim target](rtl-sim/CMakeLists.txt) gives Session, services and
models a single name that an executable can link. It is an internal build
boundary, not a new repository or a stable public ABI. The
[Verilator target](rtl-sim/platform/verilator/CMakeLists.txt) supplies the
platform implementation, generated model and DPI adapters. A second target
could link the same library when its configuration and ABI match.

This separation has limits today. CMake still configures the Verilator
subdirectory unconditionally, so configuring the project requires generated
RTL and Verilator. A static archive alone does not make the framework
independently runnable.

### Why try CMake, and what does it hide?

CMake lets us declare a dependency at the target that introduces it.
For example, `EMU_DRAMSIM3` changes declarations in
[shared headers](rtl-sim/service/memory/dram/dram.hpp). Making it public on
`rtlsim` keeps consumers consistent. In contrast, `EMU_TRACE_FST` is private
to the Verilator executable. The `verilate()` integration supplies generated
sources and runtime support, and Ninja executes the build graph.

The cost is that reading the executable's build file alone no longer reveals
all its flags. A reviewer can inspect the generated commands with
`ninja -C out/sim/gcc -t commands ansercore` for the GNU configuration.
That helps diagnose a build, but does not replace readable source rules.

An explicit GNU Makefile under `rtl-sim/` could provide the same target
boundary while retaining Verilator's native Make flow. We would then own
the rules for propagating common flags, tracking configuration changes and
linking the archive. The decision is whether CMake saves enough of that
work to justify its indirection.

## 5. Future Extensions

Only Verilator with SoftBackend and SoftMMU is implemented here. The next
steps below are design questions, not supported configurations.

- **RTL MMU.** Replace the fetch translation adapter while keeping the
  C++ translation model for SoftBackend. This tests whether the two
  dependencies above are really independent.
- **RTL backend.** Remove the software execution adapter and SoftFloat
  dependency when no model needs them. Check that the new commit probes
  still provide the state and timing expected by DiffTest.
- **Another engine, such as GSIM.** First establish its model input format,
  callback mechanism and clock semantics. Then implement a platform adapter
  and any required replacement for DPI. Verify reset ordering, device
  accesses and commit sampling before assuming the services are reusable.

A useful test of the design is whether adding another engine requires
changing the SoftFloat, MMU or memory selection rules. Ideally those rules
stay with the common library, and only model generation and integration
change.
