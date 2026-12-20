/*
 * SPDX-FileCopyrightText: 2026 ECOS Team <ecos-all@ict.ac.cn>
 *
 * SPDX-License-Identifier: MulanPSL-2.0
 */

#include "model/mmu/mmu.hpp"

#include "service/memory/memory.hpp"

PMAResponse SoftMMU::check_pma(PhysicalRequest req) const {
  if (!req.bytes)
    return {};
  if (req.address >= RAM_BASE &&
      ram.contains(req.address - RAM_BASE, req.bytes))
    return {true, true, true, true, true};

#ifdef EMU_SOFT_BACKEND
  // Devices check register offsets and access widths within each window.
  auto within = [&](uint64_t base, uint64_t size) {
    return req.address >= base && req.bytes <= size &&
           req.address - base <= size - req.bytes;
  };
  if (within(PMAParams::CLINT_BASE, 0x10000) ||
      within(PMAParams::PLIC_BASE, 0x4000000) ||
      within(PMAParams::UART_BASE, 8))
    return {false, true, true, false, false};
#endif
  return {};
}
