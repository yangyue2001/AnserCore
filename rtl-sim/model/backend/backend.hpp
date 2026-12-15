// SPDX-FileCopyrightText: 2026 ECOS Team <ecos-all@ict.ac.cn>
//
// SPDX-License-Identifier: MulanPSL-2.0

#ifndef SIM_SERVICE_IDEAL_H
#define SIM_SERVICE_IDEAL_H

#include <cstdint>

#include "model/isa_state.hpp"
#include "exec.hpp"

// What one step reports. taken/target come from the instruction.
// mmio means a device was touched. The hart itself is read separately.
// flush requests a refetch at the architectural next PC. fencei also invalidates ICache.
struct StepResult {
  bool taken = false;
  uint64_t target = 0;
  bool mmio = false;
  bool flush = false;
  bool fencei = false;
};

class SoftBackend {
 public:
  SoftBackend();

  StepResult step(uint64_t pc, uint32_t inst, unsigned char page_fault,
                  unsigned char access_fault);
  IsaState isa_state() const;

 private:
  void reset();
  bool decode(ExecContext* ctx, uint32_t raw, IdealDecoded* decoded);

  IdealHart hart_{};
};

#endif
