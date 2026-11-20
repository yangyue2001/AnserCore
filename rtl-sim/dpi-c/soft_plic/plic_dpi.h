// SPDX-FileCopyrightText: 2026 ECOS Team <ecos-all@ict.ac.cn>
// SPDX-License-Identifier: MulanPSL-2.0
#pragma once

#ifdef __cplusplus
#include "dpi-c/dpi.h"

std::unique_ptr<DpiModule> create_plic();

extern "C" {
#endif

// SV types: bit, int unsigned, longint unsigned. data is an output on read.
unsigned char plic_read(unsigned long long offset, unsigned int bytes,
                        unsigned long long* data);
unsigned char plic_write(unsigned long long offset, unsigned int bytes,
                         unsigned long long data);
void plic_set_source(unsigned int source);
void plic_update(void);
unsigned char plic_irq_pending(unsigned int ctx);

#ifdef __cplusplus
}
#endif
