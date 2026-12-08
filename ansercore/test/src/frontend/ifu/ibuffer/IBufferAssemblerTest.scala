// SPDX-FileCopyrightText: 2026 ECOS Team <ecos-all@ict.ac.cn>
//
// SPDX-License-Identifier: MulanPSL-2.0

package ansercore.frontend.ifu.ibuffer

import ansercore.frontend.FrontendExcept
import chisel3._
import chisel3.simulator.scalatest.ChiselSim
import org.scalatest.funsuite.AnyFunSuite

class IBufferAssemblerTest extends AnyFunSuite with ChiselSim {
  override def buildDir = svsim.Workspace.getProjectRootOrCwd.resolve("out/chiselsim")

  test("each lane consumes the next complete instruction and uses its ending slot metadata") {
    simulateRaw(new IBufferAssembler) { dut =>
      val faults = Seq(FrontendExcept.none, FrontendExcept.pageFault, FrontendExcept.accessFault)
      val firstBlock = dut.FTQSize - 1
      dut.headPosition.ptr.value.poke(firstBlock.U)
      dut.headPosition.ptr.flag.poke(false.B)
      dut.headPosition.offset.poke(2.U)
      // slot 0 finishes the first block, slots 1..3 form the next block.
      def blockAt(i: Int): Int = firstBlock + (i + 2) / 3
      def offsetAt(i: Int): Int = (i + 2) % 3
      def halfword(i: Int): Int = 0x8100 + i
      for (i <- dut.slots.indices) {
        val slot = dut.slots(i)
        slot.slot.poke(halfword(i).U)
        slot.isLastInFetchBlock.poke((offsetAt(i) == 2).B)
        dut.slotExcept(i).poke(faults(i % 3))
      }

      for (ends <- 0 until (1 << dut.NumReadBanks)) {
        def isEnd(i: Int): Boolean = ((ends >> i) & 1) != 0
        for (i <- dut.slots.indices) dut.slots(i).instEnd.poke(isEnd(i).B)
        for (available <- 0 to dut.NumReadBanks) {
          for (i <- dut.slots.indices) dut.slotValid(i).poke((i < available).B)
          var cursor = 0
          for (lane <- 0 until dut.DecodeWidth) {
            val complete16 = cursor < available && isEnd(cursor)
            val complete32 = cursor + 1 < available && !isEnd(cursor) && isEnd(cursor + 1)
            dut.assembled.valid(lane).expect((complete16 || complete32).B)
            if (complete16 || complete32) {
              val end = if (complete16) cursor else cursor + 1
              val packet = dut.assembled.packet(lane)
              if (complete16) assert((packet.inst.peek().litValue & 0xffff) == halfword(cursor))
              else packet.inst.expect(((BigInt(halfword(end)) << 16) | halfword(cursor)).U)
              packet.endOffset.expect(offsetAt(end).U)
              packet.ftqPtr.value.expect((blockAt(end) % dut.FTQSize).U)
              packet.ftqPtr.flag.expect((blockAt(end) >= dut.FTQSize).B)
              packet.isLastInFetchBlock.expect((offsetAt(end) == 2).B)
              packet.except.expect(faults(if (cursor % 3 != 0) cursor % 3 else end % 3))
              cursor = end + 1
            }
          }
          dut.assembled.popCount.expect(cursor.U)
          dut.nextHeadPosition.ptr.value.expect((blockAt(cursor) % dut.FTQSize).U)
          dut.nextHeadPosition.ptr.flag.expect((blockAt(cursor) >= dut.FTQSize).B)
          dut.nextHeadPosition.offset.expect(offsetAt(cursor).U)
        }
      }
    }
  }
}
