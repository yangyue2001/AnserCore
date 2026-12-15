// SPDX-FileCopyrightText: 2026 ECOS Team <ecos-all@ict.ac.cn>
// SPDX-License-Identifier: MulanPSL-2.0
#include "clint.hpp"

SoftClint::SoftClint() {
  for (auto& compare : mtimecmp_) {
    compare = UINT64_MAX;
  }
}

SoftClint::Address SoftClint::decode(uint64_t offset, unsigned bytes) {
  if (bytes != kWord && bytes != kDoubleWord) return {Reg::Unmapped};
  if (offset % bytes != 0) return {Reg::Unmapped};
  if (offset < kMtimecmp) {
    const unsigned hart = (offset - kMsip) / kWord;
    if (bytes == kWord && hart < kHartCount) return {Reg::Msip, hart};
  } else if (offset < kMtime) {
    const unsigned hart = (offset - kMtimecmp) / kDoubleWord;
    if (hart < kHartCount) return {Reg::Mtimecmp, hart};
  } else if (offset == kMtime || offset == kMtime + kWord) {
    return {Reg::Mtime};
  }
  return {Reg::Unmapped};
}

bool SoftClint::read(uint64_t offset, unsigned bytes, uint64_t& data) const {
  if (offset >= size) return false;
  const Address addr = decode(offset, bytes);
  switch (addr.reg) {
    case Reg::Msip:
      data = msip_[addr.hart];
      return true;
    case Reg::Mtimecmp:
      data = mtimecmp_[addr.hart];
      break;
    case Reg::Mtime:
      data = time();
      break;
    case Reg::Unmapped:
      data = 0;
      break;
  }
  if (bytes == kWord) {
    const unsigned shift = (offset % kDoubleWord) * 8;
    data = static_cast<uint32_t>(data >> shift);
  }
  return true;
}

bool SoftClint::write(uint64_t offset, unsigned bytes, uint64_t data) {
  if (offset >= size) return false;
  const unsigned shift = (offset % kDoubleWord) * 8;
  const uint64_t mask = bytes == kWord ? UINT32_MAX : UINT64_MAX;
  const Address addr = decode(offset, bytes);
  switch (addr.reg) {
    case Reg::Msip:
      msip_[addr.hart] = data & 1;
      break;
    case Reg::Mtimecmp: {
      uint64_t& cmp = mtimecmp_[addr.hart];
      cmp = (cmp & ~(mask << shift)) | ((data & mask) << shift);
      break;
    }
    case Reg::Mtime:
      mtime_ = (mtime_ & ~(mask << shift)) | ((data & mask) << shift);
      break;
    case Reg::Unmapped:
      break;
  }
  return true;
}

void SoftClint::update() {
  if (++divider_ == kTicksPerMtime) {
    divider_ = 0;
    ++mtime_;
  }
}
