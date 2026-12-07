package ansercore.frontend.ifu.icache

import chisel3._
import chisel3.util._
import utils.CircularQueuePtr
import ansercore.Parameters
import ansercore.frontend.ftq.FTQPtr
import ansercore.frontend.FrontendExcept

class ICacheFetch extends ICacheBundle{
  val fetchPC = UInt(pcWidth.W)
  val ftqPtr = new FTQPtr
  val parallel = Bool()
}

class ICacheFetchResp extends ICacheBundle{
  val ftqPtr = new FTQPtr
  val inst = Vec(FetchBlockNumSlots, UInt((MinInstBytes * 8).W))
  val except = FrontendExcept()
  val startPC = UInt(pcWidth.W)
}

class ICacheMemReq extends ICacheBundle {
  val id = UInt((MshrIdxWidth + 1).W)
  val addr = UInt(ICacheToL2BeatAddrWidth.W)
}

class ICacheMemResp extends ICacheBundle {
  val id = UInt((MshrIdxWidth + 1).W)
  val data = UInt(ICacheToL2DataWidth.W)
  val last = Bool()
}

class ICacheMemIO extends ICacheBundle {
  val req = Decoupled(new ICacheMemReq)
  val resp = Flipped(Decoupled(new ICacheMemResp))
}

class ICacheRefillReq extends ICacheBundle{
  val id = UInt((log2Ceil(NumMshrs) + 1).W)
  val refillInfo = new ICacheRefillInfo
  val pTag = UInt(tagWidth.W)
  val data = UInt(CachelineBits.W)
}

class ICacheRefillInfo extends ICacheBundle{
  val setIdx = UInt(SetIdxWidth.W)
  val wayMask = UInt(numWays.W)
}

class ICacheRefillIO extends ICacheBundle {
  val req = Decoupled(new ICacheRefillReq)
  // The array returns the request ID when it writes the line.
  val done = Flipped(Valid(UInt((MshrIdxWidth + 1).W)))
}

class ICacheMissReq extends ICacheBundle{
  val setIdx = UInt(SetIdxWidth.W)
  val wayMask = Vec(2, UInt(numWays.W))
  val pTag = UInt(tagWidth.W)
  val crossCacheline = Bool()
}

class ICacheTagEntry extends ICacheBundle{
  val valid = Bool()
  val tag = UInt(tagWidth.W)
}

class ICacheDataEntry extends ICacheBundle{
  val data = UInt(DataWidth.W)
}

//wayLookup

class WayLookupPtr(implicit p: Parameters) extends CircularQueuePtr[WayLookupPtr](p.frontendParameters.ifuParameters.icache.wayLookupSize)

class WayLookupTLBInfo extends ICacheBundle{
  val isNC = Bool()
  val isMMIO = Bool()
}

class WayLookupPacket extends ICacheBundle{
  val wayLookupInfo = new WayLookupEntry
  val exceptInfo = FrontendExcept()
}


class WayLookupExceptionEntry extends ICacheBundle{
  val ptr = UInt(WayLookupWidth.W)
  val except = FrontendExcept()
}

class WayLookupCacheInfo extends ICacheBundle{
  val vSetIdx = UInt(SetIdxWidth.W)
  val crossCacheline = Bool()
  val inFlying = Vec(2, Bool())
  val wayMask = Vec(2, UInt(numWays.W))
}

class WayLookupEntry extends ICacheBundle{
  val itlbInfo = new WayLookupTLBInfo
  val cacheInfo = new WayLookupCacheInfo
}

//MissUnit
class MshrEntry extends ICacheBundle{
  val state = MSHRState()
  val refillWay = UInt(numWays.W)
  val setIdx = UInt(SetIdxWidth.W)
  val tag = UInt(tagWidth.W)

  def isIDLE: Bool = state === MSHRState.idle
  def isPending: Bool = (state =/= MSHRState.idle) && (state =/= MSHRState.discard)
  def isIssue: Bool = state === MSHRState.issue
}

object MSHRState extends ChiselEnum{
  val idle, issue, response, refill, discard = Value
}

class MissDataBuffer extends ICacheBundle {
  val refill = Bool()
  val beats = UInt(ICacheToL2BeatWidth.W)
  val idx = UInt(log2Ceil(NumMshrs).W)
  val data = Vec(ICacheToL2BeatsPerLine, UInt(ICacheToL2DataWidth.W))
}


class MSHRLookupProbeIO extends ICacheBundle {
  val setIdx = Output(UInt(SetIdxWidth.W))
  val tag = Output(UInt(tagWidth.W))
  val pendingLineWayOH = Input(UInt(numWays.W))
}

class MSHRFetchProbeIO extends ICacheBundle {
  val setIdx = Output(UInt(SetIdxWidth.W))
  val wayOH = Output(UInt(numWays.W))
  val refillPending = Input(Bool())
}


class MSHRAllocReq extends ICacheBundle {
  val setIdx = UInt(SetIdxWidth.W)
  val tag = UInt(tagWidth.W)
  val wayOH = UInt(numWays.W)
}
