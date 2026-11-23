package ansercore.frontend.bpu.phr

import chisel3._
import chisel3.util.{Cat, Mux1H}
import utils.{Rota, XorFold}

trait PHRHelper {
  this: HasPHRParameters =>

  def pathHash(startPC: UInt, target: UInt): UInt = {
    require(startPC.getWidth == pcWidth)
    require(target.getWidth == pcWidth)
    require(HashWidth < pcWidth)
    // 两个输入都已去掉字节地址 bit 0，再跳过各自的 bit 0。
    startPC(HashWidth, 1) ^ target(HashWidth, 1)
  }

  def readLogical(phrRing: Vec[UInt], nextWritePtr: PHRPtr): UInt = {
    require(phrRing.length == RingChunks)
    require(phrRing.head.getWidth == Shamt)
    require(nextWritePtr.entries == RingChunks)
    // nextWritePtr 指向下一写槽。chunk 0 取 nextWritePtr 前一槽，放在逻辑历史的最低位。
    val chunksByAge = VecInit((0 until LogicalHistoryChunks).map { age =>
      Rota(phrRing, age + 1, Rota.Right)(nextWritePtr.value)
    })
    chunksByAge.asUInt(MaxHistoryBits - 1, 0)
  }

  def computeFolded(logicalPHR: UInt, foldedLen: Int, histLen: Int): UInt = {
    require(logicalPHR.getWidth == MaxHistoryBits)
    require(foldedLen <= MaxHistoryBits)
    require(histLen <= MaxHistoryBits)
    XorFold(logicalPHR, inWidth = histLen, outWidth = foldedLen)
  }

  // savedLowChunks(0) 保存下一写槽前一槽，在 taken 写回之前取样。
  def captureMeta(logicalPHR: UInt, nextWritePtr: PHRPtr): PHRMeta = {
    require(logicalPHR.getWidth == MaxHistoryBits)
    val checkpoint = Wire(new PHRMeta)
    checkpoint.nextWritePtr := nextWritePtr
    for (age <- checkpoint.savedLowChunks.indices) {
      checkpoint.savedLowChunks(age) := logicalPHR((age + 1) * Shamt - 1, age * Shamt)
    }
    checkpoint
  }

  def readLogicalAtMeta(phrRing: Vec[UInt], checkpoint: PHRMeta): UInt = {
    val historyAtSavedPtr = readLogical(phrRing, checkpoint.nextWritePtr)
    val savedBitCount = RemainChunks * Shamt
    if (savedBitCount == 0) historyAtSavedPtr
    else Cat(historyAtSavedPtr(MaxHistoryBits - 1, savedBitCount), checkpoint.savedLowChunks.asUInt)
  }

  // 从 nextWritePtr 开始往回写，hash 的低位 chunk 写入下一写槽。
  def advanceTaken(checkpoint: PHRMeta, pathHashBits: UInt): Vec[UInt] = {
    require(pathHashBits.getWidth == HashWidth)
    val hashChunks = pathHashBits.asTypeOf(Vec(HashChunks, UInt(Shamt.W)))
    val takenWriteChunks = Wire(chiselTypeOf(hashChunks))
    takenWriteChunks(0) := hashChunks(0)
    for (chunkIndex <- 1 until HashChunks) {
      takenWriteChunks(chunkIndex) := checkpoint.savedLowChunks(chunkIndex - 1) ^ hashChunks(chunkIndex)
    }
    takenWriteChunks
  }

  // 以 checkpoint 为写入基准，taken 时同时混入路径 hash。
  def restoreOrAdvance(phrRing: Vec[UInt], checkpoint: PHRMeta, taken: Bool, pathHashBits: UInt): Vec[UInt] = {
    val takenWriteChunks = advanceTaken(checkpoint, pathHashBits)

    val chunkWriteData = takenWriteChunks(0) +: (1 until HashChunks).map { chunkIndex =>
      Mux(taken, takenWriteChunks(chunkIndex), checkpoint.savedLowChunks(chunkIndex - 1))
    }
    val nextWritePtrOH = checkpoint.nextWritePtr.toOH
    val nextPhrRing = WireInit(phrRing)
    for (slot <- phrRing.indices) {
      val chunkWriteEnables = (0 until HashChunks).map { chunkIndex =>
        val chunkTargetsSlot = nextWritePtrOH((slot + chunkIndex) % RingChunks)
        if (chunkIndex == 0) chunkTargetsSlot && taken else chunkTargetsSlot
      }
      when(VecInit(chunkWriteEnables).asUInt.orR) {
        nextPhrRing(slot) := Mux1H(chunkWriteEnables, chunkWriteData)
      }
    }
    nextPhrRing
  }
}
