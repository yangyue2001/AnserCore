package ansercore.frontend.ifu.wayLookupQueue

import chisel3._
import chisel3.util._

import ansercore.frontend.ifu.icache.HasICacheParameters


case class WayLookupQueueParameters(
  wayLookupQueueDepth: Int = 16,
){
}

trait HasWayLookupQueueParameters extends HasICacheParameters{
  implicit def wayLookupQueueParameters: WayLookupQueueParameters = ifuParameters.wayLookupQueue

  def WayLookupQueueDepth = wayLookupQueueParameters.wayLookupQueueDepth
  def WayLookupQueueIdxWidth = log2Ceil(WayLookupQueueDepth)
}