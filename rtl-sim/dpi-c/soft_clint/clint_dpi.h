// SPDX-FileCopyrightText: 2026 ECOS Team <ecos-all@ict.ac.cn>
// SPDX-License-Identifier: MulanPSL-2.0
#pragma once

#ifdef __cplusplus
#include "dpi-c/dpi.h"

std::unique_ptr<DpiModule> create_clint();

extern "C" {
#endif

// SV types: bit, int unsigned, longint unsigned. data is an output on read.
unsigned char clint_read(unsigned long long offset, unsigned int bytes,
                         unsigned long long* data);
unsigned char clint_write(unsigned long long offset, unsigned int bytes,
                          unsigned long long data);
void clint_update(void);
unsigned long long clint_time(void);
unsigned char clint_software_pending(unsigned int hart);
unsigned char clint_timer_pending(unsigned int hart);

#ifdef __cplusplus
}
#endif
