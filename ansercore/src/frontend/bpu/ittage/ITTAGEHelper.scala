package ansercore.frontend.bpu.ittage

import chisel3._
import chisel3.util._
import utils.{HighPriorityOH, LowPriorityOH, Mux1H, XorFold}
import ansercore.frontend.bpu.tage.TAGETableInfo

trait ITTAGEHelper {
  this: HasITTAGEParameters =>

  // 1 bank 不占 PC 低位。set 和 tag 从 bit 0 取。
  def BankPCLow: Int = if (NumBanks == 1) 0 else BankIdxWidth

  def getBankMask(pc: UInt): UInt = {
    require(pc.getWidth == PCWidth)
    val mask = if (NumBanks == 1) {
      1.U(1.W)
    } else {
      val bank = pc(BankIdxWidth - 1, 0)
      require(bank.getWidth == BankIdxWidth)
      UIntToOH(bank, NumBanks)
    }
    require(mask.getWidth == NumBanks)
    mask
  }

  def bankSelected(valid: Bool, bankMask: UInt, bankIdx: Int): Bool = {
    if (NumBanks == 1) valid else valid && bankMask(bankIdx)
  }

  // 1 个 bank 直接连那一块 SRAM。多 bank 才寄存掩码并选择。
  def assignBankRead[T <: Data](
    dest: scala.collection.Seq[T],
    bankData: scala.collection.Seq[scala.collection.Seq[T]],
    bankMask: UInt,
    readValid: Bool,
  ): Unit = {
    if (NumBanks == 1) {
      dest.zipWithIndex.foreach { case (entry, idx) =>
        entry := bankData.head(idx)
      }
    } else {
      val readBank = RegEnable(bankMask, readValid)
      dest.zipWithIndex.foreach { case (entry, idx) =>
        entry := Mux1H((0 until NumBanks).map { bankIdx =>
          readBank(bankIdx) -> bankData(bankIdx)(idx)
        })
      }
    }
  }

  def getSetIndex(pc: UInt, hist: ITTAGEFoldedHist)(implicit info: TAGETableInfo): UInt = {
    require(pc.getWidth == PCWidth)
    val forIdx = hist.forIdx
    require(forIdx.getWidth == SetIdxWidth)
    val pcSet = pc(SetIdxWidth + BankPCLow - 1, BankPCLow)
    require(pcSet.getWidth == SetIdxWidth)
    XorFold(Cat(pcSet, forIdx), SetIdxWidth)
  }

  def getTag(pc: UInt, hist: ITTAGEFoldedHist)(implicit info: TAGETableInfo): UInt = {
    require(pc.getWidth == PCWidth)
    require(SetIdxWidth + BankPCLow + TagWidth <= PCWidth, "pc is shorter than set + tag")
    val hist0 = hist.forTag(0)
    val hist1 = hist.forTag(1)
    require(hist0.getWidth == TagWidth)
    require(hist1.getWidth == TagWidth)
    val pcTag = pc(SetIdxWidth + BankPCLow + TagWidth - 1, SetIdxWidth + BankPCLow)
    require(pcTag.getWidth == TagWidth)
    XorFold(Cat(pcTag, hist0, hist1), TagWidth)
  }

  def getRegion(pc: UInt): UInt = {
    require(pc.getWidth == PCWidth)
    val region = pc(PCWidth-1, TargetOffsetWidth)
    require(region.getWidth == RegionWidth)
    region
  }

  def getOffset(target: UInt): UInt = {
    require(target.getWidth == PCWidth)
    val offset = target(TargetOffsetWidth-1, 0)
    require(offset.getWidth == TargetOffsetWidth)
    offset
  }

  protected final class ResolvedTables(
    val wayHits: Seq[UInt],
    val providerOH: UInt,
    val providerEntry: ITTAGEEntry,
    val altOH: UInt,
    val altEntry: ITTAGEEntry,
  ) {
    def providerValid: Bool = providerOH.orR
    def altValid: Bool = altOH.orR
  }

  protected def getTags(pc: UInt, phr: ITTAGEAllFoldedHistories): Seq[UInt] =
    TableInfos.zip(phr.hist).map { case (info, hist) => getTag(pc, hist)(info) }

  protected def resolveTables(responses: Seq[ITTAGETableResp], tags: Seq[UInt]): ResolvedTables = {
    require(responses.size == NumTables && tags.size == NumTables)
    val wayHits = responses.zip(tags).map { case (resp, tag) =>
      VecInit(resp.byWay.map(_.tag === tag)).asUInt
    }
    val tableEntries = responses.zip(wayHits).map { case (resp, hits) =>
      if (NumWays == 1) resp.byWay.head else Mux1H(hits, resp.byWay)
    }
    val tableHits = VecInit(wayHits.map(_.orR)).asUInt
    val providerOH = HighPriorityOH(tableHits)
    val altOH = HighPriorityOH(tableHits & ~providerOH)
    new ResolvedTables(
      wayHits, providerOH,
      Mux1H(providerOH, tableEntries), altOH, Mux1H(altOH, tableEntries),
    )
  }

  // 返回可分配的 one-hot way。已有同 tag 的受保护项时，本表禁止分配。
  protected def allocationWayOH(resp: ITTAGETableResp, hits: UInt): UInt = {
    if (NumWays == 1) {
      resp.entry.get.useful.isSaturateNegative
    } else {
      val free = VecInit(resp.byWay.map(_.useful.isSaturateNegative)).asUInt
      val matchingFree = hits & free
      val candidates = Mux(matchingFree.orR, matchingFree, free)
      Mux((hits & ~free).orR, 0.U, LowPriorityOH(candidates))
    }
  }

  protected def targetOf(entry: ITTAGEEntry, pcRegion: UInt, regions: Vec[RegionEntry]): UInt = {
    require(pcRegion.getWidth == RegionWidth)
    Cat(Mux(entry.usePCRegion, pcRegion, regions(entry.pointer).region), entry.offset)
  }

  protected def targetMatches(entry: ITTAGEEntry, target: UInt, targetInPCRegion: Bool, regions: Vec[RegionEntry]): Bool = {
    val regionMatches = Mux(entry.usePCRegion, targetInPCRegion, regions(entry.pointer).region === getRegion(target))
    regionMatches && entry.offset === getOffset(target)
  }
}
