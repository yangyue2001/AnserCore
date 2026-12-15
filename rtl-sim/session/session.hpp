// SPDX-FileCopyrightText: 2026 ECOS Team <ecos-all@ict.ac.cn>
//
// SPDX-License-Identifier: MulanPSL-2.0

#ifndef SIM_SESSION_SESSION_H
#define SIM_SESSION_SESSION_H

#include <cstdint>
#include <memory>
#include <vector>

#ifdef EMU_SOFT_BACKEND
#include "model/backend/backend.hpp"
#endif
#include "model/device/devices.hpp"
#include "platform/platform.hpp"
#include "service/service.hpp"

enum class SessionState {
  kRunning,
  kNormal,
  kError,
};

class Session {
 public:
  explicit Session(int argc, char** argv);
  ~Session();

  static Session& current();
#ifdef EMU_SOFT_BACKEND
  SoftBackend& backend() { return backend_; }
#endif
  friend Devices& devices();

  void run();
  void finish();
  SessionState state() const { return state_; }

  friend void session_fail();
  friend void session_progress();

 private:
  SessionState state_;
  // Memory must exist before difftest copies the loaded image into the ref.
  std::vector<std::unique_ptr<SimService>> services_;
  Devices devices_;
#ifdef EMU_SOFT_BACKEND
  SoftBackend backend_;
#endif
  std::unique_ptr<Platform> platform_;
  uint32_t commit_timeout_;
  uint64_t idle_;
};

class OptionSet;
void register_session_options(OptionSet& options);
void session_fail();
void session_progress();

#endif
