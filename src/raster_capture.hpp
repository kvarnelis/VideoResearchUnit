#pragma once

#include "signal_ring.hpp"

// Raster alone needs this much history. Capture banks are created on demand
// when modules are constructed and retained for render calls already in flight.
constexpr int kRasterCaptureCapacity = 1 << 16;
constexpr int kRasterMaxBatch = kRasterCaptureCapacity / 2;

int rasterCaptureAllocate();
int rasterCaptureTryAllocate();
void rasterCaptureRelease(int slotId);
void rasterCaptureInvalidate(int slotId);
uint64_t rasterCaptureStart(int slotId, float rate);
void rasterCapturePush(int slotId, const float* values, int64_t frame);
bool rasterCaptureReadField(int slotId, uint64_t captureId, int lines, SignalWindow& out);
bool rasterCaptureReadSince(int slotId, uint64_t captureId, int64_t afterFrame, SignalWindow& out);
