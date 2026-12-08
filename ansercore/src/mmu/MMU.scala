package ansercore.mmu

import chisel3._
import chisel3.util._
import ansercore.FrontendMMUIO
import ansercore.mmu.softMMU.SoftMMU

class MMU extends MMUModule {
  class MMUIO extends MMUBundle {
    val mmuCtr = Input(new MMUCtr)
    val frontend = Flipped(new FrontendMMUIO)
  }
  val io = IO(new MMUIO)

  // 外面只认这组口。软 MMU 还是硬件 MMU 由 useSoftMmu 决定。
  if (useSoftMmu) {
    val softMmu = Module(new SoftMMU)
    softMmu.io.mmuCtr := io.mmuCtr
    io.frontend <> softMmu.io.frontend
  } else {
    require(false, "hardware MMU is not implemented")
  }
}
