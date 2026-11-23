package ansercore.frontend.bpu.phr

import chisel3._
import chisel3.util._

class PHR extends PHRModule with PHRHelper {
  class PHRIO extends PHRBundle {
    val s1Fire = Input(Bool())
    val s2Fire = Input(Bool())
    val s0FoldedPHR = Output(new PHRAllFoldedHistories)
    val s1FoldedPHR = Output(new PHRAllFoldedHistories)
    val s3Checkpoint = Output(new PHRMeta)
    val s1TakenUpdate = Flipped(Valid(new PHRUpdate))
    val s2Override = Flipped(Valid(new PHROverride))
    val s3Override = Flipped(Valid(new PHROverride))
    val redirect = Flipped(Valid(new PHRRedirect))
    val trainCheckpoint = Input(new PHRMeta)
    val trainFoldedPHR = Output(new PHRAllFoldedHistories)
  }

  val io = IO(new PHRIO)

  val nextWritePtr = RegInit(0.U.asTypeOf(new PHRPtr(RingChunks)))
  val phrRing = RegInit(0.U.asTypeOf(Vec(RingChunks, UInt(Shamt.W))))
  val currentFoldedPHR = RegInit(0.U.asTypeOf(new PHRAllFoldedHistories))

  // 预测前的现场随块前进，包括预测 not-taken 的块。
  val currentLogicalPHR = readLogical(phrRing, nextWritePtr)
  val s1Checkpoint = captureMeta(currentLogicalPHR, nextWritePtr)
  val s2Checkpoint = RegEnable(s1Checkpoint, io.s1Fire)
  val s3Checkpoint = RegEnable(s2Checkpoint, io.s2Fire)
  io.s3Checkpoint := s3Checkpoint

  val correctionValid = io.redirect.valid || io.s3Override.valid || io.s2Override.valid
  val selectedCorrection = MuxCase(io.s2Override.bits, Seq(
    io.redirect.valid -> io.redirect.bits.correction,
    io.s3Override.valid -> io.s3Override.bits,
  ))
  val recoveryCheckpoint = MuxCase(s2Checkpoint, Seq(
    io.redirect.valid -> io.redirect.bits.checkpoint,
    io.s3Override.valid -> s3Checkpoint,
  ))
  val s1Path = io.s1TakenUpdate.bits
  val s1PathHash = pathHash(s1Path.startPC, s1Path.target)
  val correctionPath = selectedCorrection.path
  val correctionPathHash = pathHash(correctionPath.startPC, correctionPath.target)

  // 正常 taken 做增量折叠。纠错从预测前的现场重建，按实际方向可再推进一次。
  val restoredLogicalPHR = readLogicalAtMeta(phrRing, recoveryCheckpoint)
  val correctedLogicalPHR = Mux(
    selectedCorrection.taken,
    ((restoredLogicalPHR << Shamt) ^ correctionPathHash)(MaxHistoryBits - 1, 0),
    restoredLogicalPHR,
  )
  val nextFoldedPHR = MuxCase(currentFoldedPHR, Seq(
    correctionValid -> currentFoldedPHR.foldFromPHR(correctedLogicalPHR),
    io.s1TakenUpdate.valid -> currentFoldedPHR.updateFolded(currentLogicalPHR, s1PathHash),
  ))

  val ringCheckpoint = Mux(correctionValid, recoveryCheckpoint, s1Checkpoint)
  val ringPathHash = Mux(correctionValid, correctionPathHash, s1PathHash)
  // 写使能有效时，只有纠正为 not-taken 才原地恢复指针。
  val restoreOnly = correctionValid && !selectedCorrection.taken
  when(correctionValid || io.s1TakenUpdate.valid) {
    phrRing := restoreOrAdvance(phrRing, ringCheckpoint, !restoreOnly, ringPathHash)
    nextWritePtr := Mux(restoreOnly, ringCheckpoint.nextWritePtr, ringCheckpoint.nextWritePtr + 1.U)
  }
  currentFoldedPHR := nextFoldedPHR

  // S0 和同拍选择的新 PC 对齐，S1 使用当前块预测前的历史。
  io.s0FoldedPHR := nextFoldedPHR
  io.s1FoldedPHR := currentFoldedPHR
  io.trainFoldedPHR := currentFoldedPHR.foldFromPHR(readLogicalAtMeta(phrRing, io.trainCheckpoint))
}
