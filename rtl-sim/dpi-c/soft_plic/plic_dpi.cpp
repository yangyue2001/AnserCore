// SPDX-FileCopyrightText: 2026 ECOS Team <ecos-all@ict.ac.cn>
// SPDX-License-Identifier: MulanPSL-2.0
#include "plic_dpi.h"

#include <cassert>

#include "plic.h"

namespace {
SoftPlic* current = nullptr;

class PlicDpi final : public DpiModule {
 public:
  PlicDpi() {
    assert(!current);
    current = &plic_;
  }
  ~PlicDpi() override { current = nullptr; }

 private:
  SoftPlic plic_;
};

SoftPlic& plic() {
  assert(current && "PLIC DPI module must be initialized before use");
  return *current;
}
}  // namespace

std::unique_ptr<DpiModule> create_plic() { return std::make_unique<PlicDpi>(); }

extern "C" unsigned char plic_read(unsigned long long offset,
                                   unsigned int bytes,
                                   unsigned long long* data) {
  assert(data != nullptr &&
         "plic_read requires a non-null data output pointer");
  uint64_t value = 0;
  const bool ok = plic().read(offset, bytes, value);
  *data = value;
  return ok;
}

extern "C" unsigned char plic_write(unsigned long long offset,
                                    unsigned int bytes,
                                    unsigned long long data) {
  return plic().write(offset, bytes, data);
}

extern "C" void plic_set_source(unsigned int source) {
  plic().setSource(source);
}

extern "C" void plic_update() { plic().update(); }

extern "C" unsigned char plic_irq_pending(unsigned int ctx) {
  return plic().irqPending(ctx);
}
