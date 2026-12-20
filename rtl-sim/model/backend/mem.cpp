/*
 * SPDX-FileCopyrightText: 2026 ECOS Team <ecos-all@ict.ac.cn>
 *
 * SPDX-License-Identifier: MulanPSL-2.0
 */

#include "model/backend/exec.hpp"

#include "model/device/clint.hpp"
#include "model/device/plic.hpp"
#include "model/device/uart.hpp"
#include "model/mmu/mmu.hpp"
#include "service/memory/memory.hpp"

#include <stdexcept>

namespace backend {
namespace {

// Translate and check the entire access before allowing any side effects.
ExecResult resolve(const ExecContext &ctx, uint64_t addr, unsigned size,
                   bool store, uint64_t &pa) {
  if (addr & (size - 1))
    return exec_fault(store ? EXC_STORE_MISALIGNED : EXC_LOAD_MISALIGNED, addr);
  auto kind = store ? AccessType::STORE : AccessType::LOAD;
  auto control = ctx.hart.mmu_control().context();
  auto translated = ctx.mmu.translate({addr, kind}, control);
  if (translated.fault == MMUFault::PAGE)
    return exec_fault(store ? EXC_STORE_PAGE : EXC_LOAD_PAGE, addr);

  pa = translated.physical_address;
  PhysicalRequest req{pa, size};
  auto cause = store ? EXC_STORE_ACCESS : EXC_LOAD_ACCESS;
  if (translated.fault == MMUFault::ACCESS ||
      !SoftMMU::check_pmp(req, kind, control))
    return exec_fault(cause, addr);
  auto pma = ctx.mmu.check_pma(req);
  if (!(store ? pma.store : pma.load))
    return exec_fault(cause, addr);

  ExecResult result;
  result.mmio = !pma.memory;
  return result;
}

// Only called for device windows accepted by PMA.
bool access_device(ExecContext &ctx, uint64_t pa, unsigned size, bool store,
                   uint64_t &data) {
  auto access = [&](auto &device, uint64_t base) {
    return store ? device.write(pa - base, size, data)
                 : device.read(pa - base, size, data);
  };
  if (pa >= PMAParams::UART_BASE)
    return access(ctx.uart, PMAParams::UART_BASE);
  if (pa >= PMAParams::PLIC_BASE)
    return access(ctx.plic, PMAParams::PLIC_BASE);
  return access(ctx.clint, PMAParams::CLINT_BASE);
}

} // namespace

uint64_t read_ram(const MemoryService &ram, uint64_t pa, unsigned size) {
  uint64_t value = 0;
  if (!ram.read(pa - PMAParams::RAM_BASE, size, &value))
    throw std::logic_error("RAM read outside the range accepted by PMA");
  return value;
}

void write_ram(MemoryService &ram, uint64_t pa, unsigned size, uint64_t value) {
  if (!ram.write(pa - PMAParams::RAM_BASE, size, &value))
    throw std::logic_error("RAM write outside the range accepted by PMA");
}

ExecResult load_data(ExecContext &ctx, uint64_t addr, unsigned size,
                     uint64_t *value) {
  uint64_t pa;
  auto result = resolve(ctx, addr, size, false, pa);
  if (result.fault)
    return result;
  if (!result.mmio)
    *value = read_ram(ctx.memory, pa, size);
  else if (!access_device(ctx, pa, size, false, *value))
    return exec_fault(EXC_LOAD_ACCESS, addr);
  return result;
}

ExecResult store_data(ExecContext &ctx, uint64_t addr, unsigned size,
                      uint64_t value) {
  uint64_t pa;
  auto result = resolve(ctx, addr, size, true, pa);
  if (result.fault)
    return result;
  if (!result.mmio)
    write_ram(ctx.memory, pa, size, value);
  else if (!access_device(ctx, pa, size, true, value))
    return exec_fault(EXC_STORE_ACCESS, addr);
  ctx.hart.lr.valid = false;
  return result;
}

ExecResult atomic_address(ExecContext &ctx, uint64_t addr, unsigned size,
                          bool store, uint64_t *pa) {
  auto result = resolve(ctx, addr, size, store, *pa);
  if (result.mmio)
    return exec_fault(store ? EXC_STORE_ACCESS : EXC_LOAD_ACCESS, addr);
  return result;
}

} // namespace backend
