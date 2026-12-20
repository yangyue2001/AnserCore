/*
 * SPDX-FileCopyrightText: 2026 ECOS Team <ecos-all@ict.ac.cn>
 *
 * SPDX-License-Identifier: MulanPSL-2.0
 */

#pragma once

#include "model/isa_state.hpp"
#include "model/mmu/types.hpp"

#include <array>
#include <cstdint>

struct StepRequest {
  uint64_t pc = 0;
  uint32_t inst = 0; // Raw encoding; only the low half is valid for RVC.
  MMUFault fetch_fault = MMUFault::NONE;
  uint64_t fault_addr = pc; // Override for a fault on the second halfword.
};

struct StepResult {
  uint64_t next_pc; // Includes traps taken at the instruction boundary.
  bool taken;       // Direction of the instruction itself.
  bool flush;       // Refetch even if the predicted PC was correct.
  bool fencei;
  bool retired;
  bool mmio;
  uint64_t device_mip; // Hardware interrupt levels sampled before execution.
};

// Raw CSR values for the frontend. Use context() for software translation.
struct MMUControl {
  PrivilegeMode privilege;
  uint64_t mstatus;
  uint64_t satp;
  std::array<uint64_t, MMUParams::PMP_ENTRIES / 8> pmpcfg;
  std::array<uint64_t, MMUParams::PMP_ENTRIES> pmpaddr;

  MMUContext context() const;
};
