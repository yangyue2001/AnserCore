package ansercore.frontend.bpu.ittage

import ansercore.frontend.{CFIType, RASAction}
import ansercore.frontend.bpu.BPU
import chisel3._
import chisel3.simulator.scalatest.ChiselSim
import org.scalatest.funsuite.AnyFunSuite

class ITTAGETrainBPUTestTop extends BPU {
  val ftbTrainFire = IO(Output(Bool()))
  val ittageTrainFire = IO(Output(Bool()))
  val ittageReady = IO(Output(Bool()))
  ftbTrainFire := ftb.io.ftbTrain.fire
  ittageTrainFire := ittage.io.ittageTrain.fire
  ittageReady := ittage.io.resetDown
}

class ITTAGETrainTest extends AnyFunSuite with ChiselSim {
  override def buildDir = svsim.Workspace.getProjectRootOrCwd.resolve("out/chiselsim")

  test("read in S0, allocate in S2, and strengthen the provider with the original history") {
    simulate(new ITTAGE) { dut =>
      val io = dut.io
      val train = io.ittageTrain
      val pred = io.predictReq
      val target = 0x200012
      pred.valid.poke(false.B)
      train.valid.poke(false.B)
      io.s2Fire.poke(false.B)
      dut.clock.step(dut.TableInfos.map(_.numSets).max + 1)
      io.resetDown.expect(true.B)

      def setHistory(phr: ITTAGEAllFoldedHistories, index: Int, tag0: Int = 0, tag1: Int = 0): Unit =
        phr.hist.foreach { h =>
          h.forIdx.poke(index.U)
          h.forTag(0).poke(tag0.U)
          h.forTag(1).poke(tag1.U)
        }

      val pc = 0x2000
      def predict(index: Int, hit: Boolean, queryPC: Int = pc, expectedTarget: Int = target,
                  tag0: Int = 0, tag1: Int = 0): Unit = {
        setHistory(pred.bits.predPHR, index, tag0, tag1)
        pred.bits.startPC.poke(queryPC.U)
        pred.valid.poke(true.B)
        pred.ready.expect(true.B)
        dut.clock.step()
        pred.valid.poke(false.B)
        pred.bits.startPC.poke((queryPC ^ 0x300105).U)
        setHistory(pred.bits.predPHR, 7, 6, 2)
        dut.clock.step()
        io.s2Fire.poke(true.B)
        dut.clock.step()
        io.s2Fire.poke(false.B)
        io.s3PC.poke(queryPC.U)
        setHistory(io.s3PHR, index, tag0, tag1)
        io.prediction.targetValid.expect(hit.B)
        if (hit) io.prediction.target.expect(expectedTarget.U)
      }

      predict(1, hit = true, queryPC = 0, expectedTarget = 0)
      predict(1, hit = false)
      def update(mispredict: Boolean, trainPC: Int = pc, actualTarget: Int = target): Unit = {
        train.bits.startPC.poke(trainPC.U)
        train.bits.target.poke(actualTarget.U)
        setHistory(train.bits.phr, 1)
        train.bits.mispredict.poke(mispredict.B)
        pred.bits.startPC.poke(trainPC.U)
        train.valid.poke(true.B)
        train.ready.expect(true.B)
        pred.ready.expect(false.B) // S0 read
        dut.clock.step()
        train.valid.poke(false.B)
        train.bits.startPC.poke((trainPC ^ 0x300105).U)
        train.bits.target.poke((actualTarget ^ 0x200001).U)
        setHistory(train.bits.phr, 7, 6, 2)
        pred.ready.expect(true.B) // S1 response
        dut.clock.step()
        pred.ready.expect(false.B) // S2 table write
        pred.bits.startPC.poke((trainPC ^ 1).U)
        pred.ready.expect(true.B)
        dut.clock.step()
      }
      update(mispredict = true)
      predict(0, hit = false)
      predict(1, hit = false, tag0 = 5)
      predict(1, hit = false, tag1 = 5)
      predict(1, hit = true, tag0 = 5, tag1 = 5)
      predict(1, hit = true)
      io.meta.needUpdate.expect(true.B)
      dut.clock.step()
      io.prediction.targetValid.expect(true.B)
      io.prediction.target.expect(target.U)
      io.meta.needUpdate.expect(true.B)
      for (_ <- 0 until ((1 << dut.ConfidenceCtrWidth) - 1)) {
        update(mispredict = false)
      }
      predict(1, hit = true)
      io.meta.needUpdate.expect(false.B)
      dut.clock.step()
      io.prediction.targetValid.expect(true.B)
      io.meta.needUpdate.expect(false.B)

      val sameRegionPC = 0x302001
      val sameRegionTarget = 0x300024
      update(mispredict = true, trainPC = sameRegionPC, actualTarget = sameRegionTarget)
      predict(1, hit = true, queryPC = sameRegionPC, expectedTarget = sameRegionTarget)
      update(mispredict = false, trainPC = sameRegionPC, actualTarget = sameRegionTarget)
      predict(1, hit = true, queryPC = sameRegionPC, expectedTarget = sameRegionTarget)

      // Keep the SRAM response fixed and exercise the external S3 tag and PC region.
      setHistory(io.s3PHR, 1, tag0 = 5)
      io.prediction.targetValid.expect(false.B)
      setHistory(io.s3PHR, 1)
      io.s3PC.poke((sameRegionPC ^ 0x100000).U)
      io.prediction.targetValid.expect(true.B)
      io.prediction.target.expect((sameRegionTarget ^ 0x100000).U)
    }
  }

