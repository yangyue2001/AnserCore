// SPDX-FileCopyrightText: 2026 ECOS Team <ecos-all@ict.ac.cn>
//
// SPDX-License-Identifier: MulanPSL-2.0

package ansercore.frontend.ifu.ibuffer

import ansercore.frontend.FrontendExcept
import chisel3._
import chisel3.simulator.scalatest.ChiselSim
import org.scalatest.funsuite.AnyFunSuite
import scala.collection.mutable

class IBufferPointerTest extends AnyFunSuite with ChiselSim {
  override def buildDir = svsim.Workspace.getProjectRootOrCwd.resolve("out/chiselsim")

  test("a block-tail halfword left by bypass finishes at offset zero after FTQ wrap") {
    simulate(new IBuffer, firtoolOpts = Array("-preserve-values=named")) { dut =>
      val req = dut.io.enq.bits
      dut.io.flush.poke(false.B)
      dut.io.deq.foreach(_.ready.poke(true.B))
      dut.io.enq.valid.poke(true.B)
      req.except.poke(FrontendExcept.none)
      req.ftqPtr.value.poke((dut.FTQSize - 1).U)
      req.ftqPtr.flag.poke(false.B)
      req.lastSlotOffset.poke(1.U)
      for (i <- req.slots.indices) {
        req.slots(i).poke((0x8100 + i).U)
        req.slotInstEnd(i).poke((i == 0).B)
      }
      dut.io.enq.ready.expect(true.B)
      dut.clock.step()
      dut.io.deq(0).valid.expect(true.B)
      dut.io.deq(0).bits.endOffset.expect(0.U)
      dut.io.deq(0).bits.ftqPtr.value.expect((dut.FTQSize - 1).U)
      req.ftqPtr.value.poke(0.U)
      req.ftqPtr.flag.poke(true.B)
      req.except.poke(FrontendExcept.pageFault)
      req.slots(0).poke(0x1234.U)
      req.lastSlotOffset.poke(0.U)
      dut.io.enq.ready.expect(true.B)
      dut.clock.step()
      dut.io.enq.valid.poke(false.B)
      dut.clock.step()
      dut.io.deq(0).valid.expect(true.B)
      val packet = dut.io.deq(0).bits
      packet.inst.expect("h12348101".U)
      packet.except.expect(FrontendExcept.pageFault)
      packet.ftqPtr.value.expect(0.U)
      packet.ftqPtr.flag.expect(true.B)
      packet.endOffset.expect(0.U)
      packet.isLastInFetchBlock.expect(true.B)
    }
  }

  test("bank and row wrap preserve instruction order across backpressure and flush") {
    simulate(new IBuffer, firtoolOpts = Array("-preserve-values=named")) { dut =>
      case class Expected(inst: BigInt, is32: Boolean, block: Int, endOffset: Int, last: Boolean)
      val expected = mutable.Queue.empty[Expected]
      var block = 0
      var consumed = 0
      val req = dut.io.enq.bits
      req.except.poke(FrontendExcept.none)

      for (cycle <- 0 until 180) {
        val flush = cycle == 60
        val ready = cycle % 7 >= 3
        val valid = cycle < 150
        val wordInst = block % 2 == 0
        val count = if (wordInst) dut.FetchBlockNumSlots / 2 * 2 else dut.FetchBlockNumSlots - 1
        val slots = (0 until dut.FetchBlockNumSlots).map(i => block * dut.FetchBlockNumSlots + i + 1)
        dut.io.flush.poke(flush.B)
        dut.io.enq.valid.poke(valid.B)
        dut.io.deq.foreach(_.ready.poke(ready.B))
        req.lastSlotOffset.poke((count - 1).U)
        val ftqBlock = block + dut.FTQSize - 2
        req.ftqPtr.value.poke((ftqBlock % dut.FTQSize).U)
        req.ftqPtr.flag.poke((ftqBlock / dut.FTQSize % 2 == 1).B)
        for (i <- slots.indices) {
          req.slots(i).poke(slots(i).U)
          req.slotInstEnd(i).poke((!wordInst || i % 2 == 1).B)
        }
        if (flush) {
          assert(expected.nonEmpty)
          expected.clear()
          dut.io.deq.foreach(_.valid.expect(false.B))
        } else if (ready) {
          dut.io.deq.foreach { port =>
            if (port.valid.peek().litToBoolean) {
              val entry = expected.dequeue()
              if (entry.is32) port.bits.inst.expect(entry.inst.U)
              else assert((port.bits.inst.peek().litValue & 0xffff) == entry.inst)
              port.bits.ftqPtr.value.expect((entry.block % dut.FTQSize).U)
              port.bits.ftqPtr.flag.expect((entry.block / dut.FTQSize % 2 == 1).B)
              port.bits.endOffset.expect(entry.endOffset.U)
              port.bits.isLastInFetchBlock.expect(entry.last.B)
              consumed += 1
            }
          }
        }
        if (valid && dut.io.enq.ready.peek().litToBoolean) {
          val instSlots = if (wordInst) 2 else 1
          slots.take(count).grouped(instSlots).zipWithIndex.foreach { case (halves, idx) =>
            val inst = if (wordInst) (BigInt(halves(1)) << 16) | halves.head else BigInt(halves.head)
            val end = (idx + 1) * instSlots - 1
            expected.enqueue(Expected(inst, wordInst, ftqBlock, end, end == count - 1))
          }
          block += 1
        }
        dut.clock.step()
      }
      assert(consumed > dut.IBufferSize * 2 && expected.isEmpty)
    }
  }
}
