package ansercore.frontend.ifu

import chisel3._
import chisel3.util._
import ansercore.frontend.FTQToIFUIO
import ansercore.frontend.IFUToFTQIO
import ansercore.frontend.IFUToBackendIO
import ansercore.frontend.ftq.FTQPtr
import ansercore.frontend.ifu.icache.ICache
import ansercore.frontend.ifu.icache.ICacheMemReq
import ansercore.frontend.ifu.icache.ICacheMemResp
import ansercore.frontend.ifu.predecode.PreDecode
import ansercore.frontend.ifu.ibuffer.IBuffer
import ansercore.FrontendToMMUIO
import ansercore.MMUToFrontendIO
import ansercore.PrivMode
import ansercore.frontend.ifu.predecode.PreDecodeReq

class IFU extends IFUModule {
  class IFUIO extends IFUBundle {
    val flush     = Input(Bool())
    val fencei    = Input(Bool())
    val fromFTQ   = Flipped(new FTQToIFUIO)
    val toFTQ     = Valid(new IFUToFTQIO)
    val toBackend = new IFUToBackendIO
    val toMMU     = Output(new FrontendToMMUIO)
    val fromMMU   = Input(new MMUToFrontendIO)
    val memReq    = Decoupled(new ICacheMemReq)
    val memResp   = Flipped(Decoupled(new ICacheMemResp))
  }
  val io: IFUIO = IO(new IFUIO)
  //alias
  val backendRedirect = io.flush
  val predecodeRedirect = Wire(Bool())


  val icache    = Module(new ICache)
  val predecode = Module(new PreDecode)
  val ibuffer   = Module(new IBuffer)

  icache.io.flush             := backendRedirect
  icache.io.predecodeFlush    := predecodeRedirect
  icache.io.fencei            := io.fencei
  icache.io.fromMMU           := io.fromMMU
  io.toMMU                    := icache.io.toMMU
  icache.io.bpuOverride.valid := io.fromFTQ.s3Override
  icache.io.bpuOverride.bits  := 0.U.asTypeOf(new FTQPtr)
  icache.io.memReq <> io.memReq
  icache.io.memResp <> io.memResp

  icache.io.lookup  <> io.fromFTQ.lookUp

  val fetch = io.fromFTQ.fetch
  icache.io.fetch.valid := fetch.valid
  icache.io.fetch.bits := fetch.bits.icacheFetch
  fetch.ready := icache.io.fetch.ready

  // ifuPrediction 跟着 icache 的 fire 走，s2 才和取回的指令对齐。
  val fetchS0Fire = icache.io.fetchS0Fire
  val fetchS1Fire = icache.io.fetchS1Fire
  val s0Prediction = fetch.bits.ifuPrediction
  val s1Prediction = RegEnable(s0Prediction, fetchS0Fire)
  val s2Prediction = RegEnable(s1Prediction, fetchS1Fire)


  val icacheS3Resp = icache.io.fetchResp.bits
  val ifuS3Valid = icache.io.fetchResp.valid
  val ifuS3Ready = ibuffer.io.enq.ready
  icache.io.fetchResp.ready := ifuS3Ready
  val ifuS3Fire = ifuS3Valid && ifuS3Ready
  //predecode
  val predecodeReq = Wire(new PreDecodeReq)
  predecodeReq.inst := icacheS3Resp.inst
  predecodeReq.predTaken := s2Prediction.taken
  predecodeReq.predEndOffset := s2Prediction.endOffset
  predecodeReq.startPC := icacheS3Resp.startPC
  predecodeReq.rasTopAddr := s2Prediction.rasTopAddr
  predecodeReq.predTarget := s2Prediction.target

  predecode.io.flush             := io.flush
  predecode.io.req := predecodeReq
  predecode.io.fire := ifuS3Fire

  val predecodeInfo = predecode.io.predecodeInfo
  val predecodeInstEnd = predecode.io.instEnd
  // 这一块翻译失败。后面的字节不是指令，只留下起始槽上的异常。
  val fetchExcept = icacheS3Resp.except
  predecodeRedirect := predecodeInfo.redirectValid && ifuS3Fire
  //ibuffer
  ibuffer.io.flush                   := io.flush
  ibuffer.io.enq.valid               := ifuS3Valid
  ibuffer.io.enq.bits.ftqPtr         := icacheS3Resp.ftqPtr
  ibuffer.io.enq.bits.slots          := icacheS3Resp.inst
  ibuffer.io.enq.bits.slotInstEnd    := predecodeInstEnd
  ibuffer.io.enq.bits.lastSlotOffset := predecodeInfo.endOffset
  ibuffer.io.enq.bits.except         := fetchExcept
  io.toBackend.inst.zip(ibuffer.io.deq).foreach { case (out, deq) =>
    out.valid := deq.valid
    out.bits  := deq.bits
    deq.ready := out.ready
  }

  io.toFTQ.valid              := ifuS3Fire
  io.toFTQ.bits.ftqPtr        := icacheS3Resp.ftqPtr
  io.toFTQ.bits.preDecodeInfo := predecodeInfo
  io.toFTQ.bits.startPC       := icacheS3Resp.startPC
}
