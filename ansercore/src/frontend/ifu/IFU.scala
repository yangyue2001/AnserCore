package ansercore.frontend.ifu

import chisel3._
import chisel3.util._
import ansercore.frontend.FTQToIFUIO
import ansercore.frontend.IFUToFTQIO
import ansercore.frontend.IFUToBackendIO
import ansercore.frontend.ifu.icache.{ICache, ICacheMemReq, ICacheMemResp, ICacheWayLookup}
import ansercore.frontend.ifu.predecode.PreDecode
import ansercore.frontend.ifu.ibuffer.IBuffer
import ansercore.FrontendMMUIO
import ansercore.frontend.ifu.predecode.PreDecodeReq

class IFU extends IFUModule {
  class IFUIO extends IFUBundle {
    val flush     = Input(Bool())
    val fencei    = Input(Bool())
    val fromFTQ   = Flipped(new FTQToIFUIO)
    val toFTQ     = new IFUToFTQIO
    val toBackend = new IFUToBackendIO
    val mmu       = new FrontendMMUIO
    val memReq    = Decoupled(new ICacheMemReq)
    val memResp   = Flipped(Decoupled(new ICacheMemResp))
  }
  val io: IFUIO = IO(new IFUIO)
  val lookupPipe = Module(new LookupPipe)
  val fetchPipe = Module(new FetchPipe)
  val wayLookup = Module(new ICacheWayLookup)
  val icache = Module(new ICache)
  val predecode = Module(new PreDecode)
  val ibuffer = Module(new IBuffer)

  lookupPipe.io.lookup <> io.fromFTQ.lookup
  lookupPipe.io.bpuOverride <> io.fromFTQ.bpuOverride
  io.mmu <> lookupPipe.io.mmu
  lookupPipe.io.cache <> icache.io.lookup

  wayLookup.io.lookupPush <> lookupPipe.io.wayLookup
  wayLookup.io.icacheRefill <> icache.io.refill
  wayLookup.io.allocSet := lookupPipe.io.allocSet
  wayLookup.io.allocWay := lookupPipe.io.allocWay
  lookupPipe.io.allocBlock := wayLookup.io.allocBlock

  fetchPipe.io.fetch <> io.fromFTQ.fetch
  fetchPipe.io.bpuOverride <> io.fromFTQ.bpuOverride
  fetchPipe.io.wayLookup <> wayLookup.io.fetchPop
  fetchPipe.io.cache <> icache.io.fetch
  fetchPipe.io.fenceBusy := icache.io.fenceBusy
  fetchPipe.io.flush := io.flush

  icache.io.fencei := io.fencei
  io.memReq <> icache.io.memReq
  icache.io.memResp <> io.memResp

  // Fetch S2 holds the response until IBuffer accepts the decoded block.
  val fetchS2 = fetchPipe.io.fetchResp
  fetchS2.ready := ibuffer.io.enq.ready
  io.toFTQ.predecodePtr := fetchS2.bits.ftqPtr

  val predecodeReq = Wire(new PreDecodeReq)
  predecodeReq.inst := fetchS2.bits.inst
  predecodeReq.fetchBlock.startPC := fetchS2.bits.startPC
  predecodeReq.fetchBlock.end := io.fromFTQ.predecodeQueryResp.end
  predecodeReq.ftbSlots := io.fromFTQ.predecodeQueryResp.ftbSlots

  predecode.io.flush             := io.flush
  predecode.io.req := predecodeReq
  predecode.io.fire := fetchS2.fire

  val predecodeInfo = predecode.io.predecodeInfo
  val predecodeInstEnd = predecode.io.instEnd
  // 这一块翻译失败。后面的字节不是指令，只留下起始槽上的异常。
  val fetchExcept = fetchS2.bits.except
  val predecodeRedirect = predecodeInfo.redirectValid && fetchS2.fire
  fetchPipe.io.predecodeFlush := predecodeRedirect
  lookupPipe.io.flush := io.flush || predecodeRedirect
  wayLookup.io.flush := io.flush || predecodeRedirect
  //ibuffer
  ibuffer.io.flush                   := io.flush
  ibuffer.io.enq.valid               := fetchS2.valid
  ibuffer.io.enq.bits.ftqPtr         := fetchS2.bits.ftqPtr
  ibuffer.io.enq.bits.slots          := fetchS2.bits.inst
  ibuffer.io.enq.bits.slotInstEnd    := predecodeInstEnd
  ibuffer.io.enq.bits.lastSlotOffset := predecodeInfo.end.endOffset
  ibuffer.io.enq.bits.except         := fetchExcept
  io.toBackend.inst.zip(ibuffer.io.deq).foreach { case (out, deq) =>
    out.valid := deq.valid
    out.bits  := deq.bits
    deq.ready := out.ready
  }

  io.toFTQ.predecodeUpdate.valid              := fetchS2.fire
  io.toFTQ.predecodeUpdate.bits.preDecodeInfo := predecodeInfo
  io.toFTQ.predecodeUpdate.bits.startPC       := fetchS2.bits.startPC
}
