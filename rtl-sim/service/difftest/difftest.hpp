// SPDX-FileCopyrightText: 2026 ECOS Team <ecos-all@ict.ac.cn>
//
// SPDX-License-Identifier: MulanPSL-2.0

#ifndef SIM_DPI_DIFFTEST_H
#define SIM_DPI_DIFFTEST_H

#include <memory>
#include <string>

#include "service/difftest/ref/ref.hpp"
#include "service/service.hpp"

class OptionSet;

struct DifftestConfig {
  bool enable = false;
  std::string ref_path;
};

// Constructing an enabled difftest loads the reference and calls difftest_init.
class Difftest final : public SimService {
 public:
  explicit Difftest(DifftestConfig config);
  ~Difftest() override;

  const char* name() const override { return "difftest"; }
  bool on_posedge() override { return true; }  // Driven by commit probes.


  void isa_compare(const IsaState& dut);
  void copy_to_ref(const IsaState& dut);
  void exec(uint64_t n);

 private:
  DifftestConfig config_;
  std::unique_ptr<RefLibrary> ref_;
};

void register_difftest_options(OptionSet& options);
Difftest* current_difftest();
std::unique_ptr<SimService> create_difftest();

#endif
