// SPDX-License-Identifier: GPL-3.0-or-later
#include "controller/stop_signals.hpp"

#include <array>
#include <csignal>
#include <cstddef>
#include <span>

namespace loadforge::controller {
namespace {

/// How many bytes one look takes at most; more are taken by the next.
constexpr std::size_t kLookBytes = 16;

}  // namespace

std::string_view signal_name(int signal) noexcept {
  return signal == SIGINT ? "SIGINT" : "SIGTERM";
}

core::Result<core::Ok, platform::SyscallError> StopSignals::install() {
  auto made = syscalls_->create_pipe();
  if (!made.has_value()) {
    return made.error();
  }
  read_fd_ = made.value().read_fd;
  write_fd_ = made.value().write_fd;
  for (const int signal : {SIGINT, SIGTERM}) {
    if (auto diverted = syscalls_->divert_signal(signal, write_fd_); !diverted.has_value()) {
      release();
      return diverted.error();
    }
  }
  return core::Ok{};
}

core::Result<std::size_t, platform::SyscallError> StopSignals::absorb() {
  auto ready = syscalls_->poll_readable({read_fd_}, 0);
  if (!ready.has_value()) {
    return ready.error();
  }
  if (!ready.value().front().readable) {
    return std::size_t{0};
  }
  std::array<char, kLookBytes> bytes{};
  auto taken = syscalls_->read(read_fd_, bytes.data(), bytes.size());
  if (!taken.has_value()) {
    return taken.error();
  }
  for (const char byte : std::span<const char>(bytes).first(taken.value())) {
    received_.push_back(static_cast<unsigned char>(byte));
  }
  return taken.value();
}

std::optional<int> StopSignals::first() const noexcept {
  if (received_.empty()) {
    return std::nullopt;
  }
  return received_.front();
}

std::optional<int> StopSignals::first_after_the_run(std::size_t already) {
  if (read_fd_ >= 0) {
    const auto looked = absorb();
    if (looked.has_value() && looked.value() > 0) {
      release();
    }
  }
  if (received_.size() <= already) {
    return std::nullopt;
  }
  return received_[already];
}

void StopSignals::release() noexcept {
  if (read_fd_ < 0) {
    return;
  }
  // Both signals first, so that no handler runs once the descriptors are closed.
  // Whatever the calls answer, there is nothing more to do about it here.
  (void)syscalls_->default_signal(SIGINT);
  (void)syscalls_->default_signal(SIGTERM);
  (void)syscalls_->close(read_fd_);
  (void)syscalls_->close(write_fd_);
  read_fd_ = -1;
  write_fd_ = -1;
}

}  // namespace loadforge::controller
