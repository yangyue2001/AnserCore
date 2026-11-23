package ansercore.frontend.bpu.phr

import chisel3._
import chisel3.util._

import utils.{QueuePtr, XorFold}


class PHRPtr(chunks: Int) extends QueuePtr[PHRPtr](chunks)


class PHRMeta extends PHRBundle {
  val nextWritePtr = new PHRPtr(RingChunks)
  val savedLowChunks = Vec(RemainChunks, UInt(Shamt.W))
}

class PHRUpdate extends PHRBundle {
  val startPC = UInt(pcWidth.W)
  val target = UInt(pcWidth.W)
}

class PHROverride extends PHRBundle {
  val taken = Bool()
  val path = new PHRUpdate
}

class PHRRedirect extends PHRBundle {
  val checkpoint = new PHRMeta
  val correction = new PHROverride
}

class PHRFoldedHistory(implicit info: FoldedHistoryInfo) extends PHRBundle with PHRHelper {

  val foldInfo = info
  val foldedHist = UInt(info.FoldedLength.W)

  def foldFromPHR(logicalPHR: UInt): UInt =
    computeFolded(logicalPHR, info.FoldedLength, info.HistoryLength)

  def updateFolded(evictedBits: UInt, pathHashBits: UInt): UInt = {
    val historyLen = info.HistoryLength
    val foldedWidth = info.FoldedLength
    val evictedBitCount = math.min(Shamt, historyLen)
    require(evictedBits.getWidth == evictedBitCount)
    require(pathHashBits.getWidth == HashWidth)

    // 先旋转旧折叠值，再异或掉移出该表窗口的位在旋转后的贡献。
    val evictedFoldOffset = (historyLen - evictedBitCount + Shamt) % foldedWidth
    val foldedEvictedBits = XorFold(evictedBits, foldedWidth).rotateLeft(evictedFoldOffset)
    val foldedPathHash = XorFold(pathHashBits, inWidth = math.min(historyLen, HashWidth), outWidth = foldedWidth)
    foldedHist.rotateLeft(Shamt % foldedWidth) ^ foldedEvictedBits ^ foldedPathHash
  }
}

class PHRAllFoldedHistories extends PHRBundle {
  val allHist = MixedVec(AllFoldedHistoryInfo.toSeq.sortBy(_.asTuple).map { implicit info =>
    new PHRFoldedHistory
  })

  def getHistWithInfo(info: FoldedHistoryInfo): PHRFoldedHistory = {
    val selected = allHist.filter(_.foldInfo == info)
    require(selected.length == 1)
    selected.head
  }

  def foldFromPHR(logicalPHR: UInt): PHRAllFoldedHistories = {
    val result = Wire(new PHRAllFoldedHistories)
    result.allHist.foreach { hist =>
      hist.foldedHist := hist.foldFromPHR(logicalPHR)
    }
    result
  }

  def updateFolded(logicalPHR: UInt, pathHashBits: UInt): PHRAllFoldedHistories = {
    require(logicalPHR.getWidth == MaxHistoryBits)
    val result = Wire(new PHRAllFoldedHistories)
    for ((currentFold, nextFold) <- allHist.zip(result.allHist)) {
      val historyLen = currentFold.foldInfo.HistoryLength
      val evictedBits = logicalPHR(historyLen - 1, math.max(0, historyLen - Shamt))
      nextFold.foldedHist := currentFold.updateFolded(evictedBits, pathHashBits)
    }
    result
  }
}
