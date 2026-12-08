package ansercore.backend.softBackend

import chisel3._
import chisel3.util._
import ansercore.BackendToFrontendIO
import ansercore.FrontendToBackendIO
import ansercore.frontend.ifu.predecode.PreDecodeHelper
import ansercore.PrivMode
import ansercore.frontend.FrontendExcept
import ansercore.frontend.ftq.FTQPosition
import ansercore.mmu.MMUCtr
import ansercore.BackendRedirect
import difftest.DiffArchCommit
import difftest.DifftestModule

// ideal_backend_inst returns taken/target plus the architectural state.
// gpr/fpr are flat ports because the DPI call itself uses arrays.
class IdealBackendDpi extends ExtModule {
  override def desiredName = "IdealBackendDpi"

  val clock = IO(Input(Clock()))
  val enable = IO(Input(Bool()))
  val pc = IO(Input(UInt(64.W)))
  val inst = IO(Input(UInt(32.W)))
  val page_fault = IO(Input(UInt(8.W)))
  val access_fault = IO(Input(UInt(8.W)))
  val taken = IO(Output(Bool()))
  val target = IO(Output(UInt(64.W)))
  val mmio = IO(Output(UInt(8.W)))
  val flush = IO(Output(Bool()))
  val fencei = IO(Output(Bool()))
  val gpr = Seq.tabulate(32) { i =>
    IO(Output(UInt(64.W))).suggestName(s"gpr_$i")
  }
  val fpr = Seq.tabulate(32) { i =>
    IO(Output(UInt(64.W))).suggestName(s"fpr_$i")
  }
  val csr = IdealBackendDpi.csrNames.map { name =>
    IO(Output(UInt(64.W))).suggestName(name)
  }
  val arch_pc = IO(Output(UInt(64.W)))

  private val csrIndex = IdealBackendDpi.csrNames.indices
    .map(i => s"  assign ${IdealBackendDpi.csrNames(i)} = csr[$i];")
    .mkString("\n")
  private val gprIndex = (0 until 32)
    .map(i => s"  assign gpr_$i = gpr[$i];")
    .mkString("\n")
  private val fprIndex = (0 until 32)
    .map(i => s"  assign fpr_$i = fpr[$i];")
    .mkString("\n")
  private val gprPorts = (0 until 32).map(i => s"output [63:0] gpr_$i")
  private val fprPorts = (0 until 32).map(i => s"output [63:0] fpr_$i")
  private val csrPorts = IdealBackendDpi.csrNames.map(name => s"output [63:0] $name")
  private val ports = Seq(
    "input clock",
    "input enable",
    "input [63:0] pc",
    "input [31:0] inst",
    "input [7:0] page_fault",
    "input [7:0] access_fault",
    "output taken",
    "output [63:0] target",
    "output [7:0] mmio",
    "output flush",
    "output fencei",
  ) ++ gprPorts ++ fprPorts ++ csrPorts ++ Seq("output [63:0] arch_pc")

  setInline(
    s"$desiredName.sv",
    s"""import "DPI-C" function void ideal_backend_inst(
       |  input longint unsigned pc,
       |  input int unsigned inst,
       |  input byte unsigned page_fault,
       |  input byte unsigned access_fault,
       |  output bit taken,
       |  output longint unsigned target,
       |  output longint unsigned gpr[32],
       |  output longint unsigned fpr[32],
       |  output longint unsigned csr[19],
       |  output longint unsigned state_pc,
       |  output byte unsigned mmio,
       |  output bit flush,
       |  output bit fencei
       |);
       |module $desiredName(
       |  ${ports.mkString(",\n  ")}
       |);
       |  bit taken_w;
       |  bit flush_w;
       |  bit fencei_w;
       |  byte unsigned mmio_w;
       |  longint unsigned target_w;
       |  longint unsigned arch_pc_w;
       |  longint unsigned gpr[32];
       |  longint unsigned fpr[32];
       |  longint unsigned csr[19];
       |
       |  // The call writes taken_w and the other outputs before it returns.
       |  always @(posedge clock) begin
       |    if (enable) begin
       |      ideal_backend_inst(
       |        pc, inst, page_fault, access_fault, taken_w, target_w, gpr, fpr,
       |        csr, arch_pc_w, mmio_w, flush_w, fencei_w
       |      );
       |    end
       |  end
       |
       |  assign taken = taken_w;
       |  assign target = target_w;
       |  assign mmio = mmio_w;
       |  assign flush = flush_w;
       |  assign fencei = fencei_w;
       |  assign arch_pc = arch_pc_w;
       |$gprIndex
       |$fprIndex
       |$csrIndex
       |endmodule
       |""".stripMargin,
  )
}

