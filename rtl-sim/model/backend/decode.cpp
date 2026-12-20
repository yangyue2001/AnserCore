/*
 * SPDX-FileCopyrightText: 2026 ECOS Team <ecos-all@ict.ac.cn>
 *
 * SPDX-License-Identifier: MulanPSL-2.0
 */

#include "model/backend/exec.hpp"

namespace backend {

#define INSTR(name, pattern, fmt) ExecResult exec_##name(ExecContext &ctx);
#include "instr/a/a.def"
#include "instr/d/d.def"
#include "instr/f/f.def"
#include "instr/i/i.def"
#include "instr/m/m.def"
#include "instr/priv/priv.def"
#undef INSTR

namespace {

enum class Format { R, R4, I, B, S, U, J, C, SYS, FENCE };

struct Entry {
  uint32_t key = 0;
  uint32_t mask = 0;
  Format fmt;
  Execute exec;

  constexpr Entry(const char *pattern, Format fmt, Execute exec)
      : fmt(fmt), exec(exec) {
    unsigned count = 0;
    for (; *pattern; ++pattern) {
      if (*pattern == ' ')
        continue;
      key = (key << 1) | (*pattern == '1');
      mask = (mask << 1) | (*pattern != '?');
      ++count;
    }
    if (count != 32)
      throw "expected 32 instruction bits";
  }
};

#define INSTR(name, pattern, fmt) {pattern, Format::fmt, exec_##name},
constexpr Entry TABLE[] = {
#include "instr/a/a.def"
#include "instr/d/d.def"
#include "instr/f/f.def"
#include "instr/i/i.def"
#include "instr/m/m.def"
#include "instr/priv/priv.def"
};
#undef INSTR

uint64_t bits(uint32_t value, unsigned hi, unsigned lo) {
  return (static_cast<uint64_t>(value) >> lo) & (~0ull >> (63 - (hi - lo)));
}

uint64_t sext(uint64_t value, unsigned len) {
  uint64_t sign = 1ull << (len - 1);
  uint64_t mask = (len == 64) ? ~0ull : (1ull << len) - 1ull;
  value &= mask;
  if ((value & sign) != 0) {
    return value | ~mask;
  }
  return value;
}

uint64_t imm_i(uint32_t inst) { return sext(bits(inst, 31, 20), 12); }

uint64_t imm_s(uint32_t inst) {
  return sext((bits(inst, 31, 25) << 5) | bits(inst, 11, 7), 12);
}

uint64_t imm_b(uint32_t inst) {
  uint64_t raw = (bits(inst, 31, 31) << 12) | (bits(inst, 7, 7) << 11) |
                 (bits(inst, 30, 25) << 5) | (bits(inst, 11, 8) << 1);
  return sext(raw, 13);
}

uint64_t imm_u(uint32_t inst) {
  return static_cast<uint64_t>(static_cast<int32_t>(inst & 0xfffff000u));
}

uint64_t imm_j(uint32_t inst) {
  uint64_t raw = (bits(inst, 31, 31) << 20) | (bits(inst, 19, 12) << 12) |
                 (bits(inst, 20, 20) << 11) | (bits(inst, 30, 21) << 1);
  return sext(raw, 21);
}

uint64_t format_imm(uint32_t inst, Format fmt) {
  switch (fmt) {
  case Format::I:
    return imm_i(inst);
  case Format::S:
    return imm_s(inst);
  case Format::B:
    return imm_b(inst);
  case Format::U:
    return imm_u(inst);
  case Format::J:
    return imm_j(inst);
  case Format::C:
    return bits(inst, 31, 20); // Unsigned CSR address.
  default:
    return 0;
  }
}

} // namespace

Execute decode(uint32_t inst, Operands &operands) {
  for (const Entry &entry : TABLE) {
    if ((inst & entry.mask) != entry.key) {
      continue;
    }
    operands.rd = static_cast<uint8_t>(bits(inst, 11, 7));
    operands.rs1 = static_cast<uint8_t>(bits(inst, 19, 15));
    operands.rs2 = static_cast<uint8_t>(bits(inst, 24, 20));
    operands.rs3 = static_cast<uint8_t>(bits(inst, 31, 27));
    operands.rm = static_cast<uint8_t>(bits(inst, 14, 12));
    operands.imm = format_imm(inst, entry.fmt);
    return entry.exec;
  }
  return nullptr;
}

} // namespace backend
