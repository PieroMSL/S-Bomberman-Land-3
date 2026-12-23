#pragma once

#include <cstdint>

// State of PS2Memory::advanceEeTimers shared with EeScheduler::accountCycles, which runs on every guest back-edge
// and resolves "the timers are not due yet" without a call. Private to the runtime library; EE thread only.
extern uint32_t *s_gifStatCell; // GIF_STAT in m_ioRegisters, null until the register exists
extern uint64_t s_eeTimerDebt;  // EE cycles not yet handed to the timers
inline constexpr uint64_t kEeTimerBatch = 256u;
inline constexpr uint32_t kGifStatFqcMask = 0x1F000000u;
