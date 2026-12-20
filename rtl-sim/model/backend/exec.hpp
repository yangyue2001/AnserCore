/*
 * SPDX-FileCopyrightText: 2026 ECOS Team <ecos-all@ict.ac.cn>
 *
 * SPDX-License-Identifier: MulanPSL-2.0
 */

#pragma once

#include "model/backend/backend.hpp"

namespace backend {

constexpr uint64_t EXC_INST_MISALIGNED = 0;
constexpr uint64_t EXC_INST_ACCESS = 1;
constexpr uint64_t EXC_ILLEGAL = 2;
constexpr uint64_t EXC_BREAKPOINT = 3;
constexpr uint64_t EXC_LOAD_MISALIGNED = 4;
constexpr uint64_t EXC_LOAD_ACCESS = 5;
constexpr uint64_t EXC_STORE_MISALIGNED = 6;
constexpr uint64_t EXC_STORE_ACCESS = 7;
constexpr uint64_t EXC_ECALL_U = 8;
constexpr uint64_t EXC_ECALL_S = 9;
constexpr uint64_t EXC_ECALL_M = 11;
constexpr uint64_t EXC_INST_PAGE = 12;
constexpr uint64_t EXC_LOAD_PAGE = 13;
constexpr uint64_t EXC_STORE_PAGE = 15;

constexpr uint64_t INTERRUPT = 1ull << 63;
enum Irq : unsigned { SSI = 1, MSI = 3, STI = 5, MTI = 7, SEI = 9, MEI = 11 };

constexpr uint64_t MSTATUS_SIE = 1ull << 1;
constexpr uint64_t MSTATUS_MIE = 1ull << 3;
constexpr uint64_t MSTATUS_SPIE = 1ull << 5;
constexpr uint64_t MSTATUS_MPIE = 1ull << 7;
constexpr uint64_t MSTATUS_SPP = 1ull << 8;
constexpr uint64_t MSTATUS_MPP = 3ull << 11;
constexpr uint64_t MSTATUS_FS = 3ull << 13;
constexpr uint64_t MSTATUS_FS_DIRTY = 3ull << 13;
constexpr uint64_t MSTATUS_MPRV = 1ull << 17;
constexpr uint64_t MSTATUS_SUM = 1ull << 18;
constexpr uint64_t MSTATUS_MXR = 1ull << 19;
constexpr uint64_t MSTATUS_TVM = 1ull << 20;
constexpr uint64_t MSTATUS_TW = 1ull << 21;
constexpr uint64_t MSTATUS_TSR = 1ull << 22;
constexpr uint64_t MSTATUS_UXL = 2ull << 32;
constexpr uint64_t MSTATUS_SXL = 2ull << 34;
constexpr uint64_t MSTATUS_SD = 1ull << 63;

constexpr uint64_t MISA = (2ull << 62) | (1ull << 0) | (1ull << 2) |
                          (1ull << 3) | (1ull << 5) | (1ull << 8) |
                          (1ull << 12) | (1ull << 18) | (1ull << 20);

struct Operands {
  uint8_t rd;
  uint8_t rs1;
  uint8_t rs2;
  uint8_t rs3;
  uint8_t rm;
  uint64_t imm;
};

// What one instruction did. step() applies it: a fault becomes the trap,
// taken selects target as the next pc, and mmio means a device was touched.
struct ExecResult {
  bool fault = false;
  uint64_t cause = 0;
  uint64_t tval = 0;
  bool taken = false;
  uint64_t target = 0;
  bool mmio = false;
  bool fencei = false;
  bool flush = false;
  bool wrote_cycle = false;
  bool wrote_instret = false;
};

inline ExecResult exec_fault(uint64_t cause, uint64_t tval) {
  ExecResult result;
  result.fault = true;
  result.cause = cause;
  result.tval = tval;
  return result;
}

inline ExecResult exec_branch(bool taken, uint64_t target) {
  ExecResult result;
  result.taken = taken;
  result.target = target;
  return result;
}

// Inputs for one instruction. inst is the widened encoding. len is 2 or 4.
struct ExecContext {
  HartState &hart;
  MemoryService &memory;
  const SoftMMU &mmu;
  SoftCLINT &clint;
  SoftPLIC &plic;
  SoftUART &uart;
  uint32_t inst = 0;
  unsigned len = 0;
  Operands operands{};
};

using Execute = ExecResult (*)(ExecContext &ctx);
Execute decode(uint32_t inst, Operands &operands);
// Low two bits not 11: expand a legal RVC parcel into `widened` and return 2.
// A 32-bit encoding is copied through and returns 4. Reserved parcels return 0.
int widen(uint32_t inst, uint32_t *widened);

// Writes epc, cause, tval, and privilege. Returns the handler pc.
uint64_t raise_trap(HartState &hart, uint64_t cause, uint64_t tval);
void fix_sd(HartState &hart);
void update_counters(HartState &hart, uint64_t inhibit,
                     const ExecResult &result);

enum class CsrOp { WRITE, SET, CLEAR };
void csr_init(HartState &hart);
ExecResult execute_csr(ExecContext &ctx, CsrOp op, bool imm);

// Data access translates and checks PMP before touching RAM or a device.
ExecResult load_data(ExecContext &ctx, uint64_t addr, unsigned size,
                     uint64_t *value);
ExecResult store_data(ExecContext &ctx, uint64_t addr, unsigned size,
                      uint64_t value);

// Atomics resolve a RAM address before either half of a read-modify-write.
ExecResult atomic_address(ExecContext &ctx, uint64_t addr, unsigned size,
                          bool store, uint64_t *pa);
uint64_t read_ram(const MemoryService &ram, uint64_t pa, unsigned size);
void write_ram(MemoryService &ram, uint64_t pa, unsigned size, uint64_t data);

} // namespace backend