  test("BPU qualifies indirect commits and both predictors accept a shared update exactly once") {
    simulate(new ITTAGETrainBPUTestTop) { dut =>
      val commit = dut.io.fromFTQ.train
      val block = commit.bits.fetchBlock
      val end = block.end
      commit.valid.poke(false.B)
      dut.io.toFTQ.s1FetchBlock.ready.poke(false.B)
      dut.io.fromFTQ.redirect.valid.poke(false.B)
      dut.clock.step(260)
      dut.ittageReady.expect(true.B)
      block.startPC.poke(0x2000.U)
      end.endOffset.poke(3.U)
      end.target.poke(0x2010.U)
      end.cfiAttribute.cfiType.poke(CFIType.indirect)
      end.cfiAttribute.rasAction.poke(RASAction.none)
      commit.bits.meta.ftb.tailSlot.cfiAttribute.cfiType.poke(CFIType.none)
      commit.bits.meta.ftb.brSlot.valid.poke(false.B)
      commit.valid.poke(true.B)
      def check(ready: Boolean, ftb: Boolean, ittage: Boolean): Unit = {
        commit.ready.expect(ready.B)
        dut.ftbTrainFire.expect(ftb.B)
        dut.ittageTrainFire.expect(ittage.B)
      }
      end.taken.poke(false.B)
      commit.bits.mispredict.poke(true.B)
      check(true, false, true) // ITTAGE eligibility follows the committed CFI attribute.
      end.taken.poke(true.B)
      end.cfiAttribute.rasAction.poke(RASAction.pop)
      check(true, true, false)
      end.cfiAttribute.rasAction.poke(RASAction.none)
      commit.bits.mispredict.poke(false.B)
      commit.bits.meta.ittage.needUpdate.poke(false.B)
      check(true, false, false)
      commit.bits.meta.ittage.needUpdate.poke(true.B)
      check(true, false, true)
      dut.clock.step() // ITTAGE-only lookup occupies this bank in S1.
      commit.bits.mispredict.poke(true.B)
      check(false, false, false)
      dut.clock.step()
      check(true, true, true)
      dut.clock.step()
      commit.valid.poke(false.B)
      dut.clock.step(2)

      end.cfiAttribute.cfiType.poke(CFIType.direct)
      commit.valid.poke(true.B)
      check(true, true, false)
      dut.clock.step()
      commit.valid.poke(false.B)
      dut.clock.step()
      end.cfiAttribute.cfiType.poke(CFIType.indirect)
      commit.valid.poke(true.B)
      check(false, false, false) // FTB writes this bank in S2.
      dut.clock.step()
      check(true, true, true)
      dut.clock.step()
      commit.valid.poke(false.B)
      dut.clock.step(2)
    }
  }
}
