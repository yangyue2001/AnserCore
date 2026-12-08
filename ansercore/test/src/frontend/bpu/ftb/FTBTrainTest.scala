// SPDX-FileCopyrightText: 2026 ECOS Team <ecos-all@ict.ac.cn>
//
// SPDX-License-Identifier: MulanPSL-2.0

package ansercore.frontend.bpu.ftb

import ansercore.frontend.{CFITypte, RASAction}
import ansercore.frontend.bpu.{BPU, BPUTrain}
import chisel3._
import chisel3.util._
import chisel3.simulator.Exceptions.AssertionFailed
import chisel3.simulator.scalatest.ChiselSim
import org.scalatest.funsuite.AnyFunSuite

class FTBTrainTestTop extends FTBModule {
  val io = IO(new Bundle {
    val commit = Flipped(Decoupled(new BPUTrain))
    val needsUpdate = Output(Bool())
    val trainValid = Output(Bool())
    val trainReady = Output(Bool())
    val predictReq = Flipped(Decoupled(new FTBPredReq))
    val s1Fire = Input(Bool())
    val s2PC = Input(UInt(PCWidth.W))
    val prediction = Output(new FTBPrediction)
    val meta = Output(new FTBSlots)
    val resetDown = Output(Bool())
  })
  val ftb = Module(new FTB)
  val ftbUpdate = FTBTrain.fromCommit(io.commit.bits)
  io.needsUpdate := ftbUpdate.valid
  ftb.io.ftbTrain.bits := ftbUpdate.bits
  ftb.io.ftbTrain.valid := io.commit.valid && ftbUpdate.valid
  io.commit.ready := !ftbUpdate.valid || ftb.io.ftbTrain.ready
  io.trainValid := ftb.io.ftbTrain.valid
  io.trainReady := ftb.io.ftbTrain.ready
  ftb.io.s0PredictReq <> io.predictReq
  ftb.io.s1PredictFire := io.s1Fire
  ftb.io.s2PredictPC := io.s2PC
  io.prediction := ftb.io.s2PredictResult
  io.meta := ftb.io.s2PredictMeta
  io.resetDown := ftb.io.resetDown
}

class FTBTrainTest extends AnyFunSuite with ChiselSim {
  override def buildDir = svsim.Workspace.getProjectRootOrCwd.resolve("out/chiselsim")

  private class Driver(val dut: FTBTrainTestTop) {
    val io = dut.io
    val req = io.commit.bits
    val end = req.fetchBlock.end
    io.predictReq.valid.poke(false.B)
    io.s1Fire.poke(false.B)
    io.commit.valid.poke(false.B)
    dut.clock.step(dut.NumSets + 1)
    io.resetDown.expect(true.B)

    def emptyMeta(): Unit = {
      req.meta.ftb.brSlot.valid.poke(false.B)
      req.meta.ftb.brSlot.lower.poke(0.U)
      req.meta.ftb.brSlot.tarStat.poke(TargetStatus.sameHigh)
      req.meta.ftb.brSlot.offset.poke(0.U)
      req.meta.ftb.tailSlot.cfiAttribute.cfiType.poke(CFITypte.none)
      req.meta.ftb.tailSlot.cfiAttribute.rasAction.poke(RASAction.none)
      req.meta.ftb.tailSlot.lower.poke(0.U)
      req.meta.ftb.tailSlot.tarStat.poke(TargetStatus.sameHigh)
      req.meta.ftb.tailSlot.offset.poke(0.U)
    }

    def request(addr: Int, offset: Int, target: Int, kind: CFITypte.Type,
                mispredict: Boolean = true): Unit = {
      req.fetchBlock.startPC.poke(addr.U)
      req.mispredict.poke(mispredict.B)
      end.taken.poke(true.B)
      end.endOffset.poke(offset.U)
      end.target.poke(target.U)
      end.cfiAttribute.cfiType.poke(kind)
      end.cfiAttribute.rasAction.poke(RASAction.none)
      io.commit.valid.poke(true.B)
    }

    def train(expectRead: Boolean = true): Unit = {
      io.trainValid.expect(expectRead.B)
      io.predictReq.bits.pc.poke(req.fetchBlock.startPC.peek())
      io.predictReq.ready.expect((!expectRead).B)
      io.commit.ready.expect(true.B)
      dut.clock.step()
      io.commit.valid.poke(false.B)
      dut.clock.step(2)
    }

