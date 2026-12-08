// SPDX-FileCopyrightText: 2026 ECOS Team <ecos-all@ict.ac.cn>
//
// SPDX-License-Identifier: MulanPSL-2.0

package utils

import chisel3._
import chisel3.util.log2Ceil
import chisel3.simulator.scalatest.ChiselSim
import org.scalatest.funsuite.AnyFunSuite

class OneHotQueuePtrProbe(entries: Int) extends Module {
  val ptr = IO(Input(new OneHotQueuePtr(entries, withFlag = true)))
  val step = IO(Input(UInt(log2Ceil(entries + 1).W)))
  val next = IO(Output(chiselTypeOf(ptr)))
  val wrap = IO(Output(Bool()))
  val (advanced, wrapped) = ptr.advanceWithWrap(step)
  next := advanced
  wrap := wrapped
}

class OneHotQueuePtrTest extends AnyFunSuite with ChiselSim {
  override def buildDir = svsim.Workspace.getProjectRootOrCwd.resolve("out/chiselsim")

  for (entries <- Seq(1, 6, 8, 12)) {
    test(s"one-hot position, carry and flag for $entries entries") {
      simulate(new OneHotQueuePtrProbe(entries)) { dut =>
        for (pos <- 0 until entries; step <- 0 to entries; flag <- Seq(false, true)) {
          dut.ptr.valueOH.poke((BigInt(1) << pos).U)
          dut.ptr.flag.get.poke(flag.B)
          dut.step.poke(step.U)
          val wrapped = pos + step >= entries
          dut.next.valueOH.expect((BigInt(1) << ((pos + step) % entries)).U)
          dut.wrap.expect(wrapped.B)
          dut.next.flag.get.expect((flag ^ wrapped).B)
        }
      }
    }
  }
}
