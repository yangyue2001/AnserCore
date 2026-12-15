// SPDX-FileCopyrightText: 2026 ECOS Team <ecos-all@ict.ac.cn>
// SPDX-License-Identifier: MulanPSL-2.0
#include "clint_dpi.hpp"

#include <cassert>
#include "model/device/devices.hpp"

extern "C" unsigned char clint_read(unsigned long long offset,
                                    unsigned int bytes,
                                    unsigned long long* data) {
  assert(data != nullptr &&
         "clint_read requires a non-null data output pointer");
  uint64_t value = 0;
  const bool ok = devices().clint.read(offset, bytes, value);
  *data = value;
  return ok;
}

extern "C" unsigned char clint_write(unsigned long long offset,
                                     unsigned int bytes,
                                     unsigned long long data) {
  return devices().clint.write(offset, bytes, data);
}

extern "C" void clint_update() { devices().clint.update(); }
extern "C" unsigned long long clint_time() { return devices().clint.time(); }
extern "C" unsigned char clint_software_pending(unsigned int hart) {
  return devices().clint.softwarePending(hart);
}
extern "C" unsigned char clint_timer_pending(unsigned int hart) {
  return devices().clint.timerPending(hart);
}