    def issuePredict(addr: Int): Unit = {
      io.predictReq.bits.pc.poke(addr.U)
      io.predictReq.valid.poke(true.B)
      io.predictReq.ready.expect(true.B)
      dut.clock.step()
      io.predictReq.valid.poke(false.B)
    }

    def advanceS1(addr: Int): Unit = {
      io.s1Fire.poke(true.B)
      dut.clock.step()
      io.s1Fire.poke(false.B)
      io.s2PC.poke(addr.U)
    }

    def predict(addr: Int): Unit = {
      issuePredict(addr)
      advanceS1(addr)
    }
  }

  test("an S2 write stalls a pending update but lets a matching commit pass") {
    simulate(new FTBTrainTestTop) { dut =>
      val driver = new Driver(dut)
      import driver.{io, req, emptyMeta, request, predict}
      val pc = 0x2004
      emptyMeta()
      request(pc, 2, 0x2008, CFITypte.conditional)
      io.commit.ready.expect(true.B)
      dut.clock.step()
      io.commit.valid.poke(false.B)
      io.needsUpdate.expect(true.B)
      io.trainValid.expect(false.B)
      dut.clock.step()

      // Same bank as S2. This commit already has the matching branch.
      req.meta.ftb.brSlot.valid.poke(true.B)
      req.meta.ftb.brSlot.offset.poke(2.U)
      req.meta.ftb.brSlot.lower.poke(8.U)
      request(pc, 2, 0x2008, CFITypte.conditional)
      io.trainReady.expect(false.B)
      io.trainValid.expect(false.B)
      io.commit.ready.expect(true.B)
      dut.clock.step()

      // Same offset and low target bits, different target high bits.
      request(pc, 2, 0x3008, CFITypte.conditional)
      io.trainValid.expect(true.B)
      io.commit.ready.expect(true.B)
      dut.clock.step()
      io.commit.valid.poke(false.B)
      dut.clock.step()

      val nextPC = pc + dut.NumBanks
      emptyMeta()
      request(nextPC, 3, 0x2010, CFITypte.direct)
      io.trainValid.expect(true.B)
      io.commit.ready.expect(false.B)
      dut.clock.step()
      io.trainValid.expect(true.B)
      io.commit.ready.expect(true.B)
      dut.clock.step()
      io.commit.valid.poke(false.B)
      dut.clock.step(2)
      predict(pc)
      io.prediction.branchTarget.expect(0x3008.U)
      predict(nextPC)
      io.prediction.tailTarget.expect(0x2010.U)
    }
  }

