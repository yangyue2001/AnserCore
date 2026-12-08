// SPDX-FileCopyrightText: 2026 ECOS Team <ecos-all@ict.ac.cn>
// SPDX-License-Identifier: MulanPSL-2.0
package ansercore.frontend.bpu.tage

import chisel3._
import chisel3.simulator.scalatest.ChiselSim
import org.scalatest.funsuite.AnyFunSuite

class TAGETrainTestTop extends TAGE {
  val taggedWrites = IO(Output(UInt(NumTables.W)))
  val taggedReads = IO(Output(UInt(NumTables.W)))
  val baseWriteMask = IO(Output(UInt(NumBr.W)))
  val baseRead = IO(Output(Bool()))
  taggedWrites := VecInit(tables.map(_.io.trainWriteReq.valid)).asUInt
  taggedReads := VecInit(tables.map(_.io.trainReadReq.valid)).asUInt
  baseWriteMask := Mux(baseTable.io.trainWriteReq.valid, baseTable.io.trainWriteReq.bits.brMask, 0.U)
  baseRead := baseTable.io.trainReadReq.valid
}

class TAGETrainTest extends AnyFunSuite with ChiselSim {
  override def buildDir = svsim.Workspace.getProjectRootOrCwd.resolve("out/chiselsim")

  test("S2 combines the external PC and folded history with each FTB offset") {
    simulate(new TAGE) { dut =>
      val io = dut.io
      val req = io.predictReq
      io.tageTrain.valid.poke(false.B)
      io.s1Fire.poke(false.B)
      req.valid.poke(false.B)
      dut.clock.step(dut.BaseTableSets + 1)

      def driveLookup(pc: UInt, phr: TAGEAllFoldedHistories, pcTag: Int, fold0: Int, fold1: Int): Unit = {
        val tagLo = dut.BankPCLow + dut.SetIdxWidth(dut.TableInfos.last)
        pc.poke((BigInt(pcTag) << tagLo).U)
        phr.hist.foreach { hist =>
          hist.forIdx.poke(0.U)
          hist.forTag(0).poke(fold0.U)
          hist.forTag(1).poke(fold1.U)
        }
      }

      // SRAM tags reset to zero. The last table hits when offset equals its PC/history tag.
      req.valid.poke(true.B)
      driveLookup(req.bits.pc, req.bits.predPHR, pcTag = 1, fold0 = 3, fold1 = 0) // A: base tag 2
      req.ready.expect(true.B)
      dut.clock.step()
      req.valid.poke(false.B)
      driveLookup(req.bits.pc, req.bits.predPHR, pcTag = 3, fold0 = 4, fold1 = 0)
      dut.clock.step(2) // A waits in S1.

      driveLookup(req.bits.pc, req.bits.predPHR, pcTag = 2, fold0 = 4, fold1 = 2) // B: base tag 4
      req.valid.poke(true.B)
      req.ready.expect(true.B)
      io.s1Fire.poke(true.B)
      dut.clock.step() // Accept B as A moves to S2.
      driveLookup(io.s2PC, io.s2PHR, pcTag = 1, fold0 = 3, fold1 = 0)
      io.s2Offset(0).poke(2.U)
      io.s2Offset(1).poke(4.U)
      io.meta(0).providerValid.expect(true.B)
      io.meta(0).providerTableIdx.expect((dut.NumTables - 1).U)
      io.meta(1).providerValid.expect(false.B)

      req.valid.poke(false.B)
      driveLookup(req.bits.pc, req.bits.predPHR, pcTag = 3, fold0 = 4, fold1 = 0)
      dut.clock.step() // B moves to S2.
      driveLookup(io.s2PC, io.s2PHR, pcTag = 2, fold0 = 4, fold1 = 2)
      io.meta(0).providerValid.expect(false.B)
      io.meta(1).providerValid.expect(true.B)
      io.meta(1).providerTableIdx.expect((dut.NumTables - 1).U)
      io.s2Offset(0).poke(4.U)
      io.s2Offset(1).poke(2.U)
      io.meta(0).providerValid.expect(true.B)
      io.meta(1).providerValid.expect(false.B)
      // Change each external operand independently with the same registered SRAM response.
      driveLookup(io.s2PC, io.s2PHR, pcTag = 4, fold0 = 4, fold1 = 2)
      io.meta(0).providerValid.expect(false.B)
      io.meta(1).providerValid.expect(true.B)
      driveLookup(io.s2PC, io.s2PHR, pcTag = 4, fold0 = 2, fold1 = 2)
      io.meta(0).providerValid.expect(true.B)
      io.meta(1).providerValid.expect(false.B)
    }
  }

