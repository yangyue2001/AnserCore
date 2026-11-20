// SPDX-FileCopyrightText: 2026 ECOS Team <ecos-all@ict.ac.cn>
// SPDX-License-Identifier: MulanPSL-2.0
#pragma once

#include <cstdint>

class SoftPlic {
 public:
  SoftPlic() = default;
  // Only offsets outside the MMIO window return false. Holes read as zero.
  bool read(uint64_t offset, unsigned bytes, uint64_t& data);
  bool write(uint64_t offset, unsigned bytes, uint64_t data);

  // A device calls this each cycle while its interrupt request is asserted.
  void setSource(unsigned source);
  void update();
  bool irqPending(unsigned context) const;

 private:
  static constexpr uint64_t size = 0x04000000;  // MMIO window in bytes.
  static constexpr unsigned kSourceCount = 32;  // ID 0 is reserved.
  static constexpr unsigned kContextCount = 2;
  static constexpr uint64_t kPriority = 0x0000;
  static constexpr uint64_t kPending = 0x1000;
  static constexpr uint64_t kEnable = 0x2000;
  static constexpr uint64_t kEnableStride = 0x80;
  static constexpr uint64_t kThreshold = 0x200000;
  static constexpr uint64_t kClaimComplete = 0x200004;
  static constexpr uint64_t kContextStride = 0x1000;
  static constexpr unsigned kWordBytes = sizeof(uint32_t);
  static constexpr unsigned kWordBits = 32;
  static constexpr unsigned kWords = (kSourceCount + kWordBits - 1) / kWordBits;
  static constexpr uint32_t kPriorityMask = 7;

  enum class Reg {
    Priority,
    Pending,
    Enable,
    Threshold,
    ClaimComplete,
    Unmapped
  };
  struct Address {
    Reg reg;
    unsigned index =
        0;  // Source ID for priority, bitmap word for pending/enable.
    unsigned context = 0;
  };
  static Address decode(uint64_t offset, unsigned bytes);
  unsigned select(unsigned context) const;
  unsigned claim(unsigned context);
  void complete(unsigned context, uint32_t source);

  uint32_t priority_[kSourceCount]{};
  uint32_t pending_[kWords]{};
  uint32_t busy_[kWords]{};  // Gateway is waiting for completion.
  uint32_t enable_[kWords][kContextCount]{};
  uint32_t threshold_[kContextCount]{};
  bool irq_[kContextCount]{};
};
