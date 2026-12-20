/*
 * SPDX-FileCopyrightText: 2026 ECOS Team <ecos-all@ict.ac.cn>
 *
 * SPDX-License-Identifier: MulanPSL-2.0
 */

#pragma once

#include <cstdint>

// Physical windows used by PMA checks and the software backend's MMIO path.
struct PMAParams {
  static constexpr uint64_t CLINT_BASE = 0x02000000;
  static constexpr uint64_t PLIC_BASE = 0x0c000000;
  static constexpr uint64_t UART_BASE = 0x10000000;
  static constexpr uint64_t RAM_BASE = 0x80000000;
};

struct MMUParams {
  static constexpr unsigned PA_BITS = 56;
  static constexpr unsigned PMP_ENTRIES = 16;
  // PMP grain G: minimum region size is 2^(G + 2) bytes.
  static constexpr unsigned PMP_GRANULE = 0;

  static_assert(PA_BITS > 12 && PA_BITS <= 56,
                "RV64 PA width must be between 13 and 56 bits");
  static_assert(PMP_ENTRIES == 0 || PMP_ENTRIES == 16 || PMP_ENTRIES == 64,
                "PMP requires 0, 16 or 64 entries");
  static constexpr unsigned PMP_ADDR_BITS = PA_BITS - 2;
  static_assert(PMP_GRANULE <= PMP_ADDR_BITS,
                "PMP grain exceeds the physical address space");
};
