# Hybrid simulation prototype for PR #28

This branch exercises the proposed build layout with an RTL frontend, a
software execution backend and MMU, and CLINT, PLIC and UART models. RVISS
is an optional differential reference, not the execution backend.

## Reproduce

In the project development shell on Linux x86-64, run `just setup`.
Select GNU, Simple memory, SoftBackend and SoftMMU. Only the software
backend and MMU are implemented in this prototype. Then run:

```sh
just compile
```

For a small UART test, use RISC-V GNU binutils on the host:

```sh
riscv64-linux-gnu-as -march=rv64gc rtl-sim/examples/softfloat.S -o out/softfloat.o
riscv64-linux-gnu-ld -Ttext=0x80000000 out/softfloat.o -o out/softfloat.elf
riscv64-linux-gnu-objcopy -O binary out/softfloat.elf out/softfloat.bin
install/bin/ansercore --image=out/softfloat.bin
```

The program prints P on success or F on failure, then loops. Stop with Ctrl-C.
To compare against a compatible RVISS reference, append
`--difftest --difftest-ref=/path/to/librviss_ref.so`. The reference library
is not bundled. See rtl-sim/service/difftest/ref/ref.cpp for the required ABI.

## What to review

- Justfile runs Mill to emit SoC RTL and DiffTest probes. After C++ edits,
  `just sim-build` reuses the generated RTL.
- rtl-sim/CMakeLists.txt builds the session, services and device models.
  SoftBackend needs SoftFloat and shares the translation model with SoftMMU.
  The memory backend determines whether DRAMsim3 is linked.
- rtl-sim/platform/verilator/CMakeLists.txt owns the generated model, DPI
  adapters, probe source and tracing. The final executable links rtlsim.

For the GNU configuration, inspect the actual commands with
`ninja -C out/sim/gcc -t commands ansercore`. To review the build changes
separately from the model code, run:

```sh
git diff cf8e5d8 HEAD -- Justfile Kconfig deps/west.yml build.mill rtl-sim/CMakeLists.txt rtl-sim/platform/verilator/CMakeLists.txt
```