object IdealBackendDpi {
  // Same order as IsaState scalars and DiffCSR.
  val csrNames = Seq(
    "privilege",
    "mstatus",
    "sstatus",
    "mepc",
    "sepc",
    "mtval",
    "stval",
    "mtvec",
    "stvec",
    "mcause",
    "scause",
    "satp",
    "mip",
    "mie",
    "mscratch",
    "sscratch",
    "mideleg",
    "medeleg",
    "fcsr",
  )
  val privilege = 0
  val mstatus = 1
  val satp = 11
}

class SoftBackend extends Module with PreDecodeHelper {
  class SoftBackendIO extends Bundle {
    val mmuCtr = Output(new MMUCtr)
    val fromFrontend = Flipped(new FrontendToBackendIO)
    val toFrontend = new BackendToFrontendIO
  }
  val io = IO(new SoftBackendIO)

  // alias
  val instPort = io.fromFrontend.fromIFU.inst
  val pred = io.fromFrontend.fromFTQ.predQueryResp
  // 一组指令停在端口上，每拍提交一条。最后一条才把整组还给 IBuffer。
  val slotValid = VecInit(instPort.map(_.valid))
  val hasInst = slotValid.asUInt.orR
  val groupCount = PopCount(slotValid)
  val cursor = RegInit(0.U(log2Ceil(DecodeWidth).W))
  val backendReadyGO = Wire(Bool())
  val ready = Wire(Bool())
  ready := !hasInst || backendReadyGO
  val fire = hasInst && ready
  val lastSlot = (groupCount - 1.U)(cursor.getWidth - 1, 0)
  backendReadyGO := hasInst && cursor === lastSlot
  instPort.foreach(_.ready := ready)

  val commitValid = hasInst && !reset.asBool
  val commitFTQPosition = Wire(new FTQPosition)
  val commitPacket = instPort(cursor).bits
  commitFTQPosition.ptr := commitPacket.ftqPtr
  commitFTQPosition.offset := commitPacket.endOffset

  when(reset.asBool || !hasInst || fire) {
    cursor := 0.U
  }.elsewhen(commitValid) {
    cursor := cursor + 1.U
  }
  when(commitValid) {
    assert(instPort(cursor).valid, "soft backend committed an empty slot")
  }

  def bytePc(half: UInt): UInt = {
    val low = Cat(half, 0.U(InstOffsetWidth.W))
    val sign = low(low.getWidth - 1)
    Cat(Fill(64 - low.getWidth, sign), low)
  }
  def privMode(bits: UInt): PrivMode.Type = {
    MuxLookup(bits, PrivMode.mMode)(
      Seq(
        0.U -> PrivMode.uMode,
        1.U -> PrivMode.sMode,
        3.U -> PrivMode.mMode,
      )
    )
  }

  val dpi = Module(new IdealBackendDpi)
  val pageFault = commitPacket.except === FrontendExcept.pageFault
  val accessFault = commitPacket.except === FrontendExcept.accessFault
  dpi.clock := clock
  dpi.enable := commitValid
  dpi.pc := bytePc(pred.cfiPC)
  dpi.inst := commitPacket.inst
  dpi.page_fault := Mux(pageFault, 1.U(8.W), 0.U(8.W))
  dpi.access_fault := Mux(accessFault, 1.U(8.W), 0.U(8.W))

