/*
 * SPDX-FileCopyrightText: 2026 ECOS Team <ecos-all@ict.ac.cn>
 *
 * SPDX-License-Identifier: MulanPSL-2.0
 */

#include "model/backend/exec.hpp"
#include "model/device/clint.hpp"

#include <array>
#include <iterator>

namespace backend {

namespace {

constexpr uint64_t ALL = UINT64_MAX;
constexpr unsigned ADDRESS_COUNT = 1u << 12;
constexpr unsigned CYCLE = 0xc00;
constexpr unsigned TIME = 0xc01;
constexpr unsigned PMPCFG0 = 0x3a0;
constexpr unsigned PMPADDR0 = 0x3b0;
constexpr unsigned PMP_CFG_WORDS = MMUParams::PMP_ENTRIES / 8;
constexpr unsigned PMP_ADDR_WORDS = MMUParams::PMP_ENTRIES;
constexpr uint64_t EPC_MASK = ~uint64_t{1};
constexpr uint64_t CYCLE_BIT = 1u << 0;
constexpr uint64_t TIME_BIT = 1u << 1;
constexpr uint64_t INSTRET_BIT = 1u << 2;
constexpr uint64_t COUNTER_MASK = CYCLE_BIT | TIME_BIT | INSTRET_BIT;
constexpr uint64_t INHIBIT_MASK = CYCLE_BIT | INSTRET_BIT;
constexpr uint64_t SSTATUS_WRITE = MSTATUS_SIE | MSTATUS_SPIE | MSTATUS_SPP |
                                   MSTATUS_FS | MSTATUS_SUM | MSTATUS_MXR;
constexpr uint64_t MSTATUS_WRITE = SSTATUS_WRITE | MSTATUS_MIE | MSTATUS_MPIE |
                                   MSTATUS_MPP | MSTATUS_MPRV | MSTATUS_TVM |
                                   MSTATUS_TW | MSTATUS_TSR;
constexpr uint64_t MEDELEG_MASK =
    (1ull << EXC_INST_MISALIGNED) | (1ull << EXC_INST_ACCESS) |
    (1ull << EXC_ILLEGAL) | (1ull << EXC_BREAKPOINT) |
    (1ull << EXC_LOAD_MISALIGNED) | (1ull << EXC_LOAD_ACCESS) |
    (1ull << EXC_STORE_MISALIGNED) | (1ull << EXC_STORE_ACCESS) |
    (1ull << EXC_ECALL_U) | (1ull << EXC_ECALL_S) | (1ull << EXC_INST_PAGE) |
    (1ull << EXC_LOAD_PAGE) | (1ull << EXC_STORE_PAGE);
constexpr uint64_t SIE_MASK = (1ull << SSI) | (1ull << STI) | (1ull << SEI);
constexpr uint64_t MIE_MASK =
    SIE_MASK | (1ull << MSI) | (1ull << MTI) | (1ull << MEI);

// A set/clear instruction selects only the bits named by rs1 or zimm.
struct CsrWrite {
  uint64_t value;
  uint64_t mask;

  uint64_t apply(uint64_t old) const { return (old & ~mask) | (value & mask); }
};

struct CsrDesc;
using Read = uint64_t (*)(const HartState &, const CsrDesc &);
using Write = void (*)(HartState &, const CsrDesc &, CsrWrite);
using Check = bool (*)(const HartState &, const CsrDesc &);

struct CsrDesc {
  unsigned addr;
  uint64_t Csr::*field = nullptr;
  uint64_t read_mask = ALL;
  uint64_t write_mask = ALL;
  Read read = nullptr;
  Write write = nullptr;
  Check check = nullptr;
  uint64_t reset_value = 0;

  uint64_t read_value(const HartState &hart) const {
    uint64_t value = 0;
    if (read)
      value = read(hart, *this);
    else if (field)
      value = hart.csr.*field;
    return value & read_mask;
  }

