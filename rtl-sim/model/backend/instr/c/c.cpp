/*
 * SPDX-FileCopyrightText: 2026 ECOS Team <ecos-all@ict.ac.cn>
 *
 * SPDX-License-Identifier: MulanPSL-2.0
 */

#include "model/backend/exec.hpp"

namespace backend {

namespace {

uint64_t bits(uint32_t value, unsigned hi, unsigned lo) {
  return (static_cast<uint64_t>(value) >> lo) & (~0ull >> (63 - (hi - lo)));
}

uint64_t bit(uint32_t value, unsigned index) {
  return bits(value, index, index);
}

int32_t sext(uint32_t value, unsigned len) {
  uint32_t sign = 1u << (len - 1);
  uint32_t mask = (len == 32) ? 0xffffffffu : (1u << len) - 1u;
  value &= mask;
  if ((value & sign) != 0) {
    return static_cast<int32_t>(value | ~mask);
  }
  return static_cast<int32_t>(value);
}

uint32_t imm_op(unsigned opcode, unsigned funct3, unsigned rd, unsigned rs1,
                int32_t imm) {
  return ((static_cast<uint32_t>(imm) & 0xfffu) << 20) | (rs1 << 15) |
         (funct3 << 12) | (rd << 7) | opcode;
}

uint32_t reg_op(unsigned opcode, unsigned funct3, unsigned funct7, unsigned rd,
                unsigned rs1, unsigned rs2) {
  return (funct7 << 25) | (rs2 << 20) | (rs1 << 15) | (funct3 << 12) |
         (rd << 7) | opcode;
}

uint32_t store(unsigned funct3, unsigned rs1, unsigned rs2, unsigned imm) {
  return ((imm >> 5) << 25) | (rs2 << 20) | (rs1 << 15) | (funct3 << 12) |
         ((imm & 31u) << 7) | 0x23u;
}

uint32_t branch(unsigned funct3, unsigned rs1, uint32_t imm) {
  return (((imm >> 12) & 1u) << 31) | (((imm >> 5) & 63u) << 25) | (rs1 << 15) |
         (funct3 << 12) | (((imm >> 1) & 15u) << 8) |
         (((imm >> 11) & 1u) << 7) | 0x63u;
}

uint32_t jump(uint32_t imm) {
  return (((imm >> 20) & 1u) << 31) | (((imm >> 1) & 1023u) << 21) |
         (((imm >> 11) & 1u) << 20) | (((imm >> 12) & 255u) << 12) | 0x6fu;
}

enum Kind {
  ADDI4SPN,
  FLD,
  FSD,
  FLDSP,
  FSDSP,
  LW,
  LD,
  SW,
  SD,
  NOP,
  ADDI,
  ADDIW,
  LI,
  ADDI16SP,
  LUI,
  SRLI,
  SRAI,
  ANDI,
  SUB,
  XOR,
  OR,
  AND,
  SUBW,
  ADDW,
  J,
  BEQZ,
  BNEZ,
  SLLI,
  LWSP,
  LDSP,
  JR,
  MV,
  EBREAK,
  JALR,
  ADD,
  SWSP,
  SDSP
};

struct Entry {
  uint16_t key;
  uint16_t mask;
  Kind kind;
};

constexpr Entry ENTRIES[] = {
    {0x0000, 0xe003, ADDI4SPN}, {0x2000, 0xe003, FLD},
    {0xa000, 0xe003, FSD},      {0x2002, 0xe003, FLDSP},
    {0xa002, 0xe003, FSDSP},    {0x4000, 0xe003, LW},
    {0x6000, 0xe003, LD},       {0xc000, 0xe003, SW},
    {0xe000, 0xe003, SD},       {0x0001, 0xffff, NOP},
    {0x0001, 0xe003, ADDI},     {0x2001, 0xe003, ADDIW},
    {0x4001, 0xe003, LI},       {0x6101, 0xef83, ADDI16SP},
    {0x6001, 0xe003, LUI},      {0x8001, 0xec03, SRLI},
    {0x8401, 0xec03, SRAI},     {0x8801, 0xec03, ANDI},
    {0x8c01, 0xfc63, SUB},      {0x8c21, 0xfc63, XOR},
    {0x8c41, 0xfc63, OR},       {0x8c61, 0xfc63, AND},
    {0x9c01, 0xfc63, SUBW},     {0x9c21, 0xfc63, ADDW},
    {0xa001, 0xe003, J},        {0xc001, 0xe003, BEQZ},
    {0xe001, 0xe003, BNEZ},     {0x0002, 0xe003, SLLI},
    {0x4002, 0xe003, LWSP},     {0x6002, 0xe003, LDSP},
    {0x8002, 0xf07f, JR},       {0x8002, 0xf003, MV},
    {0x9002, 0xffff, EBREAK},   {0x9002, 0xf07f, JALR},
    {0x9002, 0xf003, ADD},      {0xc002, 0xe003, SWSP},
    {0xe002, 0xe003, SDSP},
};

bool expand(uint16_t parcel, Kind kind, uint32_t *out) {
  unsigned rd = static_cast<unsigned>(bits(parcel, 11, 7));
  unsigned rs2 = static_cast<unsigned>(bits(parcel, 6, 2));
  unsigned rp = 8u + static_cast<unsigned>(bits(parcel, 9, 7));
  unsigned r2p = 8u + static_cast<unsigned>(bits(parcel, 4, 2));
  unsigned ci = (static_cast<unsigned>(bit(parcel, 12)) << 5) |
                static_cast<unsigned>(bits(parcel, 6, 2));
  int32_t simm = sext(ci, 6);
  unsigned word_offset = (static_cast<unsigned>(bits(parcel, 12, 10)) << 3) |
                         (static_cast<unsigned>(bit(parcel, 6)) << 2) |
                         (static_cast<unsigned>(bit(parcel, 5)) << 6);
  unsigned double_offset = (static_cast<unsigned>(bits(parcel, 12, 10)) << 3) |
                           (static_cast<unsigned>(bits(parcel, 6, 5)) << 6);
  unsigned imm = 0;
  uint32_t expanded = 0;
  switch (kind) {
  case ADDI4SPN:
    imm = (static_cast<unsigned>(bits(parcel, 12, 11)) << 4) |
          (static_cast<unsigned>(bits(parcel, 10, 7)) << 6) |
          (static_cast<unsigned>(bit(parcel, 6)) << 2) |
          (static_cast<unsigned>(bit(parcel, 5)) << 3);
    if (imm == 0)
      return false;
    expanded = imm_op(0x13, 0, r2p, 2, static_cast<int32_t>(imm));
    break;
  case FLD:
    expanded = imm_op(0x07, 3, r2p, rp, static_cast<int32_t>(double_offset));
    break;
  case FSD:
    expanded = (store(3, rp, r2p, double_offset) & ~0x7fu) | 0x27u;
    break;
  case FLDSP:
    imm = (static_cast<unsigned>(bit(parcel, 12)) << 5) |
          (static_cast<unsigned>(bits(parcel, 6, 5)) << 3) |
          (static_cast<unsigned>(bits(parcel, 4, 2)) << 6);
    expanded = imm_op(0x07, 3, rd, 2, static_cast<int32_t>(imm));
    break;
  case FSDSP:
    imm = (static_cast<unsigned>(bits(parcel, 12, 10)) << 3) |
          (static_cast<unsigned>(bits(parcel, 9, 7)) << 6);
    expanded = (store(3, 2, rs2, imm) & ~0x7fu) | 0x27u;
    break;
  case LW:
    expanded = imm_op(0x03, 2, r2p, rp, static_cast<int32_t>(word_offset));
    break;
  case LD:
    expanded = imm_op(0x03, 3, r2p, rp, static_cast<int32_t>(double_offset));
    break;
  case SW:
    expanded = store(2, rp, r2p, word_offset);
    break;
  case SD:
    expanded = store(3, rp, r2p, double_offset);
    break;
  case NOP:
    expanded = 0x13;
    break;
  case ADDI:
    expanded = imm_op(0x13, 0, rd, rd, simm);
    break;
  case ADDIW:
    if (rd == 0)
      return false;
    expanded = imm_op(0x1b, 0, rd, rd, simm);
    break;
  case LI:
    expanded = imm_op(0x13, 0, rd, 0, simm);
    break;
  case ADDI16SP:
    imm = (static_cast<unsigned>(bit(parcel, 12)) << 9) |
          (static_cast<unsigned>(bit(parcel, 6)) << 4) |
          (static_cast<unsigned>(bit(parcel, 5)) << 6) |
          (static_cast<unsigned>(bits(parcel, 4, 3)) << 7) |
          (static_cast<unsigned>(bit(parcel, 2)) << 5);
    if (imm == 0)
      return false;
    expanded = imm_op(0x13, 0, 2, 2, sext(imm, 10));
    break;
  case LUI:
    if (ci == 0 || rd == 0)
      return false;
    expanded =
        ((static_cast<uint32_t>(simm) & 0xfffffu) << 12) | (rd << 7) | 0x37u;
    break;
  case SRLI:
    if (ci == 0)
      return false;
    expanded = imm_op(0x13, 5, rp, rp, static_cast<int32_t>(ci));
    break;
  case SRAI:
    if (ci == 0)
      return false;
    expanded = imm_op(0x13, 5, rp, rp, static_cast<int32_t>(0x400u | ci));
    break;
  case ANDI:
    expanded = imm_op(0x13, 7, rp, rp, simm);
    break;
  case SUB:
    expanded = reg_op(0x33, 0, 0x20, rp, rp, r2p);
    break;
  case XOR:
    expanded = reg_op(0x33, 4, 0, rp, rp, r2p);
    break;
  case OR:
    expanded = reg_op(0x33, 6, 0, rp, rp, r2p);
    break;
  case AND:
    expanded = reg_op(0x33, 7, 0, rp, rp, r2p);
    break;
  case SUBW:
    expanded = reg_op(0x3b, 0, 0x20, rp, rp, r2p);
    break;
  case ADDW:
    expanded = reg_op(0x3b, 0, 0, rp, rp, r2p);
    break;
  case J:
    imm = (static_cast<unsigned>(bit(parcel, 12)) << 11) |
          (static_cast<unsigned>(bit(parcel, 11)) << 4) |
          (static_cast<unsigned>(bits(parcel, 10, 9)) << 8) |
          (static_cast<unsigned>(bit(parcel, 8)) << 10) |
          (static_cast<unsigned>(bit(parcel, 7)) << 6) |
          (static_cast<unsigned>(bit(parcel, 6)) << 7) |
          (static_cast<unsigned>(bits(parcel, 5, 3)) << 1) |
          (static_cast<unsigned>(bit(parcel, 2)) << 5);
    expanded = jump(static_cast<uint32_t>(sext(imm, 12)));
    break;
  case BEQZ:
  case BNEZ:
    imm = (static_cast<unsigned>(bit(parcel, 12)) << 8) |
          (static_cast<unsigned>(bits(parcel, 11, 10)) << 3) |
          (static_cast<unsigned>(bits(parcel, 6, 5)) << 6) |
          (static_cast<unsigned>(bits(parcel, 4, 3)) << 1) |
          (static_cast<unsigned>(bit(parcel, 2)) << 5);
    expanded =
        branch(kind == BEQZ ? 0 : 1, rp, static_cast<uint32_t>(sext(imm, 9)));
    break;
  case SLLI:
    if (ci == 0)
      return false;
    expanded = imm_op(0x13, 1, rd, rd, static_cast<int32_t>(ci));
    break;
  case LWSP:
    if (rd == 0)
      return false;
    imm = (static_cast<unsigned>(bit(parcel, 12)) << 5) |
          (static_cast<unsigned>(bits(parcel, 6, 4)) << 2) |
          (static_cast<unsigned>(bits(parcel, 3, 2)) << 6);
    expanded = imm_op(0x03, 2, rd, 2, static_cast<int32_t>(imm));
    break;
  case LDSP:
    if (rd == 0)
      return false;
    imm = (static_cast<unsigned>(bit(parcel, 12)) << 5) |
          (static_cast<unsigned>(bits(parcel, 6, 5)) << 3) |
          (static_cast<unsigned>(bits(parcel, 4, 2)) << 6);
    expanded = imm_op(0x03, 3, rd, 2, static_cast<int32_t>(imm));
    break;
  case JR:
    if (rd == 0)
      return false;
    expanded = imm_op(0x67, 0, 0, rd, 0);
    break;
  case MV:
    if (rd == 0 || rs2 == 0)
      return false;
    expanded = reg_op(0x33, 0, 0, rd, 0, rs2);
    break;
  case EBREAK:
    expanded = 0x00100073u;
    break;
  case JALR:
    if (rd == 0)
      return false;
    expanded = imm_op(0x67, 0, 1, rd, 0);
    break;
  case ADD:
    if (rd == 0 || rs2 == 0)
      return false;
    expanded = reg_op(0x33, 0, 0, rd, rd, rs2);
    break;
  case SWSP:
    imm = (static_cast<unsigned>(bits(parcel, 12, 9)) << 2) |
          (static_cast<unsigned>(bits(parcel, 8, 7)) << 6);
    expanded = store(2, 2, rs2, imm);
    break;
  case SDSP:
    imm = (static_cast<unsigned>(bits(parcel, 12, 10)) << 3) |
          (static_cast<unsigned>(bits(parcel, 9, 7)) << 6);
    expanded = store(3, 2, rs2, imm);
    break;
  }
  *out = expanded;
  return true;
}

} // namespace

int widen(uint32_t inst, uint32_t *widened) {
  if ((inst & 0x3u) == 0x3u) {
    *widened = inst;
    return 4;
  }
  uint16_t parcel = static_cast<uint16_t>(inst);
  for (const Entry &entry : ENTRIES) {
    if ((parcel & entry.mask) == entry.key) {
      if (!expand(parcel, entry.kind, widened)) {
        return 0;
      }
      return 2;
    }
  }
  return 0;
}

} // namespace backend
