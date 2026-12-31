#pragma once

#include <cstdint>

struct SignalWindow;

// Three full-rate channels (X, Y and Z) and an external edge history. Allow
// two 100 ms windows at 384 kHz, with spare space for the writer during a read.
constexpr int kScopeMaxWindowSamples = 38400;
constexpr int kScopeCaptureCapacity = 1 << 17;

// Slots allocate their backing storage on the construction thread only.
// Capture ids are unique to module instances, including across slot reuse.
int scopeCaptureAllocate(uint64_t captureId);
int scopeCaptureTryAllocate(uint64_t captureId);
void scopeCaptureRelease(int slotId);
void scopeCapturePush(int slotId, float rate, const float* values, bool reset, bool triggerChanged, bool triggerEdge);
float scopeCaptureRate(int slotId, uint64_t captureId);
// A search can ask for up to count samples, but still requires minimum
// samples at the current rate. The default requires the full requested count.
bool scopeCaptureRead(int slotId, uint64_t captureId, float rate, int count, bool triggered, SignalWindow& out, int minimum = 0);
