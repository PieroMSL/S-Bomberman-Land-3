#ifndef PS2_PRESENT_SYNC_H
#define PS2_PRESENT_SYNC_H

#include <functional>

// The host presentation thread runs beside the VU worker and the GS command thread. A scanout taken while one of
// them is halfway through a frame can split a texture upload that spans several GIF packets, which left texture data
// in the frame buffer. latchAtFrameBoundary() runs `latch` with the worker parked between two jobs and the GS queue
// empty; the worker continues as soon as the latch owns the GS (presentLatchOwnsGs()) or returns.
void latchAtFrameBoundary(const std::function<void()> &latch);

// Called by the GS backend once it holds its lock for a scanout.
void presentLatchOwnsGs();

// Set by PS2Memory: queues a job on the VU worker. Returns false when there is no worker.
extern std::function<bool(std::function<void()>)> g_queueVuWorkerJob;

// VIF1 DMA completion. The game draws a frame by kicking channel 1 and sleeping on a semaphore that its
// DMAC handler signals; the game logic runs meanwhile. With the VU worker the interrupt must therefore
// arrive when the worker has consumed the chain, not at the kick: otherwise the drawing thread (higher
// priority) wakes at once and blocks the EE polling CSR.FINISH for the whole VU1 frame.
// PATH1 stalls the VIF1 DMA until the GS takes the data, so with the GS command thread the interrupt also
// goes behind the GS packets queued by the chain.
// Set by the runtime; called on the worker or the GS command thread. BL3_VIF1_IRQ_AT_KICK=1 restores the old timing.
extern std::function<void()> g_onVif1DmaConsumed;
// Set by the GS backend while its command thread runs: calls g_onVif1DmaConsumed after the queued packets.
extern void (*g_gsRaiseVif1AfterQueue)();
// True (once) when the last VIF1 kick on this thread left its interrupt to the worker.
bool takeDeferredVif1Interrupt();

#endif
