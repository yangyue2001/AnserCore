# Hybrid Simulation Prototype

## 1. Why move build rules out of the Justfile?

The [Justfile](Justfile) is a good place to describe the workflow:
`just setup` prepares dependencies and configuration, `just sv` generates
RTL, and `just compile` builds the simulator. I want to keep those steps
explicit and keep using `just` as the command runner.

Before [PR #28](https://github.com/Yakkhini/AnserCore/pull/28), Verilator
generated a Makefile that compiled the RTL model, the Verilator runtime
and our C++ sources into one executable. That flow already supported
incremental compilation. The part left to the Justfile was deciding
**which sources, flags and libraries to pass to Verilator**.

With a hybrid simulator, those decisions start to dominate the recipe.
Selecting SoftBackend adds instruction implementations, SoftFloat headers
and a link dependency. Selecting DRAMsim3 changes both the memory API and
the library to link. Switching the frontend MMU to RTL would remove a DPI
adapter but leave the translation code in use by SoftBackend.

We can express all of this with shell conditionals and lists. But then the
Justfile is taking on the work of a build system. `just` can order recipes;
it does not model a C++ library and the compile and link requirements its
consumers must share. A second simulator would need those same decisions,
even if it never invokes Verilator or uses its generated Makefile.

The proposal is to give `rtl-sim` its own build rules. A recipe selects the
workflow. Each build target declares what it needs.

## 2. How the hybrid simulator works

### Software architecture

The prototype combines an RTL frontend with C++ models of hardware that
is not yet implemented in RTL. The diagram groups components by their role
in a simulation run.

```text
                              Session
                                 |
            +--------------------+--------------------+
            |                    |                    |
         Platform             Services              Models
            |                    |                    |
   VerilatorPlatform             +-- Memory           +-- SoftBackend
            |                    |   (Simple or       |   +-- SoftFloat
        SoC model                |    DRAMsim3)       +-- SoftMMU
            |                    +-- DiffTest         +-- Devices
       RTL frontend              |   +-- RVISS            +-- CLINT
                                 +-- LightSSS             +-- PLIC
                                                          +-- UART
```

- **[Session](rtl-sim/session/session.cpp)** coordinates one run. It brings
  the components up in order, drives the main loop, monitors progress and
  shuts everything down on completion or error.
- **[Platform](rtl-sim/platform/platform.hpp)** abstracts the simulation
  engine. Session asks it to advance one tick without knowing how to
  evaluate a generated model. The Verilator implementation handles clock
  edges, reset, evaluation and waveform tracing.
- **[Models](rtl-sim/model)** stand in for hardware. SoftBackend executes
  instructions, SoftMMU translates addresses and checks permissions, and
  the device models implement timer, interrupt and UART behavior. Each can
  be replaced by its RTL counterpart as the design matures.
- **[Services](rtl-sim/service/service.cpp)** support the simulation itself.
  Memory loads the program and serves memory requests, DiffTest checks
  architectural state, and LightSSS supports debugging. These facilities
  remain useful even when the processor is entirely RTL.

Consider an instruction fetch. Today the RTL frontend calls SoftMMU
through DPI to translate the fetch address. On an instruction cache miss,
the memory service supplies the requested cache line over AXI. Once the
frontend has an RTL MMU, it can perform the translation in hardware and
drop that DPI call. The same memory service can still handle the refill.

### What happens during a run?

Session prepares the services and models before the platform resets the
SoC, because reset itself can trigger [DPI callbacks](rtl-sim/dpi_c).
In the main loop, each tick evaluates the low and high clock phases.
The following shows representative interactions, not a single-cycle
schedule:

```text
Session -> Platform::tick() -> Verilator evaluates the SoC
                                 |
                                 +-- fetch translation -> DPI -> SoftMMU
                                 +-- instruction fetch -> AXI -> memory service
                                 +-- PC + instruction  -> DPI -> SoftBackend
                                 |                              |
                                 |                  loads/stores or MMIO
                                 |                              |
                                 |                      memory or devices
                                 +-- commit probes -> DiffTest -> RVISS (optional)

Session -> service callbacks -> check progress and termination -> next tick
```

For a taken branch, SoftBackend returns a redirect and target PC to the
RTL frontend. For a store to the UART, it calls the UART model instead of
writing RAM. These interactions explain why the hardware models need a
bridge to the RTL, while the simulation loop only needs the Platform API.

## 3. What a dedicated build system provides

The useful boundary is between code that describes the simulated system
and code that drives a particular engine. In this prototype, CMake defines
two targets and Ninja builds them:

```text
 [Session + Services + Models]         [Chisel-generated RTL and probes]
              |                                        |
              v                                        v
     rtlsim (librtlsim.a)               Verilator model and runtime
              |                                        |
              +-------------------+--------------------+
                                  |
                   main + Platform + DPI adapters
                                  |
                                  v
                        ansercore executable
```

The [common library](rtl-sim/CMakeLists.txt) owns the software models and
their dependencies. The [Verilator target](rtl-sim/platform/verilator/CMakeLists.txt)
owns the generated model, DPI adapters, probes and tracing. Both read the
same Kconfig selections. For example, these rules answer two different
questions:

```cmake
# Does any software component need address translation?
if(CONFIG_BACKEND STREQUAL "soft" OR CONFIG_MMU STREQUAL "soft")
    target_sources(rtlsim PRIVATE model/mmu/mmu.cpp)
endif()

# Does the RTL frontend need a DPI bridge to that model?
if(CONFIG_MMU STREQUAL "soft")
    target_sources(ansercore PRIVATE "${sim}/dpi_c/mmu_dpi.cpp")
endif()
```

The executable links the common target with
`target_link_libraries(ansercore PRIVATE rtlsim)`. CMake carries required
libraries such as SoftFloat through to the final link. It also propagates
`EMU_DRAMSIM3` because the definition affects shared headers, while FST
tracing stays private to the Verilator target.

That propagation saves us from maintaining a second list of flags, but it
also means the executable's build file alone does not show every flag.
For the GNU configuration, `ninja -C out/sim/gcc -t commands ansercore`
shows the resulting commands. Explicit GNU Make rules could implement the
same separation; CMake is the approach being evaluated here.

### Adding another simulation engine

The current build requires Verilator, SoftBackend and SoftMMU. As the RTL
backend and MMU become available, we can retire their software adapters
and remove model dependencies when the last consumer disappears.

Supporting another engine such as GSIM is a separate change. The plan is
to select the engine before loading its build rules:

```text
                    Common rtlsim target
                      /               \
        Verilator (current)         GSIM (planned)
        RTL model + runtime         Engine-specific model + runtime
        Platform + DPI adapters     Platform + callback adapters
```

Each path would generate or compile the hardware model in the format its
engine accepts, then connect it to the common environment. Where the host
ABI and build settings match, both could link the same static archive.
Otherwise they could reuse the build rules and compile separate variants.
GSIM's input format, callback timing and linking interface still need to
be verified.

The goal is to add an engine without teaching its build recipe how to
select SoftFloat, share the MMU model or configure DRAMsim3 all over again.
