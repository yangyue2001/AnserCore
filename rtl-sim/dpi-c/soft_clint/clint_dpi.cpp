// SPDX-FileCopyrightText: 2026 ECOS Team <ecos-all@ict.ac.cn>
// SPDX-License-Identifier: MulanPSL-2.0
#include "clint_dpi.h"

#include <cassert>

#include "clint.h"

namespace {
SoftClint* current = nullptr;

class ClintDpi final : public DpiModule {
 public:
  ClintDpi() {
    assert(!current);
    current = &clint_;
  }
  ~ClintDpi() override { current = nullptr; }

 private:
  SoftClint clint_;
};

SoftClint& clint() {
  assert(current && "CLINT DPI module must be initialized before use");
  return *current;
}
}  // namespace

std::unique_ptr<DpiModule> create_clint() {
  return std::make_unique<ClintDpi>();
}

extern "C" unsigned char clint_read(unsigned long long offset,
                                    unsigned int bytes,
                                    unsigned long long* data) {
  assert(data != nullptr &&
         "clint_read requires a non-null data output pointer");
  uint64_t value = 0;
  const bool ok = clint().read(offset, bytes, value);
  *data = value;
  return ok;
}

extern "C" unsigned char clint_write(unsigned long long offset,
                                     unsigned int bytes,
                                     unsigned long long data) {
  return clint().write(offset, bytes, data);
}

extern "C" void clint_update() { clint().update(); }
extern "C" unsigned long long clint_time() { return clint().time(); }
extern "C" unsigned char clint_software_pending(unsigned int hart) {
  return clint().softwarePending(hart);
}
extern "C" unsigned char clint_timer_pending(unsigned int hart) {
  return clint().timerPending(hart);
}
