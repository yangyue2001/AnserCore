// SPDX-FileCopyrightText: 2026 ECOS Team <ecos-all@ict.ac.cn>
//
// SPDX-License-Identifier: MulanPSL-2.0

package ansercore.frontend.bpu.phr

import chisel3._
import chisel3.simulator.scalatest.ChiselSim
import org.scalatest.funsuite.AnyFunSuite

class PHRTest extends AnyFunSuite with ChiselSim {
  override def buildDir = svsim.Workspace.getProjectRootOrCwd.resolve("out/chiselsim")

  test("checkpoint, restore and incremental folds agree with a logical shift register") {
    simulate(new PHR) { dut =>
      case class State(history: BigInt, ptr: Int)
      val zero = State(0, 0)
      var current = zero
      val random = new scala.util.Random(42)
      def mask(width: Int): BigInt = (BigInt(1) << width) - 1
      def lowChunk(state: State, age: Int): BigInt =
        (state.history >> (age * dut.Shamt)) & mask(dut.Shamt)

      def driveCheckpoint(port: PHRCheckpoint, state: State): Unit = {
        port.nextWritePtr.value.poke(state.ptr.U)
        for (age <- port.savedLowChunks.indices) port.savedLowChunks(age).poke(lowChunk(state, age).U)
      }

      def expectFolds(port: PHRAllFoldedHistories, history: BigInt): Unit = {
        port.allHist.foreach { hist =>
          val info = hist.foldInfo
          val expected = (0 until info.HistoryLength).foldLeft(BigInt(0)) { (value, bit) =>
            if (history.testBit(bit)) value.flipBit(bit % info.FoldedLength) else value
          }
          hist.foldedHist.expect(expected.U)
        }
      }

      // Drive different PC pairs on competing inputs so that a priority error is observable.
      def drivePath(port: PHRPath): BigInt = {
        val pc = BigInt(dut.PCWidth, random)
        val target = BigInt(dut.PCWidth, random)
        port.startPC.poke(pc.U)
        port.target.poke(target.U)
        ((pc ^ target) >> 1) & mask(dut.HashWidth)
      }

      def cycle(
        update: Boolean = false,
        recover: Option[(State, Boolean)] = None,
        train: Option[State] = None,
      ): Unit = {
        dut.io.update.valid.poke(update.B)
        dut.io.recover.valid.poke(recover.isDefined.B)
        dut.io.recover.bits.taken.poke(recover.exists(_._2).B)
        driveCheckpoint(dut.io.recover.bits.checkpoint, recover.map(_._1).getOrElse(zero))
        driveCheckpoint(dut.io.trainCheckpoint, train.getOrElse(current))

        val updateHash = drivePath(dut.io.update.bits)
        val recoveryHash = drivePath(dut.io.recover.bits.path)
        val (base, taken) = recover.getOrElse((current, update))
        val hash = if (recover.isDefined) recoveryHash else updateHash
        val next = if (taken) State(
          ((base.history << dut.Shamt) ^ hash) & mask(dut.MaxHistoryBits),
          (base.ptr + 1) % dut.RingChunks,
        ) else base

        expectFolds(dut.io.predictionFoldedPHR, next.history)
        expectFolds(dut.io.trainFoldedPHR, train.getOrElse(current).history)
        dut.io.checkpoint.nextWritePtr.value.expect(current.ptr.U)
        for (age <- dut.io.checkpoint.savedLowChunks.indices)
          dut.io.checkpoint.savedLowChunks(age).expect(lowChunk(current, age).U)
        dut.clock.step()
        current = next
      }

      // Keep a saved FTQ entry live across ring wrap up to the full reservation distance.
      for (_ <- 0 until dut.RingChunks - 2) cycle(update = true)
      val saved = current
      for (_ <- 0 until dut.FTQSize + dut.PipelineReserveChunks)
        cycle(update = true, train = Some(saved))

      cycle(update = true, recover = Some(saved -> false), train = Some(saved))
      cycle()
      cycle(recover = Some(saved -> true))
      val afterTaken = current
      cycle(update = true)
      cycle(update = true, recover = Some(afterTaken -> true), train = Some(saved))
      cycle(recover = Some(saved -> false))
      cycle()
    }
  }
}
