package ansercore.frontend.ifu.wayLookupQueue

import chisel3._
import chisel3.util._


abstract class WayLookupQueueBundle extends Bundle with HasWayLookupQueueParameters
abstract class WayLookupQueueModule extends Module with HasWayLookupQueueParameters