  void write_value(HartState &hart, CsrWrite update) const {
    update.mask &= write_mask;
    if (write)
      write(hart, *this, update);
    else if (field)
      hart.csr.*field = update.apply(hart.csr.*field);
  }
};

bool fp_enabled(const HartState &hart, const CsrDesc &) {
  return (hart.csr.mstatus & MSTATUS_FS) != 0;
}

void write_fp_field(HartState &hart, const CsrDesc &csr, CsrWrite update) {
  auto &field = hart.csr.*csr.field;
  field = update.apply(field);
  hart.csr.mstatus |= MSTATUS_FS_DIRTY;
}

uint64_t read_fcsr(const HartState &hart, const CsrDesc &) {
  return hart.csr.fcsr();
}

void write_fcsr(HartState &hart, const CsrDesc &, CsrWrite update) {
  uint64_t value = update.apply(hart.csr.fcsr());
  hart.csr.fflags = value & FLAGS_MASK;
  hart.csr.frm = (value >> ROUNDING_SHIFT) & ROUNDING_MASK;
  hart.csr.mstatus |= MSTATUS_FS_DIRTY;
}

uint64_t read_status(const HartState &hart, const CsrDesc &) {
  bool dirty = (hart.csr.mstatus & MSTATUS_FS) == MSTATUS_FS_DIRTY;
  return (hart.csr.mstatus & ~MSTATUS_SD) | (dirty ? MSTATUS_SD : 0);
}

void write_mstatus(HartState &hart, const CsrDesc &, CsrWrite update) {
  uint64_t old = hart.csr.mstatus;
  uint64_t value = update.apply(old);
  constexpr uint64_t RESERVED_MPP = 2ull << 11;
  if ((value & MSTATUS_MPP) == RESERVED_MPP) {
    value = (value & ~MSTATUS_MPP) | (old & MSTATUS_MPP);
  }
  hart.csr.mstatus = value;
}

constexpr uint64_t TVEC_MODE = 3;
constexpr uint64_t VECTORED = 1;

void write_tvec(HartState &hart, const CsrDesc &csr, CsrWrite update) {
  auto &slot = hart.csr.*csr.field;
  uint64_t value = update.apply(slot);
  if ((value & TVEC_MODE) > VECTORED)
    value = (value & ~TVEC_MODE) | (slot & TVEC_MODE);
  slot = value;
}

uint64_t read_sie(const HartState &hart, const CsrDesc &) {
  return hart.csr.mie & hart.csr.mideleg;
}

uint64_t read_mip(const HartState &hart, const CsrDesc &) { return hart.mip(); }
uint64_t read_sip(const HartState &hart, const CsrDesc &) {
  return hart.mip() & hart.csr.mideleg;
}

void write_delegated(HartState &hart, const CsrDesc &csr, CsrWrite update) {
  auto &slot = hart.csr.*csr.field;
  update.mask &= hart.csr.mideleg;
  slot = update.apply(slot);
}

bool satp_accessible(const HartState &hart, const CsrDesc &) {
  return hart.priv != 1 || !(hart.csr.mstatus & MSTATUS_TVM);
}

void write_satp(HartState &hart, const CsrDesc &, CsrWrite update) {
  constexpr uint64_t MODE = 0xfull << 60;
  constexpr uint64_t SV39 = 8ull << 60;
  constexpr uint64_t SV48 = 9ull << 60;
  uint64_t value = update.apply(hart.csr.satp);
  uint64_t mode = value & MODE;
  if (mode != 0 && mode != SV39 && mode != SV48) {
    return;
  }
  hart.csr.satp = value;
}

bool counter_accessible(const HartState &hart, const CsrDesc &csr) {
  if (hart.priv == 3)
    return true;
  uint64_t bit = 1ull << (csr.addr - CYCLE);
  return (hart.csr.mcounteren & bit) &&
         (hart.priv != 0 || (hart.csr.scounteren & bit));
}

uint64_t read_misa(const HartState &, const CsrDesc &) { return MISA; }

constexpr uint8_t PMP_LOCK = 0x80;
constexpr uint8_t PMP_MATCH = 0x18;
constexpr uint8_t PMP_TOR = 0x08;
constexpr uint8_t PMP_R = 1, PMP_W = 2, PMP_X = 4;
constexpr unsigned CFG_PER_WORD = sizeof(uint64_t);
constexpr uint64_t PMP_ADDR_MASK = (1ull << MMUParams::PMP_ADDR_BITS) - 1;

unsigned first_pmpcfg(unsigned addr) {
  return (addr - PMPCFG0) / 2 * CFG_PER_WORD;
}

uint64_t read_pmpcfg(const HartState &hart, const CsrDesc &csr) {
  return hart.csr.pmp_word(first_pmpcfg(csr.addr) / CFG_PER_WORD);
}

void write_pmpcfg(HartState &hart, const CsrDesc &csr, CsrWrite update) {
  unsigned first = first_pmpcfg(csr.addr);
  for (unsigned i = 0; i < CFG_PER_WORD; ++i) {
    auto &cfg = hart.csr.pmpcfg[first + i];
    if (cfg & PMP_LOCK)
      continue;
    CsrWrite byte{update.value >> (8 * i), (update.mask >> (8 * i)) & 0xff};
    cfg = byte.apply(cfg) & (PMP_LOCK | PMP_MATCH | PMP_R | PMP_W | PMP_X);
    if (!(cfg & PMP_R))
      cfg &= ~PMP_W;
  }
}

uint64_t read_pmpaddr(const HartState &hart, const CsrDesc &csr) {
  unsigned i = csr.addr - PMPADDR0;
  return hart.csr.pmpaddr[i];
}

void write_pmpaddr(HartState &hart, const CsrDesc &csr, CsrWrite update) {
  unsigned i = csr.addr - PMPADDR0;
  const auto &cfg = hart.csr.pmpcfg;
  if (cfg[i] & PMP_LOCK)
    return;
  // A locked TOR entry also locks the address that supplies its lower bound.
  if (i + 1 < std::size(cfg) &&
      (cfg[i + 1] & (PMP_LOCK | PMP_MATCH)) == (PMP_LOCK | PMP_TOR)) {
    return;
  }
  hart.csr.pmpaddr[i] = update.apply(hart.csr.pmpaddr[i]);
}

// Ordinary CSRs need only an address and a field. Add masks and callbacks for
// restricted fields, aliases, dynamic permissions, or device reads.
constexpr CsrDesc CSRS[] = {
    {0x001, &Csr::fflags, FLAGS_MASK, FLAGS_MASK, nullptr, write_fp_field,
     fp_enabled},
    {0x002, &Csr::frm, ROUNDING_MASK, ROUNDING_MASK, nullptr, write_fp_field,
     fp_enabled},
    {0x003, nullptr, 0xff, 0xff, read_fcsr, write_fcsr, fp_enabled},
    {0x100, &Csr::mstatus, SSTATUS_WRITE | MSTATUS_UXL | MSTATUS_SD,
     SSTATUS_WRITE, read_status},
    {0x104, &Csr::mie, SIE_MASK, SIE_MASK, read_sie, write_delegated},
    {0x105, &Csr::stvec, ALL, ALL, nullptr, write_tvec},
    {0x106, &Csr::scounteren, COUNTER_MASK, COUNTER_MASK},
    {0x140, &Csr::sscratch},
    {0x141, &Csr::sepc, EPC_MASK, EPC_MASK},
    {0x142, &Csr::scause},
    {0x143, &Csr::stval},
    {0x144, &Csr::mip, SIE_MASK, 1ull << SSI, read_sip, write_delegated},
    {0x180, &Csr::satp, ALL, ALL, nullptr, write_satp, satp_accessible},
    {0x300, &Csr::mstatus,
     MSTATUS_WRITE | MSTATUS_UXL | MSTATUS_SXL | MSTATUS_SD, MSTATUS_WRITE,
     read_status, write_mstatus, nullptr, MSTATUS_UXL | MSTATUS_SXL},
    {0x301, nullptr, ALL, 0, read_misa},
    {0x302, &Csr::medeleg, MEDELEG_MASK, MEDELEG_MASK},
    {0x303, &Csr::mideleg, SIE_MASK, SIE_MASK},
    {0x304, &Csr::mie, MIE_MASK, MIE_MASK},
    {0x305, &Csr::mtvec, ALL, ALL, nullptr, write_tvec},
    {0x306, &Csr::mcounteren, COUNTER_MASK, COUNTER_MASK},
    {0x320, &Csr::mcountinhibit, INHIBIT_MASK, INHIBIT_MASK},
    {0x340, &Csr::mscratch},
    {0x341, &Csr::mepc, EPC_MASK, EPC_MASK},
    {0x342, &Csr::mcause},
    {0x343, &Csr::mtval},
    {0x344, &Csr::mip, MIE_MASK, SIE_MASK, read_mip},
    {0xb00, &Csr::mcycle},
    {0xb02, &Csr::minstret},
    {CYCLE, &Csr::mcycle, ALL, 0, nullptr, nullptr, counter_accessible},
    {TIME, nullptr, ALL, 0, nullptr, nullptr, counter_accessible},
    {0xc02, &Csr::minstret, ALL, 0, nullptr, nullptr, counter_accessible},
    {0xf11},
    {0xf12},
    {0xf13},
    {0xf14},
    {0xf15}, // read-zero machine IDs
};

constexpr auto make_pmp_csrs() {
  std::array<CsrDesc, PMP_CFG_WORDS + PMP_ADDR_WORDS> entries{};
  for (unsigned i = 0; i < PMP_CFG_WORDS; ++i) {
    entries[i] = {PMPCFG0 + i * 2, nullptr,     ALL, ALL,
                  read_pmpcfg,     write_pmpcfg};
  }
  for (unsigned i = 0; i < PMP_ADDR_WORDS; ++i) {
    entries[PMP_CFG_WORDS + i] = {PMPADDR0 + i,  nullptr,      ALL,
                                  PMP_ADDR_MASK, read_pmpaddr, write_pmpaddr};
  }
  return entries;
}

constexpr auto PMP_CSRS = make_pmp_csrs();
constexpr auto CSR_MAP = [] {
  std::array<const CsrDesc *, ADDRESS_COUNT> map{};
  for (const auto &csr : CSRS)
    map[csr.addr] = &csr;
  for (const auto &csr : PMP_CSRS)
    map[csr.addr] = &csr;
  return map;
}();

static_assert(
    [] {
      unsigned count = 0;
      for (const auto *csr : CSR_MAP) {
        if (csr)
          ++count;
      }
      return count == std::size(CSRS) + PMP_CSRS.size();
    }(),
    "duplicate CSR address");

const CsrDesc *csr_lookup(const HartState &hart, uint64_t addr, bool writing) {
  if (addr >= CSR_MAP.size())
    return nullptr;
  const auto *csr = CSR_MAP[addr];
  if (!csr)
    return nullptr;
  // CSR[9:8] encodes the minimum privilege; CSR[11:10] == 3 is read-only.
  unsigned min_priv = (addr >> 8) & 3;
  bool read_only = (addr >> 10) == 3;
  if (hart.priv < min_priv || (writing && read_only))
    return nullptr;
  if (csr->check && !csr->check(hart, *csr))
    return nullptr;
  return csr;
}

} // namespace

void csr_init(HartState &hart) {
  for (const auto &csr : CSRS) {
    if (csr.reset_value)
      hart.csr.*csr.field = csr.reset_value;
  }
}

// This functional model counts one cycle per attempted step. Explicit CSR
// writes take precedence over increments, including writes of the same value.
void update_counters(HartState &hart, uint64_t inhibit,
                     const ExecResult &result) {
  if (!(inhibit & CYCLE_BIT) && !result.wrote_cycle)
    ++hart.csr.mcycle;
  if (!(inhibit & INSTRET_BIT) && !result.fault && !result.wrote_instret)
    ++hart.csr.minstret;
}

void fix_sd(HartState &hart) {
  if ((hart.csr.mstatus & MSTATUS_FS) == MSTATUS_FS_DIRTY) {
    hart.csr.mstatus |= MSTATUS_SD;
  } else {
    hart.csr.mstatus &= ~MSTATUS_SD;
  }
}

uint64_t raise_trap(HartState &hart, uint64_t cause, uint64_t tval) {
  uint64_t code = cause & ~INTERRUPT;
  uint64_t delegation =
      (cause & INTERRUPT) ? hart.csr.mideleg : hart.csr.medeleg;
  bool to_s = hart.priv <= 1 && code < 64 && ((delegation >> code) & 1ull) != 0;
  uint64_t status = hart.csr.mstatus;
  uint64_t vector = 0;
  if (to_s) {
    hart.csr.sepc = hart.pc & ~1ull;
    hart.csr.scause = cause;
    hart.csr.stval = tval;
    uint64_t spie = (status & MSTATUS_SIE) != 0 ? MSTATUS_SPIE : 0;
    status &= ~(MSTATUS_SPP | MSTATUS_SPIE | MSTATUS_SIE);
    if (hart.priv == 1) {
      status |= MSTATUS_SPP;
    }
    status |= spie;
    hart.priv = 1;
    vector = hart.csr.stvec;
  } else {
    hart.csr.mepc = hart.pc & ~1ull;
    hart.csr.mcause = cause;
    hart.csr.mtval = tval;
    uint64_t pie = (status & MSTATUS_MIE) != 0 ? MSTATUS_MPIE : 0;
    status &= ~(MSTATUS_MPP | MSTATUS_MPIE | MSTATUS_MIE);
    status |= (static_cast<uint64_t>(hart.priv) << 11) | pie;
    hart.priv = 3;
    vector = hart.csr.mtvec;
  }
  hart.csr.mstatus = status;
  bool vectored = (cause & INTERRUPT) && (vector & TVEC_MODE) == VECTORED;
  return (vector & ~TVEC_MODE) + (vectored ? 4 * code : 0);
}

ExecResult execute_csr(ExecContext &ctx, CsrOp op, bool imm) {
  HartState &hart = ctx.hart;
  const auto &operands = ctx.operands;
  bool writing = op == CsrOp::WRITE || operands.rs1 != 0;
  const CsrDesc *csr = csr_lookup(hart, operands.imm, writing);
  if (!csr)
    return exec_fault(EXC_ILLEGAL, ctx.inst);

  bool reading = op != CsrOp::WRITE || operands.rd != 0;
  uint64_t old = 0;
  if (reading)
    old = csr->addr == TIME ? ctx.clint.time() : csr->read_value(hart);
  if (writing) {
    uint64_t src = imm ? operands.rs1 : hart.gpr.read(operands.rs1);
    uint64_t mask = op == CsrOp::WRITE ? ALL : src;
    csr->write_value(hart, {op == CsrOp::CLEAR ? 0 : src, mask});
  }
  hart.gpr.write(operands.rd, old);
  ExecResult result;
  result.flush =
      writing && csr->addr >= PMPCFG0 && csr->addr < PMPADDR0 + PMP_ADDR_WORDS;
  result.wrote_cycle = writing && csr->field == &Csr::mcycle;
  result.wrote_instret = writing && csr->field == &Csr::minstret;
  return result;
}

} // namespace backend
