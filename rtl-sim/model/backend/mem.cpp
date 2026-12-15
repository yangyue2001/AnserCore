// SPDX-FileCopyrightText: 2026 ECOS Team <ecos-all@ict.ac.cn>
//
// SPDX-License-Identifier: MulanPSL-2.0

#include "model/backend/exec.hpp"

#include <algorithm>

#include "model/mmu/mmu.hpp"
#include "model/device/devices.hpp"
#include "service/memory/memory.hpp"

namespace {

constexpr uint64_t kRamBase = 0x80000000;
constexpr uint64_t kRamBytes = 256ull * 1024 * 1024;  // SoC memory window.
constexpr uint64_t kClintBase = 0x02000000;
constexpr uint64_t kPlicBase = 0x0c000000;
constexpr uint64_t kUartBase = 0x10000000;

MmuResp translate(const IdealHart& hart, uint64_t addr, unsigned bytes,
                  AccessType kind) {
  MmuReq req{};
  req.priv = hart.priv;
  req.mpp = (hart.csr.mstatus & kMstatusMpp) >> 11;
  req.mprv = (hart.csr.mstatus & kMstatusMprv) != 0;
  req.sum = (hart.csr.mstatus & kMstatusSum) != 0;
  req.mxr = (hart.csr.mstatus & kMstatusMxr) != 0;
  req.kind = static_cast<uint8_t>(kind);
  req.satp = hart.csr.satp;
  req.vaddr = addr;
  for (unsigned i = 0; i < 8; ++i) {
    req.pmpcfg0 |= uint64_t{hart.csr.pmpcfg[i]} << (8 * i);
    req.pmpcfg2 |= uint64_t{hart.csr.pmpcfg[i + 8]} << (8 * i);
  }
  std::copy_n(hart.csr.pmpaddr, 16, req.pmpaddr);
  const Mmu mmu;
  MmuResp phys = mmu.translate(req);
  if (phys.page_fault || phys.access_fault) return phys;
  const uint64_t cfg[] = {req.pmpcfg0, req.pmpcfg2};
  phys.access_fault = !mmu.check_pmp(req.priv, req.mpp, req.mprv, req.kind,
                                     phys.paddr, bytes, cfg, req.pmpaddr);
  return phys;
}

bool device_access(uint64_t addr, unsigned bytes, bool store, uint64_t* data) {
  // Each device decodes its own window and holes. Select the closest base.
  uint64_t value = 0;
  auto& dev = devices();
  bool ok;
  if (addr >= kUartBase) {
    const auto offset = addr - kUartBase;
    ok = store ? dev.uart.write(offset, bytes, *data) : dev.uart.read(offset, bytes, value);
  } else if (addr >= kPlicBase) {
    const auto offset = addr - kPlicBase;
    ok = store ? dev.plic.write(offset, bytes, *data) : dev.plic.read(offset, bytes, value);
  } else if (addr >= kClintBase) {
    const auto offset = addr - kClintBase;
    ok = store ? dev.clint.write(offset, bytes, *data) : dev.clint.read(offset, bytes, value);
  } else {
    return false;
  }
  if (ok && !store) *data = value;
  return ok;
}

bool in_ram(uint64_t addr, unsigned bytes) {
  return addr >= kRamBase && addr - kRamBase <= kRamBytes - bytes;
}

ExecResult data_address(const IdealHart& hart, uint64_t addr, unsigned size,
                        bool store, uint64_t* pa) {
  const uint64_t cause = store ? kExcStoreAccess : kExcLoadAccess;
  if (size != 1 && size != 2 && size != 4 && size != 8) return exec_fault(cause, addr);
  if (addr & (size - 1)) {
    return exec_fault(store ? kExcStoreMisaligned : kExcLoadMisaligned, addr);
  }
  const auto kind = store ? AccessType::kStore : AccessType::kLoad;
  const auto phys = translate(hart, addr, size, kind);
  if (phys.page_fault) return exec_fault(store ? kExcStorePage : kExcLoadPage, addr);
  if (phys.access_fault) return exec_fault(cause, addr);

  *pa = phys.paddr;
  return {};
}

ExecResult access(ExecContext* ctx, uint64_t addr, unsigned size, bool store,
                  uint64_t* data) {
  uint64_t pa = 0;
  ExecResult result = data_address(*ctx->hart, addr, size, store, &pa);
  if (result.fault) return result;
  if (in_ram(pa, size)) {
    if (store) ideal_write_ram(pa, size, *data);
    else *data = ideal_read_ram(pa, size);
  } else {
    if (!device_access(pa, size, store, data)) {
      return exec_fault(store ? kExcStoreAccess : kExcLoadAccess, addr);
    }
    result.mmio = true;
  }
  if (store) ctx->hart->lr.valid = false;
  return result;
}

ExecResult read_half(const IdealHart* hart, uint64_t addr, uint64_t* data) {
  const auto phys = translate(*hart, addr, 2, AccessType::kFetch);
  if (phys.page_fault) return exec_fault(kExcInstPage, addr);
  if (phys.access_fault || !in_ram(phys.paddr, 2)) {
    return exec_fault(kExcInstAccess, addr);
  }
  *data = ideal_read_ram(phys.paddr, 2);
  return {};
}

}  // namespace

uint64_t ideal_read_ram(uint64_t pa, unsigned size) {
  const uint64_t word = current_memory()->read_word((pa - kRamBase) & ~7ull);
  const uint64_t mask = size == 8 ? ~0ull : (1ull << (size * 8)) - 1;
  return (word >> ((pa & 7) * 8)) & mask;
}

void ideal_write_ram(uint64_t pa, unsigned size, uint64_t data) {
  const unsigned lane = pa & 7;
  const auto strobe = static_cast<unsigned char>(((1u << size) - 1) << lane);
  current_memory()->write_word((pa - kRamBase) & ~7ull, data << (lane * 8), strobe);
}

ExecResult ideal_atomic_address(const IdealHart& hart, uint64_t addr, unsigned size,
                                bool store, uint64_t* pa) {
  ExecResult result = data_address(hart, addr, size, store, pa);
  if (result.fault) return result;
  if (!in_ram(*pa, size)) return exec_fault(store ? kExcStoreAccess : kExcLoadAccess, addr);
  return {};
}

ExecResult ideal_fetch_inst(const IdealHart* hart, uint64_t pc, uint32_t* inst) {
  uint64_t lo = 0;
  ExecResult result = read_half(hart, pc, &lo);
  if (result.fault) return result;
  *inst = static_cast<uint32_t>(lo);
  if ((lo & 3) == 3) {
    uint64_t hi = 0;
    result = read_half(hart, pc + 2, &hi);
    *inst |= static_cast<uint32_t>(hi << 16);
  }
  return result;
}

ExecResult ideal_load_data(ExecContext* ctx, uint64_t addr, unsigned size,
                           uint64_t* value) {
  return access(ctx, addr, size, false, value);
}

ExecResult ideal_store_data(ExecContext* ctx, uint64_t addr, unsigned size,
                            uint64_t value) {
  return access(ctx, addr, size, true, &value);
}