  test("S0 direct write and S2 reread train both slots through the SRAM ports") {
    simulate(new TAGETrainTestTop) { dut =>
      val io = dut.io
      val train = io.tageTrain
      val predict = io.predictReq
      val pc = 4
      def history(phr: TAGEAllFoldedHistories, seed: Int = 1): Unit = phr.hist.zipWithIndex.foreach { case (hist, i) =>
        hist.forIdx.poke((seed + i).U)
        hist.forTag(0).poke((seed * 8 + i).U)
        hist.forTag(1).poke((seed * 2).U)
      }
      history(train.bits.phr)
      history(predict.bits.predPHR)
      history(io.s2PHR)
      io.s2PC.poke(pc.U)
      train.valid.poke(false.B)
      train.bits.startPC.poke(pc.U)
      predict.valid.poke(false.B)
      predict.bits.pc.poke(pc.U)
      io.s1Fire.poke(false.B)
      for ((branch, slot) <- train.bits.branches.zipWithIndex) {
        branch.valid.poke(true.B)
        branch.offset.poke((slot + 1).U)
        branch.actualTaken.poke(true.B)
        branch.mispredict.poke(false.B)
        branch.meta.providerValid.poke(false.B)
        branch.meta.baseCtr.value.poke(0.U)
        io.s2Offset(slot).poke((slot + 1).U)
      }
      dut.clock.step(dut.BaseTableSets + 1)
      train.ready.expect(true.B)

      def ports(read: Boolean, tagged: Int, base: Int): Unit = {
        dut.taggedReads.expect((if (read) (1 << dut.NumTables) - 1 else 0).U)
        dut.baseRead.expect(read.B)
        dut.taggedWrites.expect(tagged.U)
        dut.baseWriteMask.expect(base.U)
      }
      def predictBlock(): Unit = {
        predict.valid.poke(true.B)
        predict.ready.expect(true.B)
        dut.clock.step()
        predict.valid.poke(false.B)
        io.s1Fire.poke(true.B)
        dut.clock.step()
        io.s1Fire.poke(false.B)
      }

      // Two committed blocks end at different taken slots. Each updates only its saved base lane.
      train.valid.poke(true.B)
      train.bits.branches.foreach(_.mispredict.poke(false.B))
      train.bits.branches.foreach(_.meta.baseCtr.value.poke(2.U))
      train.bits.branches(1).valid.poke(false.B)
      ports(read = false, tagged = 0, base = 1)
      predict.ready.expect(false.B)
      predict.bits.pc.poke((pc + 1).U)
      predict.ready.expect(true.B)
      dut.clock.step()
      train.bits.branches(0).valid.poke(false.B)
      train.bits.branches(1).valid.poke(true.B)
      ports(read = false, tagged = 0, base = 2)
      dut.clock.step()
      train.valid.poke(false.B)
      predict.bits.pc.poke(pc.U)
      ports(read = false, tagged = 0, base = 0)
      predictBlock()
      io.meta.foreach(_.baseCtr.value.expect(3.U))

      // Poison the saved provider. Both actual offsets miss in SRAM, so use the base and allocate.
      train.bits.branches.foreach { b =>
        b.valid.poke(true.B)
        b.mispredict.poke(true.B)
        b.meta.providerValid.poke(true.B)
        b.meta.providerTableIdx.poke(3.U)
        b.actualTaken.poke(false.B)
      }
      train.valid.poke(true.B)
      ports(read = true, tagged = 0, base = 0)
      dut.clock.step()
      train.ready.expect(false.B)
      ports(read = false, tagged = 0, base = 0)
      dut.clock.step()
      train.ready.expect(false.B)
      ports(read = false, tagged = 1, base = 3)
      dut.clock.step()
      train.valid.poke(false.B)
      ports(read = false, tagged = 0, base = 0)
      predictBlock()
      for ((meta, slot) <- io.meta.zipWithIndex) {
        meta.providerTableIdx.expect(0.U)
        meta.providerValid.expect(true.B)
        meta.providerTableWayIdx.get.expect(slot.U)
        meta.providerCtr.value.expect(3.U)
        meta.baseCtr.value.expect(2.U)
        io.prediction(slot).expect(false.B)
      }

      // Strengthen the two different ways in the same table using only prediction-time meta.
      for ((b, slot) <- train.bits.branches.zipWithIndex) {
        b.meta.providerTableIdx.poke(0.U)
        b.meta.providerTableWayIdx.get.poke(slot.U)
        b.meta.providerCtr.value.poke(3.U)
        b.meta.providerUseful.value.poke(0.U)
        b.meta.diff.poke(true.B)
        b.actualTaken.poke((slot == 1).B)
      }
      train.bits.branches.foreach(_.mispredict.poke(false.B))
      train.valid.poke(true.B)
      ports(read = false, tagged = 1, base = 0)
      dut.clock.step()
      train.valid.poke(false.B)
      predictBlock()
      io.meta(0).providerCtr.value.expect(2.U)
      io.meta(1).providerCtr.value.expect(4.U)
      io.meta(0).providerUseful.value.expect(1.U)
      io.meta(1).providerUseful.value.expect(0.U)

      // A FetchBlock without an executed conditional branch performs no TAGE update.
      train.bits.startPC.poke((pc + 4).U)
      train.bits.branches.foreach(_.valid.poke(false.B))
      train.valid.poke(true.B)
      ports(read = false, tagged = 0, base = 0)
      train.ready.expect(true.B)
      dut.clock.step()
      train.valid.poke(false.B)
      predictBlock()

      // On the next miss, find the actual provider again even when saved meta says base.
      train.bits.startPC.poke(pc.U)
      train.bits.branches(0).valid.poke(true.B)
      train.bits.branches(0).mispredict.poke(true.B)
      train.bits.branches(0).meta.providerValid.poke(false.B)
      train.bits.branches(0).actualTaken.poke(false.B)
      train.valid.poke(true.B)
      ports(read = true, tagged = 0, base = 0)
      dut.clock.step()
      train.valid.poke(false.B)
      // Change the live S0 lookup before S2 resolves the previous request.
      train.bits.startPC.poke((pc + 12).U)
      history(train.bits.phr, seed = 3)
      train.bits.branches(0).offset.poke(5.U)
      train.bits.branches(0).actualTaken.poke(true.B)
      dut.clock.step()
      ports(read = false, tagged = 1, base = 0)
      // While the older bank writes in S2, accept a miss in a different bank.
      train.bits.startPC.poke((pc + 1).U)
      train.bits.branches(0).mispredict.poke(true.B)
      train.valid.poke(true.B)
      train.ready.expect(true.B)
      ports(read = true, tagged = 1, base = 0)
      dut.clock.step()
      train.valid.poke(false.B)
      predictBlock()
      io.meta(0).providerCtr.value.expect(1.U)
      io.meta(1).providerCtr.value.expect(4.U)

      // A block miss can have a direction-correct base prediction and no tagged hit.
      // Strengthen the base counter without allocating a tagged entry.
      val otherPC = pc + 16
      train.bits.startPC.poke(otherPC.U)
      predict.bits.pc.poke(otherPC.U)
      history(predict.bits.predPHR, seed = 3)
      io.s2PC.poke(otherPC.U)
      history(io.s2PHR, seed = 3)
      io.s2Offset(0).poke(5.U)
      train.bits.branches(0).valid.poke(true.B)
      train.bits.branches(0).mispredict.poke(false.B)
      train.bits.branches(0).actualTaken.poke(true.B)
      train.bits.branches(0).meta.baseCtr.value.poke(1.U)
      train.valid.poke(true.B)
      ports(read = false, tagged = 0, base = 1)
      dut.clock.step()
      train.bits.branches(0).mispredict.poke(true.B)
      ports(read = true, tagged = 0, base = 0)
      dut.clock.step()
      train.valid.poke(false.B)
      dut.clock.step()
      ports(read = false, tagged = 0, base = 1)
      dut.clock.step()
      predictBlock()
      io.meta(0).providerValid.expect(false.B)
      io.meta(0).baseCtr.value.expect(3.U)
    }
  }
}
