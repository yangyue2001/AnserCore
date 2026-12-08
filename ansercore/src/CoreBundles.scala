package ansercore

import chisel3._
import chisel3.util._
import ansercore.frontend.ftq.FTQPosition
import ansercore.frontend.IFUToBackendIO
import ansercore.mmu.l1Tlb.{ITlbReq, ITLBResp, TLBAccessIO}
import ansercore.mmu.pmp.PMPQueryIO
import ansercore.mmu.pma.PMAQueryIO
import ansercore.frontend.CFIAttribute
import ansercore.frontend.FTQToBackendIO

class TopToFrontendIO extends AnserBundle{
  val resetVector = Output(UInt(PCWidth.W))
  val hartId = Output(UInt(hartIdWidth.W))
}


class BackendToFrontendIO extends AnserBundle{
  val fencei = Output(Bool())
  val commit = Valid(new FTQPosition)
  val redirect = Valid(new BackendRedirect)
  val predQuery = Output(new FTQPosition)
}


class FrontendToBackendIO extends AnserBundle {
  val fromIFU = new IFUToBackendIO
  val fromFTQ = new FTQToBackendIO
}


class FrontendMMUIO extends AnserBundle {
  val itlb = new TLBAccessIO(new ITlbReq, new ITLBResp)
  val pmp = new PMPQueryIO
  val pma = new PMAQueryIO
}


// FrontEnd <=> BackEnd
class BackendRedirect extends AnserBundle{
  val redirectPosition = new FTQPosition
  val target = UInt(PCWidth.W)
  val fetchAction = BackendFetchAction()
  val mispredict = Bool()

  def actualTaken: Bool = mispredict && (fetchAction === BackendFetchAction.useTarget)
}

object BackendFetchAction extends ChiselEnum {
  val replayInst, nextInst, useTarget, waitForResume = Value
}

object PrivMode extends ChiselEnum{
  val uMode = Value("b00".U(2.W))
  val sMode = Value("b01".U(2.W))
  val mMode = Value("b11".U(2.W))
}
