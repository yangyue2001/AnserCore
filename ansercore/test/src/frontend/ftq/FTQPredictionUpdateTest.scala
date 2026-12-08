package ansercore.frontend.ftq

import chisel3._
import chisel3.simulator.scalatest.ChiselSim
import org.scalatest.funsuite.AnyFunSuite

import ansercore.frontend.{CFIType, RASAction}

class FTQPredictionUpdateTest extends AnyFunSuite with ChiselSim {
  test("S1 supplies the bypass prediction and S3 writes metadata independently of end correction") {
    simulate(new FTQ) { dut =>
      val io = dut.io
      val push = io.fromBPU.s1FetchBlock
      val update = io.fromBPU.s3Update
      io.fromIFU.predecodeUpdate.valid.poke(false.B)
      io.fromBackend.commit.valid.poke(false.B)
      io.fromBackend.redirect.valid.poke(false.B)
      io.toBPU.train.ready.poke(false.B)
      io.toIFU.lookUp.ready.poke(true.B)
      io.toIFU.fetch.ready.poke(true.B)
      update.valid.poke(false.B)

      push.valid.poke(true.B)
      push.bits.startPC.poke(100.U)
      push.bits.end.endOffset.poke(3.U)
      push.bits.end.taken.poke(true.B)
      push.bits.end.target.poke(200.U)
      push.bits.end.cfiAttribute.cfiType.poke(CFIType.direct)
      push.bits.end.cfiAttribute.rasAction.poke(RASAction.none)
      push.ready.expect(true.B)
      io.toIFU.fetch.valid.expect(true.B)
      io.toIFU.fetch.bits.icacheFetch.fetchPC.expect(100.U)
      io.toIFU.fetch.bits.ifuPrediction.endOffset.expect(3.U)
      io.toIFU.fetch.bits.ifuPrediction.taken.expect(true.B)
      io.toIFU.fetch.bits.ifuPrediction.target.expect(200.U)
      dut.clock.step()

      push.valid.poke(false.B)
      update.valid.poke(true.B)
      update.bits.ftqPtr.value.poke(0.U)
      update.bits.ftqPtr.flag.poke(false.B)
      update.bits.meta.ittage.needUpdate.poke(true.B)
      update.bits.endCorrection.valid.poke(false.B)
      update.bits.endCorrection.bits.endOffset.poke(8.U)
      update.bits.s3Override.poke(false.B)
      dut.clock.step()
      update.valid.poke(false.B)

      io.fromBackend.commit.valid.poke(true.B)
      io.fromBackend.commit.bits.ptr.value.poke(0.U)
      io.fromBackend.commit.bits.ptr.flag.poke(false.B)
      io.fromBackend.commit.bits.offset.poke(3.U)
      dut.clock.step()
      io.toBPU.train.valid.expect(true.B)
      io.toBPU.train.bits.fetchBlock.end.endOffset.expect(3.U)
      io.toBPU.train.bits.fetchBlock.end.target.expect(200.U)
      io.toBPU.train.bits.meta.ittage.needUpdate.expect(true.B)
    }
  }

  test("an S3 override keeps its block and a stalled fetch observes the corrected end") {
    simulate(new FTQ) { dut =>
      val io = dut.io
      val push = io.fromBPU.s1FetchBlock
      val update = io.fromBPU.s3Update
      io.fromIFU.predecodeUpdate.valid.poke(false.B)
      io.fromBackend.commit.valid.poke(false.B)
      io.fromBackend.redirect.valid.poke(false.B)
      io.toBPU.train.ready.poke(false.B)
      io.toIFU.lookUp.ready.poke(false.B)
      io.toIFU.fetch.ready.poke(false.B)
      update.valid.poke(false.B)

      push.valid.poke(true.B)
      push.bits.startPC.poke(100.U)
      push.bits.end.endOffset.poke(11.U)
      push.bits.end.taken.poke(false.B)
      push.bits.end.cfiAttribute.cfiType.poke(CFIType.none)
      dut.clock.step()
      push.bits.startPC.poke(112.U)
      dut.clock.step()

      update.valid.poke(true.B)
      update.bits.ftqPtr.value.poke(0.U)
      update.bits.ftqPtr.flag.poke(false.B)
      update.bits.endCorrection.valid.poke(true.B)
      update.bits.endCorrection.bits.endOffset.poke(2.U)
      update.bits.endCorrection.bits.taken.poke(true.B)
      update.bits.endCorrection.bits.target.poke(300.U)
      update.bits.endCorrection.bits.cfiAttribute.cfiType.poke(CFIType.direct)
      update.bits.s3Override.poke(true.B)
      push.ready.expect(false.B)
      dut.clock.step()

      update.valid.poke(false.B)
      push.valid.poke(false.B)
      io.toBPU.bpuPtr.value.expect(1.U)
      io.toIFU.lookUp.ready.poke(true.B)
      io.toIFU.fetch.ready.poke(true.B)
      io.toIFU.lookUp.bits.ftqPtr.value.expect(0.U)
      io.toIFU.fetch.valid.expect(true.B)
      io.toIFU.fetch.bits.icacheFetch.fetchPC.expect(100.U)
      io.toIFU.fetch.bits.ifuPrediction.endOffset.expect(2.U)
      io.toIFU.fetch.bits.ifuPrediction.taken.expect(true.B)
      io.toIFU.fetch.bits.ifuPrediction.target.expect(300.U)
      dut.clock.step()
      io.toIFU.lookUp.valid.expect(false.B)
      io.toIFU.fetch.valid.expect(false.B)
    }
  }
}
