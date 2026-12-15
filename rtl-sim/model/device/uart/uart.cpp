// SPDX-FileCopyrightText: 2026 ECOS Team <ecos-all@ict.ac.cn>
// SPDX-License-Identifier: MulanPSL-2.0
#include "uart.hpp"

#include <poll.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>

uint8_t SoftUart::interruptId() const {
  constexpr unsigned triggers[] = {1, 4, 8, 14};
  if ((ier_ & kLineEnable) && overrun_) return kLineStatus;
  if ((ier_ & kRxEnable) && !rx_.empty()) {
    if (rx_.size() >= triggers[fcr_ >> 6]) return kRxReady;
    if (rxIdle_) return kRxTimeout;
  }
  if ((ier_ & kTxEnable) && txEmptyPending_) return kTxEmpty;
  if ((ier_ & kModemEnable) && (msr_ & kModemDelta)) return kModem;
  return kNone;
}

bool SoftUart::irqPending() const { return interruptId() != kNone; }

void SoftUart::receive(uint8_t byte) {
  const unsigned capacity = (fcr_ & kFifoEnable) ? kFifoDepth : 1;
  if (rx_.size() < capacity) {
    rx_.push_back(byte);
  } else {
    overrun_ = true;
    if (!(fcr_ & kFifoEnable)) rx_.front() = byte;
  }
  rxIdle_ = false;
}

void SoftUart::update() {
  // One idle poll makes a short FIFO tail visible without a baud-rate clock.
  rxIdle_ = !rx_.empty();
  const unsigned capacity = (fcr_ & kFifoEnable) ? kFifoDepth : 1;
  if (inputClosed_ || (mcr_ & kLoopback) || rx_.size() == capacity) return;

  pollfd input{STDIN_FILENO, POLLIN, 0};
  if (::poll(&input, 1, 0) <= 0) return;
  if (input.revents & (POLLIN | POLLHUP)) {
    uint8_t buffer[kFifoDepth];
    const ssize_t count = ::read(STDIN_FILENO, buffer, capacity - rx_.size());
    if (count > 0) {
      for (ssize_t i = 0; i < count; ++i) receive(buffer[i]);
    } else if (count == 0 ||
               (errno != EINTR && errno != EAGAIN && errno != EWOULDBLOCK)) {
      inputClosed_ = true;
    }
  } else if (input.revents & (POLLERR | POLLNVAL)) {
    inputClosed_ = true;
  }
}

bool SoftUart::read(uint64_t offset, unsigned bytes, uint64_t& data) {
  if (bytes != 1) return false;
  switch (offset) {
    case kData:
      if (lcr_ & kDlab) {
        data = dll_;
      } else if (!rx_.empty()) {
        data = rx_.front();
        rx_.pop_front();
        rxIdle_ = false;
      } else {
        data = 0;
      }
      break;
    case kIer:
      data = (lcr_ & kDlab) ? dlm_ : ier_;
      break;
    case kIirFcr: {
      const uint8_t cause = interruptId();
      data = cause | ((fcr_ & kFifoEnable) ? 0xc0 : 0);
      if (cause == kTxEmpty) txEmptyPending_ = false;
      break;
    }
    case kLcr:
      data = lcr_;
      break;
    case kMcr:
      data = mcr_;
      break;
    case kLsr:
      data = kTxReady | (!rx_.empty() ? 1 : 0) | (overrun_ ? 2 : 0);
      overrun_ = false;
      break;
    case kMsr:
      data = msr_;
      msr_ &= ~kModemDelta;
      break;
    case kScratch:
      data = scratch_;
      break;
    default:
      return false;
  }
  return true;
}

bool SoftUart::write(uint64_t offset, unsigned bytes, uint64_t data) {
  if (bytes != 1) return false;
  const uint8_t value = static_cast<uint8_t>(data);
  switch (offset) {
    case kData:
      if (lcr_ & kDlab) {
        dll_ = value;
      } else {
        if (mcr_ & kLoopback) {
          receive(value);
        } else {
          std::fputc(value, stdout);
          std::fflush(stdout);
        }
        txEmptyPending_ = true;
      }
      break;
    case kIer:
      if (lcr_ & kDlab) {
        dlm_ = value;
      } else {
        if ((ier_ ^ value) & kTxEnable)
          txEmptyPending_ = (value & kTxEnable) != 0;
        ier_ = value & (kRxEnable | kTxEnable | kLineEnable | kModemEnable);
      }
      break;
    case kIirFcr: {
      const bool toggle = (value ^ fcr_) & kFifoEnable;
      if (toggle || (value & kClearRx)) {
        rx_.clear();
        rxIdle_ = false;
      }
      if (toggle || (value & kClearTx)) txEmptyPending_ = true;
      fcr_ = (value & kFifoEnable) ? value & (kTriggerMask | kFifoEnable) : 0;
      break;
    }
    case kLcr:
      lcr_ = value;
      break;
    case kMcr: {
      mcr_ = value & 0x1f;
      // In loopback, RTS/DTR/OUT1/OUT2 drive CTS/DSR/RI/DCD.
      const uint8_t pins =
          (mcr_ & kLoopback)
              ? ((mcr_ & 2) << 3) | ((mcr_ & 1) << 5) | ((mcr_ & 12) << 4)
              : 0xb0;
      const uint8_t changed = (pins ^ msr_) >> 4;
      uint8_t delta = changed & 0x0b;
      if ((changed & 4) && !(pins & 0x40)) delta |= 4;  // trailing edge of RI
      msr_ = pins | (msr_ & kModemDelta) | delta;
      break;
    }
    case kLsr:
    case kMsr:
      break;
    case kScratch:
      scratch_ = value;
      break;
    default:
      return false;
  }
  return true;
}
