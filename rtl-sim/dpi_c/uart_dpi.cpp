// SPDX-FileCopyrightText: 2026 ECOS Team <ecos-all@ict.ac.cn>
// SPDX-License-Identifier: MulanPSL-2.0
#include "uart_dpi.hpp"

#include <cassert>
#include "model/device/devices.hpp"

extern "C" unsigned char uart_read(unsigned long long offset,
                                   unsigned int bytes,
                                   unsigned long long* data) {
  assert(data != nullptr &&
         "uart_read requires a non-null data output pointer");
  if (!data) return 0;
  uint64_t value = 0;
  const bool ok = devices().uart.read(offset, bytes, value);
  *data = value;
  return ok;
}

extern "C" unsigned char uart_write(unsigned long long offset,
                                    unsigned int bytes,
                                    unsigned long long data) {
  return devices().uart.write(offset, bytes, data);
}

extern "C" void uart_update() { devices().uart.update(); }
extern "C" unsigned char uart_irq_pending() { return devices().uart.irqPending(); }
