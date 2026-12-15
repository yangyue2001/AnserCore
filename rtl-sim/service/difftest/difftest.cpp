// SPDX-FileCopyrightText: 2026 ECOS Team <ecos-all@ict.ac.cn>
//
// SPDX-License-Identifier: MulanPSL-2.0

#include "service/difftest/difftest.hpp"

#include <cassert>
#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "session/options.hpp"
#include "session/session.hpp"

namespace {

DifftestConfig config;
Difftest* current = nullptr;

struct Scalar {
  const char* name;
  uint64_t IsaState::* field;
};

const Scalar kScalars[] = {
    {"pc", &IsaState::pc},
    {"priv", &IsaState::priv},
    {"mstatus", &IsaState::mstatus},
    {"sstatus", &IsaState::sstatus},
    {"mepc", &IsaState::mepc},
    {"sepc", &IsaState::sepc},
    {"mtval", &IsaState::mtval},
    {"stval", &IsaState::stval},
    {"mtvec", &IsaState::mtvec},
    {"stvec", &IsaState::stvec},
    {"mcause", &IsaState::mcause},
    {"scause", &IsaState::scause},
    {"satp", &IsaState::satp},
    {"mip", &IsaState::mip},
    {"mie", &IsaState::mie},
    {"mscratch", &IsaState::mscratch},
    {"sscratch", &IsaState::sscratch},
    {"mideleg", &IsaState::mideleg},
    {"medeleg", &IsaState::medeleg},
    {"fcsr", &IsaState::fcsr},
};

struct Diff {
  std::string name;
  uint64_t dut;
  uint64_t ref;
};

void note(std::vector<Diff>* bad, const char* name, uint64_t dut,
          uint64_t ref) {
  if (dut != ref) {
    bad->push_back(Diff{name, dut, ref});
  }
}

void note_at(std::vector<Diff>* bad, const char* format, int index,
             uint64_t dut, uint64_t ref) {
  if (dut == ref) {
    return;
  }
  char name[32];
  std::snprintf(name, sizeof(name), format, index);
  bad->push_back(Diff{name, dut, ref});
}

void print_state(const char* title, const IsaState& state) {
  std::fprintf(stderr, "%s\n", title);
  for (int i = 0; i < 32; ++i) {
    std::fprintf(stderr, "  x%-2d %016" PRIx64 "\n", i, state.gpr[i]);
  }
  for (int i = 0; i < 32; ++i) {
    std::fprintf(stderr, "  f%-2d %016" PRIx64 "\n", i, state.fpr[i]);
  }
  for (const Scalar& scalar : kScalars) {
    std::fprintf(stderr, "  %-14s %016" PRIx64 "\n", scalar.name,
                 state.*(scalar.field));
  }
}

}  // namespace

Difftest::Difftest(DifftestConfig parsed)
    : config_(std::move(parsed)),
      ref_(std::make_unique<RefLibrary>(config_.ref_path)) {
  current = this;
}

Difftest::~Difftest() {
  if (current == this) {
    current = nullptr;
  }
}

void Difftest::copy_to_ref(const IsaState& dut) {
  IsaState image = dut;
  ref_->regcpy(&image, DIFFTEST_TO_REF);
}

void Difftest::exec(uint64_t n) { ref_->exec(n); }

void Difftest::isa_compare(const IsaState& dut) {
  IsaState ref{};
  ref_->regcpy(&ref, DIFFTEST_TO_DUT);

  std::vector<Diff> bad;
  for (int i = 0; i < 32; ++i) {
    note_at(&bad, "x%d", i, dut.gpr[i], ref.gpr[i]);
    note_at(&bad, "f%d", i, dut.fpr[i], ref.fpr[i]);
  }
  for (const Scalar& scalar : kScalars) {
    note(&bad, scalar.name, dut.*(scalar.field), ref.*(scalar.field));
  }
  if (bad.empty()) {
    return;
  }

  print_state("ref", ref);
  print_state("dut", dut);
  std::fprintf(stderr, "difftest mismatch:\n");
  for (const Diff& diff : bad) {
    std::fprintf(stderr, "  %-14s dut=%016" PRIx64 " ref=%016" PRIx64 "\n",
                 diff.name.c_str(), diff.dut, diff.ref);
  }
  session_fail();
}

void register_difftest_options(OptionSet& options) {
  options.add("difftest", &config.enable,
              "enable difftest and load the reference");
  options.add("difftest-ref", &config.ref_path,
              "reference shared library loaded with dlopen");
}

Difftest* current_difftest() { return current; }

std::unique_ptr<SimService> create_difftest() {
  if (!config.enable) {
    return nullptr;
  }
  return std::make_unique<Difftest>(config);
}
