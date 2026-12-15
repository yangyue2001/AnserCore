// SPDX-FileCopyrightText: 2026 ECOS Team <ecos-all@ict.ac.cn>
//
// SPDX-License-Identifier: MulanPSL-2.0

#include "model/backend/backend.hpp"

#include <cinttypes>
#include <cstdio>
#include <cstdlib>

#include "session/session.hpp"
#include "model/device/devices.hpp"

namespace {

constexpr uint64_t kResetPc = 0x80000000ull;
constexpr unsigned kUartSource = 10;
constexpr unsigned kMachineContext = 0;
constexpr unsigned kSupervisorContext = 1;

uint64_t update_devices() {
  auto& dev = devices();
  dev.uart.update();
  dev.clint.update();
  if (dev.uart.irqPending()) dev.plic.setSource(kUartSource);
  dev.plic.update();
  return (uint64_t{dev.clint.softwarePending(0)} << kMsi) |
         (uint64_t{dev.clint.timerPending(0)} << kMti) |
         (uint64_t{dev.plic.irqPending(kMachineContext)} << kMei) |
         (uint64_t{dev.plic.irqPending(kSupervisorContext)} << kSei);
}

uint64_t pending_interrupt(const IdealHart& hart) {
  const uint64_t pending = hart.mip() & hart.csr.mie;
  uint64_t eligible = 0;
  if (hart.priv < 3 || (hart.csr.mstatus & kMstatusMie)) {
    eligible = pending & ~hart.csr.mideleg;
  }
  if (!eligible && (hart.priv == 0 || (hart.priv == 1 && (hart.csr.mstatus & kMstatusSie)))) {
    eligible = pending & hart.csr.mideleg;
  }
  for (unsigned code : {kMei, kMsi, kMti, kSei, kSsi, kSti}) {
    if (eligible & (1ull << code)) return kInterrupt | code;
  }
  return 0;
}

bool same_inst(uint32_t dut, uint32_t mem) {
  if ((mem & 0x3u) != 0x3u) {
    return (dut & 0xffffu) == (mem & 0xffffu);
  }
  return dut == mem;
}

}  // namespace

SoftBackend::SoftBackend() {
  reset();
  ideal_decode_init();
}

void SoftBackend::reset() {
  hart_ = {};
  hart_.pc = kResetPc;
  hart_.priv = 3;
  csr_init(hart_);
}

bool SoftBackend::decode(ExecContext* ctx, uint32_t raw,
                         IdealDecoded* decoded) {
  uint32_t widened = 0;
  int len = ideal_widen(raw, &widened);
  if (len == 0 || !ideal_decode(widened, decoded) || decoded->exec == nullptr) {
    return false;
  }
  ctx->len = static_cast<unsigned>(len);
  ctx->inst = widened;
  ctx->operands = decoded->operands;
  return true;
}

IsaState SoftBackend::isa_state() const {
  IsaState state{};
  for (unsigned i = 0; i < 32; ++i) {
    state.gpr[i] = ideal_gpr_read(&hart_, static_cast<uint8_t>(i));
    state.fpr[i] = hart_.fpr[i];
  }
  state.pc = hart_.pc;
  state.priv = hart_.priv;
  state.mstatus = hart_.csr.mstatus;
  state.sstatus = hart_.csr.mstatus &
                  (kMstatusSie | kMstatusSpie | kMstatusSpp | kMstatusFs |
                   kMstatusSum | kMstatusMxr | kMstatusUxl);
  if ((hart_.csr.mstatus & kMstatusFs) == kMstatusFsDirty) {
    state.sstatus |= kMstatusSd;
  }
  state.mepc = hart_.csr.mepc;
  state.sepc = hart_.csr.sepc;
  state.mtval = hart_.csr.mtval;
  state.stval = hart_.csr.stval;
  state.mtvec = hart_.csr.mtvec;
  state.stvec = hart_.csr.stvec;
  state.mcause = hart_.csr.mcause;
  state.scause = hart_.csr.scause;
  state.satp = hart_.csr.satp;
  state.mip = hart_.mip();
  state.mie = hart_.csr.mie;
  state.mscratch = hart_.csr.mscratch;
  state.sscratch = hart_.csr.sscratch;
  state.mideleg = hart_.csr.mideleg;
  state.medeleg = hart_.csr.medeleg;
  state.fcsr = hart_.csr.fcsr();
  return state;
}

StepResult SoftBackend::step(uint64_t pc, uint32_t inst,
                             unsigned char page_fault,
                             unsigned char access_fault) {
  if (pc != hart_.pc) {
    std::fprintf(stderr,
                 "softbackend pc mismatch: pc=0x%" PRIx64 " hart=0x%" PRIx64 "\n",
                 pc, hart_.pc);
    session_fail();
    return {};
  }
  hart_.device_mip = update_devices();
  StepResult step_result;
  const uint64_t interrupt = pending_interrupt(hart_);
  if (interrupt) {
    hart_.pc = ideal_raise(&hart_, interrupt, 0);
    step_result.flush = true;
    return step_result;
  }
  ExecResult result{};
  if (page_fault == 0 && access_fault == 0 && (pc & 1ull) == 0) {
    uint32_t fetched = 0;
    result = ideal_fetch_inst(&hart_, pc, &fetched);
    if (!result.fault && !same_inst(inst, fetched)) {
      std::fprintf(stderr,
                   "softbackend inst mismatch: pc=0x%" PRIx64
                   " dut=0x%x mem=0x%x\n",
                   pc, inst, fetched);
      session_fail();
      return {};
    }
  }

  const uint64_t old_satp = hart_.csr.satp;
  ExecContext ctx{};
  ctx.hart = &hart_;
  ctx.inst = inst;
  ctx.len = 4;

  if (page_fault != 0) {
    result = exec_fault(kExcInstPage, pc);
  } else if (access_fault != 0) {
    result = exec_fault(kExcInstAccess, pc);
  } else if ((pc & 1ull) != 0) {
    result = exec_fault(kExcInstMisaligned, pc);
  } else if (!result.fault) {
    IdealDecoded decoded;
    if (!decode(&ctx, inst, &decoded)) {
      result = exec_fault(kExcIllegal, inst);
    } else {
      result = decoded.exec(&ctx);
    }
  }
  if (result.fault) {
    hart_.pc = ideal_raise(&hart_, result.cause, result.tval);
  } else if (result.taken) {
    hart_.pc = result.target;
  } else {
    hart_.pc = pc + ctx.len;
  }
  // Difftest skips MMIO and does not retire it on the reference.
  if (!result.fault && !result.mmio) {
    ideal_retire_counters(&hart_);
  }

  ideal_fix_sd(&hart_);
  if (!result.fault) {
    step_result.taken = result.taken;
    step_result.target = result.target;
    step_result.fencei = result.fencei;
  }
  step_result.mmio = result.mmio;
  step_result.flush = step_result.fencei || hart_.csr.satp != old_satp;
  return step_result;
}
