#include "interrupt_state.h"

namespace aegis {

volatile std::sig_atomic_t interruptRequested = 0;

} // namespace aegis
