package ansercore.frontend.ftq

import chisel3._
import chisel3.util._
import ansercore.frontend.FrontendHelper

trait FTQHelper extends FrontendHelper {
  this: HasFTQParameters =>

  // C 指令的 PC 就是结尾槽。32 位指令停在高半字，PC 要回到前一个槽。
  def cfiPC(startPC: UInt, endOffset: UInt, isRVC: Bool): UInt = {
    require(startPC.getWidth == PCWidth)
    val endPC = (startPC + endOffset)(PCWidth - 1, 0)
    Mux(isRVC, endPC, (endPC - 1.U)(PCWidth - 1, 0))
  }
}
