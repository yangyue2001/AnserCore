package ansercore.frontend.ifu.wayLookupQueue

import chisel3._
import chisel3.util._

import utils.HasCircularQueuePtrHelper
import ansercore.frontend.FrontendExcept

class WayLookupQueue extends WayLookupQueueModule with HasCircularQueuePtrHelper {
  class WayLookupQueueIO extends WayLookupQueueBundle{
    val flush = Input(Bool())
    val lookupPush = Flipped(Decoupled(new WayLookupPacket))
    val fetchPop = Decoupled(new WayLookupPacket)
    val probe = Flipped(new WayLookupProbeIO)
  }

  val io = IO(new WayLookupQueueIO)

  //-----------------------alias------------------------------//
  val flush = io.flush
  val pushPacket = io.lookupPush.bits
  val pushValid = io.lookupPush.valid
  val fetchPopReady = io.fetchPop.ready
  val pushFire = io.lookupPush.fire
  val popFire = io.fetchPop.fire

  //-----------------------fifo-------------------------------//
  // lookup 入队、fetch 出队，两拍不必对齐。异常全队只挂一份，用入队指针指到对应项。
  val entries = Reg(Vec(WayLookupQueueDepth, new WayLookupEntry))
  val exceptEntry = RegInit(0.U.asTypeOf(new WayLookupExceptionEntry))
  val pushPtr = RegInit(0.U.asTypeOf(new WayLookupPtr))
  val popPtr = RegInit(0.U.asTypeOf(new WayLookupPtr))
  val full = isFull(pushPtr, popPtr)
  val empty = isEmpty(pushPtr, popPtr)
  val occupied = circularRangMask(popPtr, pushPtr)


  val exceptValid = exceptEntry.valid
  // 队里已经有一条异常时，新的 lookup 停住。
  val exceptStall = exceptValid
  val pushReady = !(full || exceptStall)

  when(flush){
    pushPtr := 0.U.asTypeOf(new WayLookupPtr)
  }.elsewhen(pushFire){
    pushPtr := pushPtr + 1.U
  }

  when(flush){
    popPtr := 0.U.asTypeOf(new WayLookupPtr)
  }.elsewhen(popFire){
    popPtr := popPtr + 1.U
  }

  when(flush){
    exceptEntry := 0.U.asTypeOf(new WayLookupExceptionEntry)
  }.elsewhen(pushFire){
    exceptEntry.ptr := pushPtr.value
    exceptEntry.except := pushPacket.exceptInfo
  }

  //没问题更新
  entries.zipWithIndex.foreach{ case(entry, idx) =>
    val pushEn = pushFire && pushPtr.value === idx.U
    when(pushEn){
      entry := pushPacket.wayLookupInfo
    }
  }
  //---------------------pop----------------------------------//
  val popEntry = entries(popPtr.value)
  val popValid = !empty
  val popPacket = Wire(new WayLookupPacket)
  popPacket.wayLookupInfo := popEntry
  popPacket.exceptInfo := Mux(exceptEntry.ptr === popPtr.value, exceptEntry.except, FrontendExcept.none)

  io.lookupPush.ready := pushReady
  io.fetchPop.valid := popValid || pushValid
  io.fetchPop.bits := Mux(empty, pushPacket, popPacket)

  // way 为 0 不会撞上。只看还没被取指取走的项。
  def cachelineConflict(setIdx: UInt, wayMask: UInt): Bool = {
    entries.zipWithIndex.map { case (entry, idx) =>
      val valid = occupied(idx)
      val cacheable = !entry.itlbInfo.isNC && !entry.itlbInfo.isMMIO
      val set = entry.cacheInfo.vSetIdx
      val hit = valid && cacheable && (set === setIdx) &&
        (entry.cacheInfo.wayMask & wayMask).orR
      hit
    }.reduce(_ || _)
  }

  io.probe.conflict := cachelineConflict(io.probe.setIdx, io.probe.wayOH)
}
