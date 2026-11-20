// SPDX-FileCopyrightText: 2026 ECOS Team <ecos-all@ict.ac.cn>
// SPDX-License-Identifier: MulanPSL-2.0
#pragma once

#include <cstdint>

class SoftClint {
 public:
  SoftClint();
  // Only offsets outside the MMIO window return false. Holes read as zero.
  bool read(uint64_t offset, unsigned bytes, uint64_t& data) const;
  bool write(uint64_t offset, unsigned bytes, uint64_t data);
  void update();  // Advance one simulation cycle.
  uint64_t time() const { return mtime_; }
  bool softwarePending(unsigned hart = 0) const {
    return hart < kHartCount && msip_[hart] != 0;
  }
  bool timerPending(unsigned hart = 0) const {
    return hart < kHartCount && mtime_ >= mtimecmp_[hart];
  }

 private:
  static constexpr unsigned kHartCount = 1;
  static constexpr uint64_t size = 0x10000;
  static constexpr uint64_t kMsip = 0x0000;
  static constexpr uint64_t kMtimecmp = 0x4000;
  static constexpr uint64_t kMtime = 0xbff8;
  static constexpr unsigned kTicksPerMtime = 128;
  static constexpr unsigned kWord = sizeof(uint32_t);
  static constexpr unsigned kDoubleWord = sizeof(uint64_t);
  static_assert(kHartCount > 0 &&
                kHartCount <= (kMtimecmp - kMsip) / kWord &&
                kHartCount <= (kMtime - kMtimecmp) / kDoubleWord,
                "CLINT hart count must fit the MMIO map");

  enum class Reg { Msip, Mtimecmp, Mtime, Unmapped };
  struct Address {
    Reg reg;
    unsigned hart = 0;
  };
  static Address decode(uint64_t offset, unsigned bytes);

  uint32_t msip_[kHartCount]{};
  uint64_t mtimecmp_[kHartCount];
  uint64_t mtime_ = 0;
  unsigned divider_ = 0;
};
