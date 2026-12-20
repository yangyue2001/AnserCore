/*
 * SPDX-FileCopyrightText: 2026 ECOS Team <ecos-all@ict.ac.cn>
 *
 * SPDX-License-Identifier: MulanPSL-2.0
 */

#include "model/backend/backend.hpp"

#include "model/backend/exec.hpp"
#include "model/device/clint.hpp"
#include "model/device/plic.hpp"

#include <stdexcept>
#include <string>

using namespace backend;

namespace {

uint64_t sample_interrupts(const SoftCLINT &clint, const SoftPLIC &plic) {
  constexpr unsigned MACHINE_CONTEXT = 0;
  constexpr unsigned SUPERVISOR_CONTEXT = 1;
  return (uint64_t{clint.software_pending()} << MSI) |
         (uint64_t{clint.timer_pending()} << MTI) |
         (uint64_t{plic.irq_pending(MACHINE_CONTEXT)} << MEI) |
         (uint64_t{plic.irq_pending(SUPERVISOR_CONTEXT)} << SEI);
}

uint64_t pending_interrupt(const HartState &hart) {
  uint64_t pending = hart.mip() & hart.csr.mie;
  uint64_t eligible = 0;
  if (hart.priv < 3 || (hart.csr.mstatus & MSTATUS_MIE)) {
    eligible = pending & ~hart.csr.mideleg;
  }
  if (!eligible && (hart.priv == 0 ||
                    (hart.priv == 1 && (hart.csr.mstatus & MSTATUS_SIE)))) {
    eligible = pending & hart.csr.mideleg;
  }
  for (unsigned code : {MEI, MSI, MTI, SEI, SSI, STI}) {
    if (eligible & (1ull << code))
      return INTERRUPT | code;
  }
  return 0;
}

ExecResult execute(ExecContext &ctx, const StepRequest &req) {
  if (req.fetch_fault == MMUFault::PAGE)
    return exec_fault(EXC_INST_PAGE, req.fault_addr);
  if (req.fetch_fault == MMUFault::ACCESS)
    return exec_fault(EXC_INST_ACCESS, req.fault_addr);
  if (req.pc & 1)
    return exec_fault(EXC_INST_MISALIGNED, req.pc);

  ctx.len = widen(req.inst, &ctx.inst);
  auto exec = ctx.len ? decode(ctx.inst, ctx.operands) : nullptr;
  if (!exec)
    return exec_fault(EXC_ILLEGAL,
                      (req.inst & 3) == 3 ? req.inst : req.inst & 0xffff);
  return exec(ctx);
}

} // namespace

SoftBackend::SoftBackend(MemoryService &memory, const SoftMMU &mmu,
                         SoftCLINT &clint, SoftPLIC &plic, SoftUART &uart)
    : memory(memory), mmu(mmu), clint(clint), plic(plic), uart(uart) {
  reset(PMAParams::RAM_BASE);
}

void SoftBackend::reset(uint64_t reset_pc) {
  hart = {};
  hart.pc = reset_pc;
  csr_init(hart);
}

StepResult SoftBackend::step(const StepRequest &req) {
  if (req.pc != hart.pc)
    throw std::invalid_argument("SoftBackend: expected PC " +
                                std::to_string(hart.pc) + ", got " +
                                std::to_string(req.pc));

  hart.device_mip = sample_interrupts(clint, plic);
  uint64_t old_satp = hart.csr.satp;
  uint64_t inhibit = hart.csr.mcountinhibit;
  ExecContext ctx{hart, memory, mmu, clint, plic, uart};
  auto result = execute(ctx, req);
  update_counters(hart, inhibit, result);

  if (result.fault)
    hart.pc = raise_trap(hart, result.cause, result.tval);
  else
    hart.pc = result.taken ? result.target : req.pc + ctx.len;

  // A pending interrupt sees the new CSR values and saves the next PC.
  uint64_t interrupt = pending_interrupt(hart);
  if (interrupt)
    hart.pc = raise_trap(hart, interrupt, 0);
  fix_sd(hart);

  bool flush = result.fault || interrupt || result.flush || result.fencei ||
               old_satp != hart.csr.satp;
  return {hart.pc,       result.taken, flush,          result.fencei,
          !result.fault, result.mmio,  hart.device_mip};
}

MMUControl HartState::mmu_control() const {
  MMUControl control{
      static_cast<PrivilegeMode>(priv), csr.mstatus, csr.satp, {}, csr.pmpaddr};
  for (unsigned i = 0; i < control.pmpcfg.size(); ++i)
    control.pmpcfg[i] = csr.pmp_word(i);
  return control;
}

MMUContext MMUControl::context() const {
  return {privilege,
          static_cast<PrivilegeMode>((mstatus & MSTATUS_MPP) >> 11),
          bool(mstatus & MSTATUS_MPRV),
          bool(mstatus & MSTATUS_SUM),
          bool(mstatus & MSTATUS_MXR),
          SATP(satp),
          PMP(pmpcfg.data(), pmpaddr.data())};
}

IsaState SoftBackend::isa_state() const {
  IsaState state{};
  for (unsigned i = 0; i < 32; ++i) {
    state.gpr[i] = hart.gpr.read(i);
    state.fpr[i] = hart.fpr[i];
  }
  state.pc = hart.pc;
  state.priv = hart.priv;
  state.mstatus = hart.csr.mstatus;
  state.sstatus =
      hart.csr.mstatus & (MSTATUS_SIE | MSTATUS_SPIE | MSTATUS_SPP |
                          MSTATUS_FS | MSTATUS_SUM | MSTATUS_MXR | MSTATUS_UXL);
  if ((hart.csr.mstatus & MSTATUS_FS) == MSTATUS_FS_DIRTY) {
    state.sstatus |= MSTATUS_SD;
  }
  state.mepc = hart.csr.mepc;
  state.sepc = hart.csr.sepc;
  state.mtval = hart.csr.mtval;
  state.stval = hart.csr.stval;
  state.mtvec = hart.csr.mtvec;
  state.stvec = hart.csr.stvec;
  state.mcause = hart.csr.mcause;
  state.scause = hart.csr.scause;
  state.satp = hart.csr.satp;
  state.mip = hart.mip();
  state.mie = hart.csr.mie;
  state.mscratch = hart.csr.mscratch;
  state.sscratch = hart.csr.sscratch;
  state.mideleg = hart.csr.mideleg;
  state.medeleg = hart.csr.medeleg;
  state.fcsr = hart.csr.fcsr();
  return state;
}
