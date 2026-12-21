// SPDX-FileCopyrightText: 2026 ECOS Team <ecos-all@ict.ac.cn>
//
// SPDX-License-Identifier: MulanPSL-2.0

package ansercore.sim

import chisel3._
import ansercore.AnserModule
import ansercore.frontend.Frontend

private class ICacheMemoryDpi extends ExtModule {
  val clock     = IO(Input(Clock()))
  val reset     = IO(Input(Bool()))
  val reqValid  = IO(Input(Bool()))
  val reqReady  = IO(Output(Bool()))
  val offset    = IO(Input(UInt(64.W)))
  val reqId     = IO(Input(UInt(32.W)))
  val respValid = IO(Output(Bool()))
  val respReady = IO(Input(Bool()))
  val respId    = IO(Output(UInt(32.W)))
  val last      = IO(Output(Bool()))
  val data      = IO(Output(UInt(256.W)))

  addResource("/sim/ICacheMemoryDpi.sv")
}

// The simulation image starts at the reset vector. PCs in the frontend count halfwords.
class HybridCore extends AnserModule {
  val ramBase  = 0x80000000L.U(64.W)
  val frontend = Module(new Frontend)
  val backend  = Module(new SoftBackend)
  val mmu      = Module(new SoftMMU)
  frontend.io.resetVector := ramBase(vaddrWidth - 1, InstOffsetWidth)
  backend.resetPC         := ramBase
  backend.frontend        <> frontend.io.backend
  mmu.control             := backend.control
  mmu.frontend            <> frontend.io.mmu

  private val memory = Module(new ICacheMemoryDpi)
  val port           = frontend.io.l2
  require(ICacheToL2DataWidth == 256 && ICacheToL2BeatsPerLine == 2)
  memory.clock        := clock
  memory.reset        := reset.asBool
  memory.reqValid     := port.req.valid
  memory.offset       := (port.req.bits.addr << ICacheToL2AddrOffsetWidth) - ramBase
  memory.reqId        := port.req.bits.id
  port.req.ready      := memory.reqReady
  port.resp.valid     := memory.respValid
  port.resp.bits.id   := memory.respId
  port.resp.bits.data := memory.data
  port.resp.bits.last := memory.last
  memory.respReady    := port.resp.ready
}
