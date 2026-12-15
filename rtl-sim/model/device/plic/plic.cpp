// SPDX-FileCopyrightText: 2026 ECOS Team <ecos-all@ict.ac.cn>
// SPDX-License-Identifier: MulanPSL-2.0
#include "plic.hpp"

void SoftPlic::setSource(unsigned source) {
  if (source == 0 || source >= kSourceCount) return;
  const unsigned word = source / kWordBits;
  const uint32_t bit = uint32_t{1} << (source % kWordBits);
  if (busy_[word] & bit) return;
  busy_[word] |= bit;
  pending_[word] |= bit;
}

unsigned SoftPlic::select(unsigned context) const {
  unsigned best = 0;
  for (unsigned word = 0; word < kWords; ++word) {
    const uint32_t candidates = pending_[word] & enable_[word][context];
    if (!candidates) continue;
    for (unsigned bit = 0; bit < kWordBits; ++bit) {
      const unsigned id = word * kWordBits + bit;
      if ((candidates & (uint32_t{1} << bit)) &&
          priority_[id] > priority_[best]) {
        best = id;
      }
    }
  }
  return best;
}

void SoftPlic::update() {
  for (unsigned ctx = 0; ctx < kContextCount; ++ctx) {
    const unsigned id = select(ctx);
    irq_[ctx] = id != 0 && priority_[id] > threshold_[ctx];
  }
}

bool SoftPlic::irqPending(unsigned context) const {
  return context < kContextCount && irq_[context];
}

unsigned SoftPlic::claim(unsigned context) {
  const unsigned id = select(context);
  if (id != 0) {
    pending_[id / kWordBits] &= ~(uint32_t{1} << (id % kWordBits));
  }
  return id;
}

void SoftPlic::complete(unsigned context, uint32_t source) {
  if (source == 0 || source >= kSourceCount) return;
  const unsigned word = source / kWordBits;
  const uint32_t bit = uint32_t{1} << (source % kWordBits);
  if (!(enable_[word][context] & bit)) return;
  busy_[word] &= ~bit;
}

SoftPlic::Address SoftPlic::decode(uint64_t offset, unsigned bytes) {
  if (bytes != kWordBytes || offset % kWordBytes != 0) return {Reg::Unmapped};
  const uint64_t source = (offset - kPriority) / kWordBytes;

  if (source < kSourceCount)
    return {Reg::Priority, static_cast<unsigned>(source)};
  const uint64_t pendingWord = (offset - kPending) / kWordBytes;

  if (pendingWord < kWords)
    return {Reg::Pending, static_cast<unsigned>(pendingWord)};

  for (unsigned ctx = 0; ctx < kContextCount; ++ctx) {
    const uint64_t enableBase = kEnable + ctx * kEnableStride;
    const uint64_t word = (offset - enableBase) / kWordBytes;
    if (word < kWords) return {Reg::Enable, static_cast<unsigned>(word), ctx};
    if (offset == kThreshold + ctx * kContextStride)
      return {Reg::Threshold, 0, ctx};
    if (offset == kClaimComplete + ctx * kContextStride)
      return {Reg::ClaimComplete, 0, ctx};
  }
  return {Reg::Unmapped};
}

bool SoftPlic::read(uint64_t offset, unsigned bytes, uint64_t& data) {
  if (offset >= size) return false;
  const Address addr = decode(offset, bytes);
  switch (addr.reg) {
    case Reg::Priority:
      data = priority_[addr.index];
      break;
    case Reg::Pending:
      data = pending_[addr.index];
      break;
    case Reg::Enable:
      data = enable_[addr.index][addr.context];
      break;
    case Reg::Threshold:
      data = threshold_[addr.context];
      break;
    case Reg::ClaimComplete:
      data = claim(addr.context);
      break;
    case Reg::Unmapped:
      data = 0;
      break;
  }
  return true;
}

bool SoftPlic::write(uint64_t offset, unsigned bytes, uint64_t data) {
  if (offset >= size) return false;
  const Address addr = decode(offset, bytes);
  switch (addr.reg) {
    case Reg::Priority:
      if (addr.index != 0) priority_[addr.index] = data & kPriorityMask;
      break;
    case Reg::Enable:
      enable_[addr.index][addr.context] = static_cast<uint32_t>(data);
      if (addr.index == kWords - 1) {
        enable_[addr.index][addr.context] &=
            UINT32_MAX >> (kWords * kWordBits - kSourceCount);
      }
      if (addr.index == 0) enable_[0][addr.context] &= ~uint32_t{1};
      break;
    case Reg::Threshold:
      threshold_[addr.context] = data & kPriorityMask;
      break;
    case Reg::ClaimComplete:
      complete(addr.context, static_cast<uint32_t>(data));
      return true;
    case Reg::Pending:
    case Reg::Unmapped:
      break;
  }
  return true;
}
