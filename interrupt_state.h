#pragma once

#include <csignal>

namespace aegis {

extern volatile std::sig_atomic_t interruptRequested;

} // namespace aegis
