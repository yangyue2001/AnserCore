// SPDX-FileCopyrightText: 2026 ECOS Team <ecos-all@ict.ac.cn>
// SPDX-License-Identifier: MulanPSL-2.0
#pragma once

#ifdef __cplusplus
#include "dpi-c/dpi.h"

std::unique_ptr<DpiModule> create_uart();

extern "C" {
#endif

// SV types: bit, int unsigned, longint unsigned. data is an output on read.
unsigned char uart_read(unsigned long long offset, unsigned int bytes,
                        unsigned long long* data);
unsigned char uart_write(unsigned long long offset, unsigned int bytes,
                         unsigned long long data);
void uart_update(void);
unsigned char uart_irq_pending(void);

#ifdef __cplusplus
}
#endif