  // The DPI call samples this edge. Its result is visible after the edge,
  // together with the commit that was valid on that edge.
  val committed = RegNext(commitValid, false.B)
  val commitIsRVC = isRVC(commitPacket.inst)
  val fallThroughPC = pred.cfiPC + Mux(commitIsRVC, 1.U, 2.U)
  val predictedCommit = RegNext(bytePc(Mux(pred.taken, pred.target, fallThroughPC)))
  val positionCommit = RegNext(commitFTQPosition) // 查询打拍


  val actualCFI = RegEnable(getCFIType(commitPacket.inst, commitIsRVC).attribute, commitValid)
  val predictedTaken = RegEnable(pred.taken, commitValid)
  val wrongDirection = !actualCFI.isNone && dpi.taken =/= predictedTaken
  val wrongNext = committed && (dpi.arch_pc =/= predictedCommit || wrongDirection)
  // satp 改变或 FENCE.I 提交时，从实际的下一条 PC 重新取指。
  val flushNext = committed && dpi.flush
  val redirectNext = Wire(new BackendRedirect)
  redirectNext.redirectPosition := positionCommit
  redirectNext.taken := committed && dpi.taken
  redirectNext.target := dpi.arch_pc(vaddrWidth - 1, InstOffsetWidth)
  redirectNext.mispredict := wrongNext
  redirectNext.cfiAttribute := actualCFI

  io.toFrontend.commit.valid := committed
  io.toFrontend.commit.bits := positionCommit

  //s0查询
  io.toFrontend.predQuery := commitFTQPosition
  io.toFrontend.redirect.valid := wrongNext || flushNext
  io.toFrontend.redirect.bits := redirectNext
  io.toFrontend.fencei := committed && dpi.fencei

  // The instruction already fetched with the old translation. Keep the new
  // privilege and satp for the cycles after this commit.
  val archPriv = RegInit(3.U(2.W))
  val archMstatus = RegInit(0.U(64.W))
  val archSatp = RegInit(0.U(64.W))
  when(committed) {
    archPriv := dpi.csr(IdealBackendDpi.privilege)(1, 0)
    archMstatus := dpi.csr(IdealBackendDpi.mstatus)
    archSatp := dpi.csr(IdealBackendDpi.satp)
  }
  io.mmuCtr.privMode := privMode(archPriv)
  io.mmuCtr.satp := archSatp
  io.mmuCtr.mstatusMPRV := archMstatus(17)
  io.mmuCtr.mstatusMPP := privMode(archMstatus(12, 11))
  io.mmuCtr.mstatusSUM := archMstatus(18)
  io.mmuCtr.mstatusMXR := archMstatus(19)
  io.mmuCtr.pmpCFG.foreach(_ := 0.U)
  io.mmuCtr.pmpAddr.foreach(_ := 0.U)

  // The call's outputs are already the result. Delay only the commit so
  // the next posedge gives that same instruction to difftest.
  val diff = DifftestModule(new DiffArchCommit)
  diff.valid := committed
  diff.commit(0).valid := true.B
  diff.commit(0).skip := dpi.mmio(0)
  diff.xrf.zip(dpi.gpr).foreach { case (dst, src) => dst := src }
  diff.frf.zip(dpi.fpr).foreach { case (dst, src) => dst := src }
  val csrDst = Seq(
    diff.csr.privilege,
    diff.csr.mstatus,
    diff.csr.sstatus,
    diff.csr.mepc,
    diff.csr.sepc,
    diff.csr.mtval,
    diff.csr.stval,
    diff.csr.mtvec,
    diff.csr.stvec,
    diff.csr.mcause,
    diff.csr.scause,
    diff.csr.satp,
    diff.csr.mip,
    diff.csr.mie,
    diff.csr.mscratch,
    diff.csr.sscratch,
    diff.csr.mideleg,
    diff.csr.medeleg,
    diff.csr.fcsr,
  )
  require(csrDst.length == dpi.csr.length)
  csrDst.zip(dpi.csr).foreach { case (dst, src) => dst := src }
  diff.pc := dpi.arch_pc
}
