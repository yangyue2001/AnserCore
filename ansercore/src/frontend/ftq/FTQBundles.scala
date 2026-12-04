package ansercore.frontend.ftq

import chisel3._
import utils.CircularQueuePtr
import ansercore.frontend.FetchBlock
import ansercore.frontend.bpu.HasBPUParameters
import ansercore.frontend.bpu.ftb.FTBSlots
import ansercore.frontend.bpu.ittage.ITTAGEMeta
import ansercore.frontend.bpu.phr.PHRCheckpoint
import ansercore.frontend.bpu.ras.RASCheckpoint
import ansercore.frontend.bpu.tage.TAGEMeta


class FTQPtr(implicit ftq: FTQParameters)  extends CircularQueuePtr[FTQPtr](ftq.ftqSize)

class FTQSpecEntry extends FTQBundle {
  val rasCheckpoint = new RASCheckpoint
  val phrCheckpoint = new PHRCheckpoint
}


class FTQMetaEntry extends FTQBundle with HasBPUParameters {
  val ftbMeta = new FTBSlots
  val tageMeta = Vec(NumBr, new TAGEMeta)
  val ittageMeta = new ITTAGEMeta
}


class FTQEntry extends FTQBundle {
  val spec = new FTQSpecEntry  // for redirect 的时候 恢复用的
  val fetchBlock = new FetchBlock
  val mispredict = Bool()
  val meta = new FTQMetaEntry
  val isRVC = Vec(FetchBlockNumSlots, Bool())
}

class FTQPosition extends FTQBundle{
  val ptr = new FTQPtr
  val offset = UInt(FetchBlockOffsetWidth.W)
}
