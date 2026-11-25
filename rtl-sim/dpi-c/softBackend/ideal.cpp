#include "dpi-c/softBackend/ideal.h"

#include <cinttypes>
#include <cstdio>
#include <cstdlib>

#include "dpi-c/difftest/difftest.h"
#include "dpi-c/soft_clint/clint_dpi.h"
#include "dpi-c/soft_plic/plic_dpi.h"
#include "dpi-c/soft_uart/uart_dpi.h"
#include "session/options.h"
#include "session/session.h"

namespace {

constexpr uint64_t kResetPc = 0x80000000ull;
constexpr unsigned kUartSource = 10;
constexpr unsigned kMachineContext = 0;
constexpr unsigned kSupervisorContext = 1;

void update_devices(IdealHart &hart) {
  uart_update();
  clint_update();
  if (uart_irq_pending())
    plic_set_source(kUartSource);
  plic_update();
  hart.hw_msip = clint_software_pending(0);
  hart.hw_mtip = clint_timer_pending(0);
  hart.hw_meip = plic_irq_pending(kMachineContext);
  hart.hw_seip = plic_irq_pending(kSupervisorContext);
}

uint64_t pending_interrupt(const IdealHart &hart) {
  const uint64_t pending = hart.mip() & hart.csr.mie;
  uint64_t eligible = 0;
  if (hart.priv < 3 || (hart.csr.mstatus & kMstatusMie)) {
    eligible = pending & ~hart.csr.mideleg;
  }
  if (!eligible && (hart.priv == 0 ||
                    (hart.priv == 1 && (hart.csr.mstatus & kMstatusSie)))) {
    eligible = pending & hart.csr.mideleg;
  }
  for (unsigned code : {kMei, kMsi, kMti, kSei, kSsi, kSti}) {
    if (eligible & (1ull << code))
      return kInterrupt | code;
  }
  return 0;
}

struct IdealConfig {
  bool enable = false;
};

IdealConfig config;
SoftBackend *current = nullptr;

bool same_inst(uint32_t dut, uint32_t mem) {
  if ((mem & 0x3u) != 0x3u) {
    return (dut & 0xffffu) == (mem & 0xffffu);
  }
  return dut == mem;
}

} // namespace

SoftBackend::SoftBackend() {
  reset();
  ideal_decode_init();
  current = this;
}

SoftBackend::~SoftBackend() {
  if (current == this) {
    current = nullptr;
  }
}

void SoftBackend::reset() {
  hart_ = {};
  hart_.pc = kResetPc;
  hart_.priv = 3;
  csr_init(hart_);
}

bool SoftBackend::decode(ExecContext *ctx, uint32_t raw,
                         IdealDecoded *decoded) {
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
                 "softbackend pc mismatch: pc=0x%" PRIx64 " hart=0x%" PRIx64
                 "\n",
                 pc, hart_.pc);
    session_fail();
    return {};
  }
  update_devices(hart_);
  StepResult step_result;
  const uint64_t interrupt = pending_interrupt(hart_);
  if (interrupt) {
    if (auto* difftest = current_difftest()) {
      difftest->set_irq_lines(hart_.hw_msip, hart_.hw_mtip, hart_.hw_meip, hart_.hw_seip);
    }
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

void register_ideal_options(OptionSet &options) {
  options.add("ideal", &config.enable, "enable the soft backend");
}

std::unique_ptr<DpiModule> create_ideal() {
  if (!config.enable) {
    return nullptr;
  }
  return std::make_unique<SoftBackend>();
}

extern "C" void
ideal_backend_inst(uint64_t pc, unsigned int inst, unsigned char page_fault,
                   unsigned char access_fault, unsigned char *taken,
                   uint64_t *target, uint64_t *gpr, uint64_t *fpr,
                   uint64_t *csr, uint64_t *state_pc, unsigned char *mmio,
                   unsigned char *flush, unsigned char *fencei) {
  if (current == nullptr) {
    std::fprintf(stderr, "ideal_backend_inst called without --ideal\n");
    std::abort();
  }
  StepResult step_result = current->step(pc, inst, page_fault, access_fault);
  IsaState state = current->isa_state();
  *taken = step_result.taken ? 1 : 0;
  *target = step_result.target;
  *mmio = step_result.mmio ? 1 : 0;
  *flush = step_result.flush ? 1 : 0;
  *fencei = step_result.fencei ? 1 : 0;
  for (int i = 0; i < 32; ++i) {
    gpr[i] = state.gpr[i];
    fpr[i] = state.fpr[i];
  }
  const uint64_t fields[] = {
      state.priv,     state.mstatus, state.sstatus, state.mepc,  state.sepc,
      state.mtval,    state.stval,   state.mtvec,   state.stvec, state.mcause,
      state.scause,   state.satp,    state.mip,     state.mie,   state.mscratch,
      state.sscratch, state.mideleg, state.medeleg, state.fcsr,
  };
  static_assert(sizeof(fields) / sizeof(fields[0]) == 19, "csr count");
  for (int i = 0; i < 19; ++i) {
    csr[i] = fields[i];
  }
  *state_pc = state.pc;
}