  test("commit trains the matching way and preserves slot order") {
    simulate(new FTBTrainTestTop) { dut =>
      val driver = new Driver(dut)
      import driver.{io, req, end, emptyMeta, request, train, predict}
      val pc = 0xff0
      emptyMeta()
      request(pc, 6, 0x1002, CFITypte.conditional, mispredict = false)
      train(expectRead = false)
      request(pc, 6, 0x1002, CFITypte.conditional)
      end.taken.poke(false.B)
      train(expectRead = false)
      predict(pc)
      io.prediction.branchHit.expect(false.B)

      request(pc, 6, 0x1002, CFITypte.conditional)
      train()
      predict(pc)
      io.prediction.branchHit.expect(true.B)
      io.prediction.branchTarget.expect(0x1002.U)
      io.meta.brSlot.tarStat.expect(TargetStatus.plusOne)
      io.prediction.tailCFIAttribute.cfiType.expect(CFITypte.none)
      req.meta.ftb.poke(io.meta.peek())
      request(pc, 6, 0x1002, CFITypte.conditional)
      train(expectRead = false)

      request(pc, 2, 0xff0, CFITypte.conditional)
      train()
      predict(pc)
      io.prediction.branchOffset.expect(2.U)
      io.prediction.tailOffset.expect(6.U)
      io.prediction.tailTarget.expect(0x1002.U)
      req.meta.ftb.poke(io.meta.peek())
      request(pc, 6, 0x1002, CFITypte.conditional)
      train(expectRead = false)
      request(pc, 6, 0xf20, CFITypte.conditional)
      train()
      predict(pc)
      io.prediction.tailTarget.expect(0xf20.U)

      req.meta.ftb.poke(io.meta.peek())
      request(pc, 6, 0xf20, CFITypte.direct)
      end.cfiAttribute.rasAction.poke(RASAction.push)
      train()
      predict(pc)
      io.prediction.tailCFIAttribute.cfiType.expect(CFITypte.direct)
      io.prediction.tailCFIAttribute.rasAction.expect(RASAction.push)
      io.prediction.branchOffset.expect(2.U)

      req.meta.ftb.poke(io.meta.peek())
      request(pc, 6, 0xf20, CFITypte.direct) // same type and target, only RAS action changes
      train()
      predict(pc)
      io.prediction.tailCFIAttribute.rasAction.expect(RASAction.none)

      // Four tags in one set coexist. Touch the first, then force a PLRU eviction.
      emptyMeta()
      val stride = dut.NumBanks * dut.NumSets
      for (i <- 1 until dut.NumWays) {
        val addr = pc + i * stride
        request(addr, 1, addr + 2, CFITypte.direct)
        train()
      }
      for (i <- 1 until dut.NumWays) {
        predict(pc + i * stride)
        io.prediction.tailTarget.expect((pc + i * stride + 2).U)
      }
      predict(pc)
      req.meta.ftb.poke(io.meta.peek())
      request(pc, 2, 0xf10, CFITypte.direct)
      train()
      emptyMeta()
      request(pc + dut.NumWays * stride, 4, 0x1100, CFITypte.direct)
      train()
      predict(pc)
      io.prediction.branchHit.expect(false.B)
      io.prediction.tailOffset.expect(2.U)
      io.prediction.tailTarget.expect(0xf10.U)
      predict(pc + dut.NumWays * stride)
      io.prediction.tailTarget.expect(0x1100.U)

      // Consecutive requests in different banks overlap. A third request must wait for its bank.
      emptyMeta()
      val other = 0x2001
      request(other, 3, 0x1ff8, CFITypte.conditional)
      io.commit.ready.expect(true.B)
      dut.clock.step()
      request(other + 1, 1, 0x2010, CFITypte.conditional)
      io.commit.ready.expect(true.B)
      dut.clock.step()
      request(other + dut.NumBanks, 7, 0x2000, CFITypte.direct)
      io.commit.ready.expect(false.B)
      dut.clock.step()
      io.commit.ready.expect(true.B)
      dut.clock.step()
      io.commit.valid.poke(false.B)
      dut.clock.step(2)
      predict(other)
      io.prediction.branchTarget.expect(0x1ff8.U)
      io.meta.brSlot.tarStat.expect(TargetStatus.minusOne)
      predict(other + 1)
      io.prediction.branchTarget.expect(0x2010.U)
      predict(other + dut.NumBanks)
      io.prediction.tailTarget.expect(0x2000.U)

      // A distant indirect target cannot be encoded; do not allocate a truncated target.
      request(other + 3, 1, 0x400000, CFITypte.indirect)
      train(expectRead = false)
      predict(other + 3)
      io.prediction.tailCFIAttribute.cfiType.expect(CFITypte.none)
    }
  }

  test("commit beyond a valid FTB tail asserts even when no training is requested") {
    var issuedOverrun = false
    val failure = intercept[AssertionFailed] {
      simulate(new BPU) { dut =>
        val commit = dut.io.fromFTQ.train
        val tail = commit.bits.meta.ftb.tailSlot
        val end = commit.bits.fetchBlock.end
        commit.bits.mispredict.poke(false.B)
        end.taken.poke(false.B)
        tail.offset.poke(6.U)
        end.endOffset.poke(7.U)
        commit.valid.poke(true.B)
        tail.cfiAttribute.cfiType.poke(CFITypte.none)
        commit.ready.expect(true.B)
        dut.clock.step()

        tail.cfiAttribute.cfiType.poke(CFITypte.direct)
        end.endOffset.poke(5.U)
        dut.clock.step()
        end.endOffset.poke(6.U)
        dut.clock.step()
        commit.valid.poke(false.B)
        end.endOffset.poke(7.U)
        dut.clock.step()

        commit.valid.poke(true.B)
        commit.ready.expect(true.B)
        issuedOverrun = true
        dut.clock.step()
      }
    }
    assert(issuedOverrun)
    assert(failure.simulatorOutput.contains("committed FetchBlock endOffset exceeds valid FTB tail offset"))
  }

