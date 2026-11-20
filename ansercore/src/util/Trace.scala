/*
 * SPDX-FileCopyrightText: 2026 ECOS Team <ecos-all@ict.ac.cn>
 *
 * SPDX-License-Identifier: MulanPSL-2.0
 */

package utils

import chisel3._
import chisel3.experimental.SourceInfo

// One simulation file. Call it from the module that owns the wires.
// Bundle leaves are printed in definition order, so the format follows the fields.
//
// val log = Trace.file("out/icache.log")
// log(fetchFire, trace, "pc=%x set=%d\n")
object Trace {
  def file(path: String)(implicit sourceInfo: SourceInfo): Log = {
    require(path.nonEmpty, "trace file path is empty")
    new Log(SimLog.file(path))
  }

  def apply(path: String, en: Bool, data: Data, fmt: String)(implicit sourceInfo: SourceInfo): Unit = {
    val log = file(path)
    log(en, data, fmt)
  }

  final class Log private[Trace] (log: SimLog) {
    def apply(en: Bool, data: Data, fmt: String)(implicit sourceInfo: SourceInfo): Unit = {
      val args = leaves(data)
      when(en) {
        log.printf(Printable.pack(fmt, args: _*))
      }
    }

    def apply(en: Bool, fmt: String, data: Bits*)(implicit sourceInfo: SourceInfo): Unit = {
      when(en) {
        log.printf(Printable.pack(fmt, data: _*))
      }
    }
  }

  // Bundle fields are stored backwards. Reverse them so the format follows the source order.
  private def leaves(data: Data): Seq[Bits] = data match {
    case bits: Bits     => Seq(bits)
    case bundle: Bundle => bundle.getElements.reverse.flatMap(leaves)
    case agg: Aggregate => agg.getElements.flatMap(leaves)
    case other =>
      throw new IllegalArgumentException(s"trace cannot print ${other.getClass.getName}")
  }
}
