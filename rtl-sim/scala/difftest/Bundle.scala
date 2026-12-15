// SPDX-FileCopyrightText: 2026 ECOS Team <ecos-all@ict.ac.cn>
//
// SPDX-License-Identifier: MulanPSL-2.0

package difftest

import chisel3._

// chisel3._ also brings in chisel3.probe. Use the root package.
import _root_.probe.ProbeBundle

abstract class DifftestBundle extends ProbeBundle {}

// One committed instruction. Index 0 is the oldest. skip copies this cycle's
// architectural state into the reference instead of comparing.
class DiffArchCommitInfo extends Bundle {
  val valid = Bool()
  val skip = Bool()
}

// Architectural CSRs after this cycle's commits. sstatus is the visible
// S-mode view. The reference keeps that view in mstatus, not a second copy.
class DiffCSR extends Bundle {
  val privilege = UInt(64.W)
  val mstatus = UInt(64.W)
  val sstatus = UInt(64.W)
  val mepc = UInt(64.W)
  val sepc = UInt(64.W)
  val mtval = UInt(64.W)
  val stval = UInt(64.W)
  val mtvec = UInt(64.W)
  val stvec = UInt(64.W)
  val mcause = UInt(64.W)
  val scause = UInt(64.W)
  val satp = UInt(64.W)
  val mip = UInt(64.W)
  val mie = UInt(64.W)
  val mscratch = UInt(64.W)
  val sscratch = UInt(64.W)
  val mideleg = UInt(64.W)
  val medeleg = UInt(64.W)
  val fcsr = UInt(64.W)
}

// valid is only ProbeExt.enable. Delay shifts it with the payload.
// The DPI call itself is the sample, so valid is not one of the words.
// xrf, frf, csr, and pc are the architectural state after these commits.
class DiffArchCommit(commitWidth: Int = 1) extends DifftestBundle {
  require(commitWidth > 0)
  val valid = Bool()
  val commit = Vec(commitWidth, new DiffArchCommitInfo)
  val xrf = Vec(32, UInt(64.W))
  val frf = Vec(32, UInt(64.W))
  val csr = new DiffCSR
  val pc = UInt(64.W)
}