  test("slot selection ignores stale offsets in empty slots and preserves a later valid tail") {
    simulate(new FTBTrainTestTop) { dut =>
      val driver = new Driver(dut)
      import driver.{io, req, emptyMeta, request, train, predict}
      val pc = 0x2004
      val meta = req.meta.ftb

      emptyMeta()
      meta.brSlot.offset.poke(6.U)
      meta.tailSlot.offset.poke(8.U)
      request(pc, 4, 0x2010, CFITypte.conditional)
      train()
      predict(pc)
      io.meta.brSlot.valid.expect(true.B)
      io.meta.brSlot.offset.expect(4.U)
      io.meta.tailSlot.cfiAttribute.cfiType.expect(CFITypte.none)
      io.meta.tailSlot.expect(meta.tailSlot.peek())

      meta.brSlot.offset.poke(1.U) // still invalid
      meta.tailSlot.cfiAttribute.cfiType.poke(CFITypte.direct)
      meta.tailSlot.cfiAttribute.rasAction.poke(RASAction.push)
      meta.tailSlot.lower.poke(0x2020.U)
      request(pc, 4, 0x2010, CFITypte.conditional)
      train()
      predict(pc)
      io.meta.brSlot.offset.expect(4.U)
      io.meta.brSlot.valid.expect(true.B)
      io.meta.tailSlot.expect(meta.tailSlot.peek())

      // The same offset can change type. Keep a single slot for that position.
      request(pc, 8, 0x2012, CFITypte.conditional)
      train()
      predict(pc)
      io.meta.brSlot.valid.expect(true.B)
      io.meta.brSlot.offset.expect(8.U)
      io.meta.tailSlot.cfiAttribute.cfiType.expect(CFITypte.none)

      request(pc, 8, 0x2020, CFITypte.direct)
      train()
      predict(pc)
      io.meta.brSlot.valid.expect(false.B)
      io.meta.brSlot.expect(meta.brSlot.peek())
      io.meta.tailSlot.cfiAttribute.cfiType.expect(CFITypte.direct)
    }
  }

  test("taken mispredicted jumps refresh the tail even when it already matches") {
    simulate(new FTBTrainTestTop) { dut =>
      val driver = new Driver(dut)
      import driver.{io, req, end, emptyMeta, request, train, predict}
      val pc = 0x2004
      // Predecode already inserted this JAL in meta. Only a misprediction triggers the SRAM write.
      emptyMeta()
      req.meta.ftb.tailSlot.offset.poke(3.U)
      req.meta.ftb.tailSlot.cfiAttribute.cfiType.poke(CFITypte.direct)
      req.meta.ftb.tailSlot.lower.poke(0x2008.U)
      request(pc, 3, 0x2008, CFITypte.direct, mispredict = false)
      train(expectRead = false)
      predict(pc)
      io.prediction.tailCFIAttribute.cfiType.expect(CFITypte.none)
      request(pc, 3, 0x2008, CFITypte.direct)
      train()
      predict(pc)
      io.prediction.tailOffset.expect(3.U)
      io.prediction.tailTarget.expect(0x2008.U)

      // Only the FTQ copy was cleared. The commit passes without issuing an FTB update.
      emptyMeta()
      request(pc, 11, 0, CFITypte.none)
      end.taken.poke(false.B)
      train(expectRead = false)
      predict(pc)
      io.prediction.tailCFIAttribute.cfiType.expect(CFITypte.direct)
      io.prediction.tailOffset.expect(3.U)
      io.prediction.tailTarget.expect(0x2008.U)

      request(pc, 3, 0x2010, CFITypte.indirect)
      train()
      predict(pc)
      io.prediction.tailCFIAttribute.cfiType.expect(CFITypte.indirect)
      io.prediction.tailTarget.expect(0x2010.U)
      req.meta.ftb.poke(io.meta.peek())
      request(pc, 3, 0x2010, CFITypte.indirect, mispredict = false)
      train(expectRead = false)
      request(pc, 3, 0x2010, CFITypte.indirect)
      train()

      // A taken branch can still build a fresh entry from that empty meta.
      emptyMeta()
      request(pc, 2, 0x1ffe, CFITypte.conditional)
      train()
      predict(pc)
      io.prediction.branchHit.expect(true.B)
      io.prediction.branchOffset.expect(2.U)
      io.prediction.branchTarget.expect(0x1ffe.U)
      io.prediction.tailCFIAttribute.cfiType.expect(CFITypte.none)
    }
  }
}
