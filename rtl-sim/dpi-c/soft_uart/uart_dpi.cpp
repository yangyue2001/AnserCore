// SPDX-FileCopyrightText: 2026 ECOS Team <ecos-all@ict.ac.cn>
// SPDX-License-Identifier: MulanPSL-2.0
#include "uart_dpi.h"

#include <cassert>

#include "uart.h"

namespace {
SoftUart* current = nullptr;

class UartDpi final : public DpiModule {
 public:
  UartDpi() {
    assert(!current);
    current = &uart_;
  }
  ~UartDpi() override { current = nullptr; }

 private:
  SoftUart uart_;
};

SoftUart& uart() {
  assert(current && "UART DPI module must be initialized before use");
  return *current;
}
}  // namespace

std::unique_ptr<DpiModule> create_uart() { return std::make_unique<UartDpi>(); }

extern "C" unsigned char uart_read(unsigned long long offset,
                                   unsigned int bytes,
                                   unsigned long long* data) {
  assert(data != nullptr &&
         "uart_read requires a non-null data output pointer");
  if (!data) return 0;
  uint64_t value = 0;
  const bool ok = uart().read(offset, bytes, value);
  *data = value;
  return ok;
}

extern "C" unsigned char uart_write(unsigned long long offset,
                                    unsigned int bytes,
                                    unsigned long long data) {
  return uart().write(offset, bytes, data);
}

extern "C" void uart_update() { uart().update(); }
extern "C" unsigned char uart_irq_pending() { return uart().irqPending(); }
