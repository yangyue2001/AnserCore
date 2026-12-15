// SPDX-FileCopyrightText: 2026 ECOS Team <ecos-all@ict.ac.cn>
//
// SPDX-License-Identifier: MulanPSL-2.0

package ansercore.mmu

import chisel3._
import ansercore.{AnserModule, FrontendMMUIO, Parameters, PrivMode}
import ansercore.CoreConstant.XLEN
import ansercore.mmu.softMMU.SoftMMU

class MMUIO extends MMUBundle {
  val mmuCtr = Input(new MMUCtr)
  val frontend = Flipped(new FrontendMMUIO)
}

class MMU(override implicit val p: Parameters = Parameters()) extends AnserModule {
  val io = IO(new MMUIO)

  if (p.mmuParameters.useSoftMmu) {
    val softMmu = Module(new SoftMMU)
    io <> softMmu.io
  } else {
    require(false, "hardware MMU is not implemented; select CONFIG_MMU_SOFT")
  }
}

class MMUCtr extends MMUBundle {
  val privMode = PrivMode()
  val satp = UInt(XLEN.W)
  val mstatusMPRV = Bool()
  val mstatusMPP = PrivMode()
  val mstatusSUM = Bool()
  val mstatusMXR = Bool()
  val pmpCFG = Vec((p.impPMPNum + 7) / 8, UInt(64.W))
  val pmpAddr = Vec(p.impPMPNum, UInt(64.W))
}
