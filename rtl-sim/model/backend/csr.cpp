// SPDX-FileCopyrightText: 2026 ECOS Team <ecos-all@ict.ac.cn>
//
// SPDX-License-Identifier: MulanPSL-2.0

#include "model/backend/exec.hpp"

#include <array>
#include <iterator>

#include "model/device/devices.hpp"

namespace {

constexpr uint64_t kAll = UINT64_MAX;
constexpr unsigned kAddressCount = 1u << 12;
constexpr unsigned kCycle = 0xc00;
constexpr unsigned kTime = 0xc01;
constexpr unsigned kPmpcfg0 = 0x3a0;
constexpr unsigned kPmpaddr0 = 0x3b0;
constexpr unsigned kPmpCfgWords = 8;  // RV64 pmpcfg0, 2, ..., 14.
constexpr unsigned kPmpAddrWords = 64;
constexpr uint64_t kEpcMask = ~uint64_t{1};
constexpr uint64_t kCycleBit = 1u << 0;
constexpr uint64_t kTimeBit = 1u << 1;
constexpr uint64_t kInstretBit = 1u << 2;
constexpr uint64_t kCounterMask = kCycleBit | kTimeBit | kInstretBit;
constexpr uint64_t kInhibitMask = kCycleBit | kInstretBit;
constexpr uint64_t kSstatusWrite = kMstatusSie | kMstatusSpie | kMstatusSpp |
                                   kMstatusFs | kMstatusSum | kMstatusMxr;
constexpr uint64_t kMstatusWrite = kSstatusWrite | kMstatusMie | kMstatusMpie |
                                   kMstatusMpp | kMstatusMprv | kMstatusTvm |
                                   kMstatusTw | kMstatusTsr;
constexpr uint64_t kMedelegMask =
    (1ull << kExcInstMisaligned) | (1ull << kExcInstAccess) |
    (1ull << kExcIllegal) | (1ull << kExcBreakpoint) |
    (1ull << kExcLoadMisaligned) | (1ull << kExcLoadAccess) |
    (1ull << kExcStoreMisaligned) | (1ull << kExcStoreAccess) |
    (1ull << kExcEcallU) | (1ull << kExcEcallS) | (1ull << kExcInstPage) |
    (1ull << kExcLoadPage) | (1ull << kExcStorePage);
constexpr uint64_t kSieMask = (1ull << kSsi) | (1ull << kSti) | (1ull << kSei);
constexpr uint64_t kMieMask = kSieMask | (1ull << kMsi) | (1ull << kMti) | (1ull << kMei);

// A set/clear instruction selects only the bits named by rs1 or zimm.
struct CsrWrite {
  uint64_t value;
  uint64_t mask;

  uint64_t apply(uint64_t old) const { return (old & ~mask) | (value & mask); }
};

struct CsrDesc;
using Read = uint64_t (*)(const IdealHart&, const CsrDesc&);
using Write = void (*)(IdealHart&, const CsrDesc&, CsrWrite);
using Check = bool (*)(const IdealHart&, const CsrDesc&);

struct CsrDesc {
  unsigned addr;
  uint64_t Csr::*field = nullptr;
  uint64_t read_mask = kAll;
  uint64_t write_mask = kAll;
  Read read = nullptr;
  Write write = nullptr;
  Check check = nullptr;
  bool mmio = false;
  uint64_t reset_value = 0;

  uint64_t read_value(const IdealHart& hart) const {
    uint64_t value = 0;
    if (read) value = read(hart, *this);
    else if (field) value = hart.csr.*field;
    return value & read_mask;
  }

