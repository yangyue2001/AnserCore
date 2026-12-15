// SPDX-FileCopyrightText: 2026 ECOS Team <ecos-all@ict.ac.cn>
//
// SPDX-License-Identifier: MulanPSL-2.0

#pragma once

#include "model/device/clint/clint.hpp"
#include "model/device/plic/plic.hpp"
#include "model/device/uart/uart.hpp"

// Both CPU and DPI accesses target the devices owned by the current session.
struct Devices {
  SoftClint clint;
  SoftPlic plic;
  SoftUart uart;
};

Devices& devices();
