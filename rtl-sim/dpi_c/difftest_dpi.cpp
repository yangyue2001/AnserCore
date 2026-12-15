// SPDX-FileCopyrightText: 2026 ECOS Team <ecos-all@ict.ac.cn>
//
// SPDX-License-Identifier: MulanPSL-2.0

#include "service/difftest/difftest.hpp"

#include <cassert>
#include <cstdio>
#include <cstring>

#include "session/session.hpp"

namespace {

constexpr int kCommitWidth = 1;
constexpr int kCommitFields = 2;
constexpr int kCsrWords = 19;
constexpr int kArchWords =
    kCommitWidth * kCommitFields + 32 + 32 + kCsrWords + 1;

struct CommitSlot {
  bool valid = false;
  bool skip = false;
};

bool take_word(const uint64_t* words, int nwords, int* index, uint64_t* out) {
  if (*index >= nwords) {
    return false;
  }
  *out = words[*index];
  *index += 1;
  return true;
}

void handle_arch_commit(const uint64_t* words, int nwords) {
  session_progress();
  // The SoC also uses the commit probe for the watchdog without a reference.
  auto* current = current_difftest();
  if (current == nullptr) return;
  if (nwords != kArchWords) {
    std::fprintf(stderr, "DiffArchCommit has %d words, expected %d\n", nwords,
                 kArchWords);
    session_fail();
    return;
  }
  int index = 0;
  CommitSlot commits[kCommitWidth];
  for (int slot = 0; slot < kCommitWidth; ++slot) {
    uint64_t valid = 0;
    uint64_t skip = 0;
    if (!take_word(words, nwords, &index, &valid) ||
        !take_word(words, nwords, &index, &skip)) {
      session_fail();
      return;
    }
    commits[slot].valid = valid != 0;
    commits[slot].skip = skip != 0;
  }

  IsaState dut{};
  for (int i = 0; i < 32; ++i) {
    if (!take_word(words, nwords, &index, &dut.gpr[i])) {
      session_fail();
      return;
    }
  }
  for (int i = 0; i < 32; ++i) {
    if (!take_word(words, nwords, &index, &dut.fpr[i])) {
      session_fail();
      return;
    }
  }
  uint64_t* csr[] = {
      &dut.priv,     &dut.mstatus, &dut.sstatus, &dut.mepc,  &dut.sepc,
      &dut.mtval,    &dut.stval,   &dut.mtvec,   &dut.stvec, &dut.mcause,
      &dut.scause,   &dut.satp,    &dut.mip,     &dut.mie,   &dut.mscratch,
      &dut.sscratch, &dut.mideleg, &dut.medeleg, &dut.fcsr,
  };
  static_assert(sizeof(csr) / sizeof(csr[0]) == kCsrWords, "csr count");
  for (uint64_t* field : csr) {
    if (!take_word(words, nwords, &index, field)) {
      session_fail();
      return;
    }
  }
  if (!take_word(words, nwords, &index, &dut.pc)) {
    session_fail();
    return;
  }

  bool skip = false;
  uint64_t steps = 0;
  for (const CommitSlot& slot : commits) {
    if (!slot.valid) {
      continue;
    }
    if (slot.skip) {
      skip = true;
    } else {
      steps += 1;
    }
  }
  if (skip) {
    current->copy_to_ref(dut);
    return;
  }
  if (steps == 0) {
    return;
  }
  current->exec(steps);
  current->isa_compare(dut);
}

struct ProbeHandler {
  const char* name;
  void (*handle)(const uint64_t* words, int nwords);
};

const ProbeHandler kHandlers[] = {
    {"DiffArchCommit", handle_arch_commit},
};

}  // namespace

extern "C" void difftest_probe_push(const char* name, const uint64_t* words,
                                    int nwords) {
  assert(name != nullptr);
  assert(words != nullptr);
  for (const ProbeHandler& handler : kHandlers) {
    if (std::strcmp(name, handler.name) == 0) {
      handler.handle(words, nwords);
      return;
    }
  }
  std::fprintf(stderr, "unknown difftest probe %s\n", name);
  assert(false);
}
