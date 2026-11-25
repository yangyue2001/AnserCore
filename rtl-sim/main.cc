/*
 * SPDX-FileCopyrightText: 2026 ECOS Team <ecos-all@ict.ac.cn>
 *
 * SPDX-License-Identifier: MulanPSL-2.0
 */

#include "dpi-c/dpi.h"
#include "session/options.h"
#include "session/session.h"

#include <atomic>
#include <csignal>

namespace {

std::atomic<unsigned int> interrupt_count{0};
static_assert(std::atomic<unsigned int>::is_always_lock_free);

void handle_sigint(int) {
  interrupt_count.fetch_add(1, std::memory_order_relaxed);
}

}  // namespace

int main(int argc, char** argv) {
  OptionSet options;
  register_platform_options(options);
  register_service_options(options);
  register_dpi_options(options);
  register_session_options(options);

  ParseStatus parsed = options.parse(argc, argv);
  if (parsed == ParseStatus::Help) {
    options.print(argv[0]);
    return 0;
  }
  if (parsed == ParseStatus::Error) {
    return 1;
  }

  if (std::signal(SIGINT, handle_sigint) == SIG_ERR) {
    std::perror("install SIGINT handler");
    return 1;
  }

  Session session(argc, argv);
  session.run(interrupt_count);
  session.finish();
  return session.state() != SessionState::kNormal;
}
