#ifndef PS2_VU1_FAST_H
#define PS2_VU1_FAST_H

#include "runtime/ps2_vu1.h"

#include <cstdint>

// Sends the GIF packet that starts at the given VU1 data address (in qwords) to PATH1.
using Vu1KickFn = void (*)(void *ctx, uint32_t qwordAddress);

// Runs the microprogram at state.pc with every pipeline delay already resolved by tools/gen_vu1_fast.py.
// Returns true when the program ended (E bit). Returns false when it reached an address the translation does not
// cover: state.pc then names the next pair and the interpreter carries on from it.
using Vu1FastProgram = bool (*)(VU1State &state, uint8_t *vuData, void *ctx, Vu1KickFn kick, uint64_t &pairs);

Vu1FastProgram vu1FastLookup(uint64_t imageHash);

#endif
