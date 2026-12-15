// SPDX-FileCopyrightText: 2026 ECOS Team <ecos-all@ict.ac.cn>
// SPDX-License-Identifier: MulanPSL-2.0
#include "plic_dpi.hpp"

#include <cassert>
#include "model/device/devices.hpp"

extern "C" unsigned char plic_read(unsigned long long offset,
                                   unsigned int bytes,
                                   unsigned long long* data) {
  assert(data != nullptr &&
         "plic_read requires a non-null data output pointer");
  uint64_t value = 0;
  const bool ok = devices().plic.read(offset, bytes, value);
  *data = value;
  return ok;
}

extern "C" unsigned char plic_write(unsigned long long offset,
                                    unsigned int bytes,
                                    unsigned long long data) {
  return devices().plic.write(offset, bytes, data);
}

extern "C" void plic_set_source(unsigned int source) {
  devices().plic.setSource(source);
}

extern "C" void plic_update() { devices().plic.update(); }

extern "C" unsigned char plic_irq_pending(unsigned int ctx) {
  return devices().plic.irqPending(ctx);
}
