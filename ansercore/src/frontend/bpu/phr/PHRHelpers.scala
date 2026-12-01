package ansercore.frontend.bpu.phr

import chisel3._
import chisel3.util.{Cat, Mux1H}
import utils.Rota

trait PHRHelper {
  this: HasPHRParameters =>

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

  // savedLowChunks(0) 保存下一写槽前一槽，在 taken 写回之前取样。
  def captureCheckpoint(logicalPHR: UInt, nextWritePtr: PHRPtr): PHRCheckpoint = {
    require(logicalPHR.getWidth == MaxHistoryBits)
    val checkpoint = Wire(new PHRCheckpoint)
    checkpoint.nextWritePtr := nextWritePtr
    for (age <- checkpoint.savedLowChunks.indices) {
      checkpoint.savedLowChunks(age) := logicalPHR((age + 1) * Shamt - 1, age * Shamt)
    }
    checkpoint
  }

  def readLogicalAtCheckpoint(phrRing: Vec[UInt], checkpoint: PHRCheckpoint): UInt = {
    val historyAtSavedPtr = readLogical(phrRing, checkpoint.nextWritePtr)
    val savedBitCount = RemainChunks * Shamt
    if (savedBitCount == 0) historyAtSavedPtr
    else Cat(historyAtSavedPtr(MaxHistoryBits - 1, savedBitCount), checkpoint.savedLowChunks.asUInt)
  }

  // 从 nextWritePtr 开始往回写，hash 的低位 chunk 写入下一写槽。
  def advanceTaken(checkpoint: PHRCheckpoint, pathHashBits: UInt): Vec[UInt] = {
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
  def restoreOrAdvance(phrRing: Vec[UInt], checkpoint: PHRCheckpoint, taken: Bool, pathHashBits: UInt): Vec[UInt] = {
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
