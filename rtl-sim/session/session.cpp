// SPDX-FileCopyrightText: 2026 ECOS Team <ecos-all@ict.ac.cn>
//
// SPDX-License-Identifier: MulanPSL-2.0

#include "session/session.hpp"

#include <cassert>
#include <cinttypes>
#include <cstdio>

#include "session/options.hpp"

namespace {

Session* current_session = nullptr;
uint32_t commit_timeout = 0;

}  // namespace

void register_session_options(OptionSet& options) {
  options.add("commit-timeout", &commit_timeout,
              "cycles without a commit before failing; 0 disables");
}

Session::Session(int argc, char** argv)
    : state_(SessionState::kNormal),
      services_(create_services()),
      commit_timeout_(commit_timeout),
      idle_(0) {
  // Verilator may invoke DPI callbacks during reset in create_platform().
  assert(!current_session);
  current_session = this;
  try {
    platform_ = create_platform(argc, argv);
  } catch (...) {
    current_session = nullptr;
    throw;
  }
}

Session::~Session() {
  platform_.reset();
  current_session = nullptr;
}

Session& Session::current() {
  assert(current_session);
  return *current_session;
}

Devices& devices() { return Session::current().devices_; }

void session_fail() {
  if (current_session != nullptr) {
    current_session->state_ = SessionState::kError;
  }
}

void session_progress() {
  if (current_session != nullptr) {
    current_session->idle_ = 0;
  }
}

void Session::run() {
  state_ = SessionState::kRunning;
  while (!platform_->get_finsh() && state_ == SessionState::kRunning) {
    if (commit_timeout_ != 0) {
      idle_ += 1;
    }
    platform_->tick();
    for (const std::unique_ptr<SimService>& service : services_) {
      if (!service->on_posedge()) {
        state_ = SessionState::kError;
        break;
      }
    }
    if (commit_timeout_ != 0 && idle_ >= commit_timeout_) {
      std::fprintf(stderr, "no commit for %" PRIu64 " cycles\n", idle_);
      state_ = SessionState::kError;
    }
  }
  if (platform_->get_error()) {
    state_ = SessionState::kError;
  } else if (state_ == SessionState::kRunning) {
    state_ = SessionState::kNormal;
  }
}

void Session::finish() {
  platform_->finish();
  bool error = state_ == SessionState::kError;
  for (const std::unique_ptr<SimService>& service : services_) {
    service->finish(error);
  }
  switch (state_) {
    case SessionState::kError:
      break;
    case SessionState::kNormal:
      break;
    case SessionState::kRunning:
      break;
  }
}
