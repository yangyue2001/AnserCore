// SPDX-FileCopyrightText: 2026 ECOS Team <ecos-all@ict.ac.cn>
// SPDX-License-Identifier: MulanPSL-2.0
#pragma once

#include <cstdint>
#include <deque>

class SoftUart {
 public:
  // Eight byte-wide 16550 registers, at offsets relative to the UART base.
  bool read(uint64_t offset, unsigned bytes, uint64_t& data);
  bool write(uint64_t offset, unsigned bytes, uint64_t data);
  void update();
  bool irqPending() const;

 private:
  enum Register : unsigned {
    kData,
    kIer,
    kIirFcr,
    kLcr,
    kMcr,
    kLsr,
    kMsr,
    kScratch
  };
  enum Enable : unsigned {
    kRxEnable = 1,
    kTxEnable = 2,
    kLineEnable = 4,
    kModemEnable = 8
  };
  enum Cause : uint8_t {
    kModem = 0,
    kNone = 1,
    kTxEmpty = 2,
    kRxReady = 4,
    kLineStatus = 6,
    kRxTimeout = 12
  };

  static constexpr uint8_t kDlab = 0x80;
  static constexpr uint8_t kLoopback = 0x10;
  static constexpr uint8_t kFifoEnable = 1;
  static constexpr uint8_t kClearRx = 2;
  static constexpr uint8_t kClearTx = 4;
  static constexpr uint8_t kTriggerMask = 0xc0;
  static constexpr uint8_t kTxReady = 0x60;  // THRE and TEMT: writes transmit immediately.
  static constexpr uint8_t kModemDelta = 0x0f;
  static constexpr unsigned kFifoDepth = 16;

  uint8_t interruptId() const;
  void receive(uint8_t byte);

  std::deque<uint8_t> rx_;
  uint8_t ier_ = 0;
  uint8_t fcr_ = 0;
  uint8_t lcr_ = 0;
  uint8_t mcr_ = 0;
  uint8_t msr_ = 0xb0;  // CTS, DSR and DCD asserted.
  uint8_t scratch_ = 0;
  uint8_t dll_ = 1;
  uint8_t dlm_ = 0;
  bool txEmptyPending_ = false;
  bool overrun_ = false;
  bool rxIdle_ = false;
  bool inputClosed_ = false;
};
