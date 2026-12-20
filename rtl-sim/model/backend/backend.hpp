/*
 * SPDX-FileCopyrightText: 2026 ECOS Team <ecos-all@ict.ac.cn>
 *
 * SPDX-License-Identifier: MulanPSL-2.0
 */

#pragma once

#include "model/backend/hart.hpp"
#include "model/backend/types.hpp"

class MemoryService;
class SoftMMU;
class SoftCLINT;
class SoftPLIC;
class SoftUART;

// One hart. The caller supplies instructions and clocks the devices separately.
class SoftBackend {
public:
  SoftBackend(MemoryService &memory, const SoftMMU &mmu, SoftCLINT &clint,
              SoftPLIC &plic, SoftUART &uart);

  // Reset only this hart, preserving RAM and device state.
  void reset(uint64_t reset_pc);
  StepResult step(const StepRequest &req);

  IsaState isa_state() const;
  MMUControl mmu_control() const { return hart.mmu_control(); }

private:
  backend::HartState hart;
  MemoryService &memory;
  const SoftMMU &mmu;
  SoftCLINT &clint;
  SoftPLIC &plic;
  SoftUART &uart;
};