  void write_value(IdealHart& hart, CsrWrite update) const {
    update.mask &= write_mask;
    if (write) write(hart, *this, update);
    else if (field) hart.csr.*field = update.apply(hart.csr.*field);
  }
};

bool fp_enabled(const IdealHart& hart, const CsrDesc&) {
  return (hart.csr.mstatus & kMstatusFs) != 0;
}

void write_fp_field(IdealHart& hart, const CsrDesc& csr, CsrWrite update) {
  auto& field = hart.csr.*csr.field;
  field = update.apply(field);
  hart.csr.mstatus |= kMstatusFsDirty;
}

uint64_t read_fcsr(const IdealHart& hart, const CsrDesc&) { return hart.csr.fcsr(); }

void write_fcsr(IdealHart& hart, const CsrDesc&, CsrWrite update) {
  const uint64_t value = update.apply(hart.csr.fcsr());
  hart.csr.fflags = value & kFlagsMask;
  hart.csr.frm = (value >> kRoundingShift) & kRoundingMask;
  hart.csr.mstatus |= kMstatusFsDirty;
}

uint64_t read_status(const IdealHart& hart, const CsrDesc&) {
  const bool dirty = (hart.csr.mstatus & kMstatusFs) == kMstatusFsDirty;
  return (hart.csr.mstatus & ~kMstatusSd) | (dirty ? kMstatusSd : 0);
}

void write_mstatus(IdealHart& hart, const CsrDesc&, CsrWrite update) {
  const uint64_t old = hart.csr.mstatus;
  uint64_t value = update.apply(old);
  constexpr uint64_t kReservedMpp = 2ull << 11;
  if ((value & kMstatusMpp) == kReservedMpp) {
    value = (value & ~kMstatusMpp) | (old & kMstatusMpp);
  }
  hart.csr.mstatus = value;
}

constexpr uint64_t kTvecMode = 3;
constexpr uint64_t kVectored = 1;

void write_tvec(IdealHart& hart, const CsrDesc& csr, CsrWrite update) {
  auto& slot = hart.csr.*csr.field;
  uint64_t value = update.apply(slot);
  if ((value & kTvecMode) > kVectored) value = (value & ~kTvecMode) | (slot & kTvecMode);
  slot = value;
}

uint64_t read_sie(const IdealHart& hart, const CsrDesc&) {
  return hart.csr.mie & hart.csr.mideleg;
}

uint64_t read_mip(const IdealHart& hart, const CsrDesc&) { return hart.mip(); }
uint64_t read_sip(const IdealHart& hart, const CsrDesc&) { return hart.mip() & hart.csr.mideleg; }

void write_delegated(IdealHart& hart, const CsrDesc& csr, CsrWrite update) {
  auto& slot = hart.csr.*csr.field;
  update.mask &= hart.csr.mideleg;
  slot = update.apply(slot);
}

bool satp_accessible(const IdealHart& hart, const CsrDesc&) {
  return hart.priv != 1 || !(hart.csr.mstatus & kMstatusTvm);
}

void write_satp(IdealHart& hart, const CsrDesc&, CsrWrite update) {
  constexpr uint64_t kMode = 0xfull << 60;
  constexpr uint64_t kSv39 = 8ull << 60;
  constexpr uint64_t kSv48 = 9ull << 60;
  uint64_t value = update.apply(hart.csr.satp);
  const uint64_t mode = value & kMode;
  if (mode != 0 && mode != kSv39 && mode != kSv48) {
    value = (value & ~kMode) | (hart.csr.satp & kMode);
  }
  hart.csr.satp = value;
}

bool counter_accessible(const IdealHart& hart, const CsrDesc& csr) {
  if (hart.priv == 3) return true;
  const uint64_t bit = 1ull << (csr.addr - kCycle);
  return (hart.csr.mcounteren & bit) && (hart.priv != 0 || (hart.csr.scounteren & bit));
}

uint64_t read_time(const IdealHart&, const CsrDesc&) { return devices().clint.time(); }
uint64_t read_misa(const IdealHart&, const CsrDesc&) { return kMisa; }

constexpr uint8_t kPmpLock = 0x80;
constexpr uint8_t kPmpMatch = 0x18;
constexpr uint8_t kPmpTor = 0x08;
constexpr uint8_t kPmpR = 1, kPmpW = 2, kPmpX = 4;
constexpr unsigned kCfgPerWord = sizeof(uint64_t);
constexpr uint64_t kPmpAddrMask = (1ull << 54) - 1;

unsigned first_pmpcfg(unsigned addr) { return (addr - kPmpcfg0) / 2 * kCfgPerWord; }

uint64_t read_pmpcfg(const IdealHart& hart, const CsrDesc& csr) {
  const unsigned first = first_pmpcfg(csr.addr);
  uint64_t value = 0;
  for (unsigned i = 0; i < kCfgPerWord && first + i < std::size(hart.csr.pmpcfg); ++i) {
    value |= uint64_t{hart.csr.pmpcfg[first + i]} << (8 * i);
  }
  return value;
}

void write_pmpcfg(IdealHart& hart, const CsrDesc& csr, CsrWrite update) {
  const unsigned first = first_pmpcfg(csr.addr);
  for (unsigned i = 0; i < kCfgPerWord && first + i < std::size(hart.csr.pmpcfg); ++i) {
    auto& cfg = hart.csr.pmpcfg[first + i];
    if (cfg & kPmpLock) continue;
    const CsrWrite byte{update.value >> (8 * i), (update.mask >> (8 * i)) & 0xff};
    cfg = byte.apply(cfg) & (kPmpLock | kPmpMatch | kPmpR | kPmpW | kPmpX);
    if (!(cfg & kPmpR)) cfg &= ~kPmpW;
  }
}

uint64_t read_pmpaddr(const IdealHart& hart, const CsrDesc& csr) {
  const unsigned i = csr.addr - kPmpaddr0;
  return i < std::size(hart.csr.pmpaddr) ? hart.csr.pmpaddr[i] : 0;
}

void write_pmpaddr(IdealHart& hart, const CsrDesc& csr, CsrWrite update) {
  const unsigned i = csr.addr - kPmpaddr0;
  const auto& cfg = hart.csr.pmpcfg;
  if (i >= std::size(cfg) || (cfg[i] & kPmpLock)) return;
  // A locked TOR entry also locks the address that supplies its lower bound.
  if (i + 1 < std::size(cfg) &&
      (cfg[i + 1] & (kPmpLock | kPmpMatch)) == (kPmpLock | kPmpTor)) {
    return;
  }
  hart.csr.pmpaddr[i] = update.apply(hart.csr.pmpaddr[i]);
}

// Ordinary CSRs need only an address and a field. Add masks and callbacks for
// restricted fields, aliases, dynamic permissions, or device reads.
constexpr CsrDesc kCsrs[] = {
    {0x001, &Csr::fflags, kFlagsMask, kFlagsMask, nullptr, write_fp_field, fp_enabled},
    {0x002, &Csr::frm, kRoundingMask, kRoundingMask, nullptr, write_fp_field, fp_enabled},
    {0x003, nullptr, 0xff, 0xff, read_fcsr, write_fcsr, fp_enabled},
    {0x100, &Csr::mstatus, kSstatusWrite | kMstatusUxl | kMstatusSd, kSstatusWrite, read_status},
    {0x104, &Csr::mie, kSieMask, kSieMask, read_sie, write_delegated},
    {0x105, &Csr::stvec, kAll, kAll, nullptr, write_tvec},
    {0x106, &Csr::scounteren, kCounterMask, kCounterMask},
    {0x140, &Csr::sscratch},
    {0x141, &Csr::sepc, kEpcMask, kEpcMask},
    {0x142, &Csr::scause},
    {0x143, &Csr::stval},
    {0x144, &Csr::mip, kSieMask, 1ull << kSsi, read_sip, write_delegated},
    {0x180, &Csr::satp, kAll, kAll, nullptr, write_satp, satp_accessible},
    {0x300, &Csr::mstatus, kMstatusWrite | kMstatusUxl | kMstatusSxl | kMstatusSd,
     kMstatusWrite, read_status, write_mstatus, nullptr, false, kMstatusUxl | kMstatusSxl},
    {0x301, nullptr, kAll, 0, read_misa},
    {0x302, &Csr::medeleg, kMedelegMask, kMedelegMask},
    {0x303, &Csr::mideleg, kSieMask, kSieMask},
    {0x304, &Csr::mie, kMieMask, kMieMask},
    {0x305, &Csr::mtvec, kAll, kAll, nullptr, write_tvec},
    {0x306, &Csr::mcounteren, kCounterMask, kCounterMask},
    {0x320, &Csr::mcountinhibit, kInhibitMask, kInhibitMask},
    {0x340, &Csr::mscratch},
    {0x341, &Csr::mepc, kEpcMask, kEpcMask},
    {0x342, &Csr::mcause},
    {0x343, &Csr::mtval},
    {0x344, &Csr::mip, kMieMask, kSieMask, read_mip},
    {0xb00, &Csr::mcycle},
    {0xb02, &Csr::minstret},
    {kCycle, &Csr::mcycle, kAll, 0, nullptr, nullptr, counter_accessible},
    {kTime, nullptr, kAll, 0, read_time, nullptr, counter_accessible, true},
    {0xc02, &Csr::minstret, kAll, 0, nullptr, nullptr, counter_accessible},
    {0xf11}, {0xf12}, {0xf13}, {0xf14}, {0xf15}, // read-zero machine IDs
};

constexpr auto make_pmp_csrs() {
  std::array<CsrDesc, kPmpCfgWords + kPmpAddrWords> entries{};
  for (unsigned i = 0; i < kPmpCfgWords; ++i) {
    entries[i] = {kPmpcfg0 + i * 2, nullptr, kAll, kAll, read_pmpcfg, write_pmpcfg};
  }
  for (unsigned i = 0; i < kPmpAddrWords; ++i) {
    entries[kPmpCfgWords + i] = {kPmpaddr0 + i, nullptr, kAll, kPmpAddrMask,
                                 read_pmpaddr, write_pmpaddr};
  }
  return entries;
}

constexpr auto kPmpCsrs = make_pmp_csrs();
constexpr auto kCsrMap = [] {
  std::array<const CsrDesc*, kAddressCount> map{};
  for (const auto& csr : kCsrs) map[csr.addr] = &csr;
  for (const auto& csr : kPmpCsrs) map[csr.addr] = &csr;
  return map;
}();

static_assert([] {
  unsigned count = 0;
  for (const auto* csr : kCsrMap) {
    if (csr) ++count;
  }
  return count == std::size(kCsrs) + kPmpCsrs.size();
}(), "duplicate CSR address");

const CsrDesc* csr_lookup(const IdealHart& hart, uint64_t addr, bool writing) {
  if (addr >= kCsrMap.size()) return nullptr;
  const auto* csr = kCsrMap[addr];
  if (!csr) return nullptr;
  // CSR[9:8] encodes the minimum privilege; CSR[11:10] == 3 is read-only.
  const unsigned min_priv = (addr >> 8) & 3;
  const bool read_only = (addr >> 10) == 3;
  if (hart.priv < min_priv || (writing && read_only)) return nullptr;
  if (csr->check && !csr->check(hart, *csr)) return nullptr;
  return csr;
}

}  // namespace

