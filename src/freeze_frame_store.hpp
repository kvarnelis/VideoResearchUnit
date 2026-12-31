#pragma once
#include <cstdint>
#include <memory>
#include <vector>

constexpr int kFreezeFrameSlotCount = 64;

struct FreezeFrameData {
	std::vector<unsigned char> rgba;
	// Full-precision captures keep floats in 0..255 units (16 bytes per pixel).
	std::vector<float> rgbaF;
	int width = 0;
	int height = 0;
	uint64_t generation = 0;
	uint64_t captureCounter = 0;
};

// Claims a slot without blocking. Returns 0 when all slots are occupied.
int freezeFrameAllocateSlot(uint64_t& generation);
void freezeFrameReleaseSlot(int slotId);
// Invalidates every request from this generation without waiting for renderers.
uint64_t freezeFrameInvalidate(int slotId, uint64_t generation);

bool freezeFrameCaptureIfNew(int slotId, uint64_t generation, uint64_t captureCounter,
	const std::vector<unsigned char>& rgba, int width, int height);
bool freezeFrameCaptureFloatIfNew(int slotId, uint64_t generation, uint64_t captureCounter,
	const std::vector<float>& rgbaF, int width, int height);
std::shared_ptr<const FreezeFrameData> freezeFrameReadShared(int slotId, uint64_t generation);
// Convenience for store diagnostics. Renderers read by the generation in their graph snapshot.
bool freezeFrameRead(int slotId, FreezeFrameData& frame);