void csr_init(IdealHart& hart) {
  hart.csr = {};
  for (const auto& csr : kCsrs) {
    if (csr.reset_value) hart.csr.*csr.field = csr.reset_value;
  }
}

void ideal_retire_counters(IdealHart* hart) {
  if ((hart->csr.mcountinhibit & kCycleBit) == 0) {
    hart->csr.mcycle += 1;
  }
  if ((hart->csr.mcountinhibit & kInstretBit) == 0) {
    hart->csr.minstret += 1;
  }
}

void ideal_fix_sd(IdealHart* hart) {
  if ((hart->csr.mstatus & kMstatusFs) == kMstatusFsDirty) {
    hart->csr.mstatus |= kMstatusSd;
  } else {
    hart->csr.mstatus &= ~kMstatusSd;
  }
}

uint64_t ideal_raise(IdealHart* hart, uint64_t cause, uint64_t tval) {
  uint64_t code = cause & ~kInterrupt;
  const uint64_t delegation = (cause & kInterrupt) ? hart->csr.mideleg : hart->csr.medeleg;
  bool to_s =
      hart->priv <= 1 && code < 64 && ((delegation >> code) & 1ull) != 0;
  uint64_t status = hart->csr.mstatus;
  uint64_t vector = 0;
  if (to_s) {
    hart->csr.sepc = hart->pc & ~1ull;
    hart->csr.scause = cause;
    hart->csr.stval = tval;
    uint64_t spie = (status & kMstatusSie) != 0 ? kMstatusSpie : 0;
    status &= ~(kMstatusSpp | kMstatusSpie | kMstatusSie);
    if (hart->priv == 1) {
      status |= kMstatusSpp;
    }
    status |= spie;
    hart->priv = 1;
    vector = hart->csr.stvec;
  } else {
    hart->csr.mepc = hart->pc & ~1ull;
    hart->csr.mcause = cause;
    hart->csr.mtval = tval;
    uint64_t pie = (status & kMstatusMie) != 0 ? kMstatusMpie : 0;
    status &= ~(kMstatusMpp | kMstatusMpie | kMstatusMie);
    status |= (static_cast<uint64_t>(hart->priv) << 11) | pie;
    hart->priv = 3;
    vector = hart->csr.mtvec;
  }
  hart->csr.mstatus = status;
  const bool vectored = (cause & kInterrupt) && (vector & kTvecMode) == kVectored;
  return (vector & ~kTvecMode) + (vectored ? 4 * code : 0);
}

ExecResult ideal_csr(ExecContext* ctx, CsrOp op, bool imm) {
  IdealHart& hart = *ctx->hart;
  const auto& operands = ctx->operands;
  const bool writing = op == CsrOp::Write || operands.rs1 != 0;
  const CsrDesc* csr = csr_lookup(hart, operands.imm, writing);
  if (!csr) return exec_fault(kExcIllegal, ctx->inst);

  const bool reading = op != CsrOp::Write || operands.rd != 0;
  const uint64_t old = reading ? csr->read_value(hart) : 0;
  if (writing) {
    const uint64_t src = imm ? operands.rs1 : hart.gpr.read(operands.rs1);
    const uint64_t mask = op == CsrOp::Write ? kAll : src;
    csr->write_value(hart, {op == CsrOp::Clear ? 0 : src, mask});
  }
  hart.gpr.write(operands.rd, old);
  ExecResult result;
  result.mmio = csr->mmio;
  return result;
}
