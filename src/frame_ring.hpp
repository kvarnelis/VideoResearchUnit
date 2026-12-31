#pragma once

#include "signal_frame.hpp"

#include <cstddef>
#include <memory>
#include <vector>

// Render-side frame history shared by all renderers of a module. Each stored frame costs
// width x height x 4 bytes: 1440 x 1080 is about 6.2 MB, or 373 MB for 60 frames;
// a 4:3 Display at 960 x 720 costs about 2.8 MB per frame.
// Push, read and clear run on renderer (UI) threads under a mutex per slot.
// Allocate, release and setCapacity run off the audio thread. The try variant
// acquires an available slot without waiting or allocating.
constexpr int kFrameRingSlotCount = 64;
constexpr int kFrameRingMaxCapacity = 600;

struct FrameRingFrame {
	std::vector<unsigned char> rgba;
	// Optional float32 copy of the picture, in the same 0..255 units, four floats a pixel. Empty unless the frame
	// was pushed with frameRingPushFloat; only Feedback's "fade trails fully to black" mode writes or reads it.
	// It costs width x height x 16 bytes (4.7 MiB at 640 x 480, 23.7 MiB at 1440 x 1080) on top of rgba.
	std::vector<float> rgbaF;
	int width = 0;
	int height = 0;
	int frameCounter = 0;
	// A nonzero channel count tags a planar, signed entry. Only Frame Delay writes these.
	SignalFrame signal;
};

// Full precision stores a Frame Delay's pictures as float32, 16 bytes a pixel. A module's ring holds `frames + 1`
// pictures, and the float store is used only while all of them together stay within this budget per module; above it
// the delay stores bytes (the float picture rounded half up). 256 MiB is ten 1440 x 1080 pictures (frames up to 9) or
// every one of 31 pictures at 640 x 480 (152 MiB); a 30 frame delay at 1440 x 1080 would need 747 MB, so it stores bytes.
constexpr size_t kFrameDelayFloatBudgetBytes = static_cast<size_t>(256) * 1024u * 1024u;
inline bool frameDelayFloatStoreFits(int frames, int width, int height) {
	if (frames < 1 || width < 1 || height < 1) return true;
	return static_cast<size_t>(width) <= kFrameDelayFloatBudgetBytes / 16u
		/ static_cast<size_t>(height) / (static_cast<size_t>(frames) + 1u);
}
// True when the latest stored picture was rounded to fit the delay budget.
bool frameRingByteFallback(int slotId);
enum class FrameRingFallback { None, Picture, Signal };
FrameRingFallback frameRingFallback(int slotId);
size_t frameRingSignalBytes(int slotId);

// Returns an opaque positive handle, or 0 when all slots are in use. A released handle
// cannot read or modify a subsequent owner, even if the storage is reused.
int frameRingAllocateSlot();
int frameRingTryAllocateSlot();
void frameRingReleaseSlot(int slotId);
// Clamps capacity to 1..600; shrinking retains the newest frames that fit.
void frameRingSetCapacity(int slotId, int frames);
// Accepts only counters newer than the last store, including across wrap. Reuses entry storage.
bool frameRingPush(int slotId, int frameCounter, const std::vector<unsigned char>& rgba, int width, int height);
// As frameRingPush, and the entry also keeps rgbaF (width x height x 4 floats, 0..255). frameRingPush on an entry
// publishes a byte-only frame; older storage may still be held by readers or the frame pool.
bool frameRingPushFloat(int slotId, int frameCounter, const std::vector<unsigned char>& rgba, const std::vector<float>& rgbaF, int width, int height);
// Same as frameRingPushFloat, swapping `rgbaF` into the ring entry to avoid copying the float plane.
bool frameRingPushFloatSwap(int slotId, int frameCounter, const std::vector<unsigned char>& rgba, std::vector<float>& rgbaF, int width, int height);
// A float-only entry: rgbaF (width x height x 4 floats, 0..255) with an empty byte plane, so the entry costs
// width x height x 16 bytes, not x 20. Full precision uses it for Frame Delay; a reader that wants bytes rounds the
// floats half up. Same first-writer-wins rule as frameRingPush.
bool frameRingPushFloatOnly(int slotId, int frameCounter, const std::vector<float>& rgbaF, int width, int height);
bool frameRingIsStored(int slotId, int frameCounter);
// Age 0 is newest. Copies into out under the slot mutex.
bool frameRingRead(int slotId, int age, FrameRingFrame& out);
// Zero-copy shared read of age 0..count-1. Returns null when unavailable.
std::shared_ptr<const FrameRingFrame> frameRingReadShared(int slotId, int age);
int frameRingCount(int slotId);
// The newest stored picture that is at least minAge ticks older than frameCounter, copied under the slot mutex.
// Age is frameCounter minus the stored counter, taken modulo the counter's wrap (2^30), so it survives the wrap;
// a stored counter that would be in the future (age beyond half the wrap) is ignored. False when none qualifies.
bool frameRingReadAtLeastAge(int slotId, int frameCounter, int minAge, FrameRingFrame& out);
// Hold the last served picture if the requested age would move the delay output backward.
bool frameRingReadDelayed(int slotId, int frameCounter, int minAge, FrameRingFrame& out);
std::shared_ptr<const FrameRingFrame> frameRingReadDelayedShared(int slotId, int frameCounter, int minAge);
// Frame Delay updates reset epoch, capacity and output atomically with respect to other readers.
std::shared_ptr<const FrameRingFrame> frameRingReadDelayTick(int slotId, int clearCounter, int frameCounter, int frames);
// Skip a superseded job or one whose tick already has a picture of at least this area.
bool frameRingDelayNeedsPicture(int slotId, int clearCounter, int frameCounter, int width, int height);
// Tries to store floats. Returns true only if the caller should round and retry with bytes.
bool frameRingDelayNeedsBytes(int slotId, int clearCounter, int frameCounter, int frames,
	const std::vector<float>& rgbaF, int width, int height);
void frameRingPushDelayBytes(int slotId, int clearCounter, int frameCounter,
	const std::vector<unsigned char>& rgba, int width, int height, bool fallback);
// Returns true only if the caller should clip the signal and retry with bytes.
bool frameRingPushDelaySignal(int slotId, int clearCounter, int frameCounter, int frames,
	SignalView signal, int width, int height);
void frameRingPushDelayClippedSignal(int slotId, int clearCounter, int frameCounter,
	const std::vector<unsigned char>& rgba, int width, int height);
// Each newer clear counter is handled once; a new push can follow the clear immediately.
void frameRingClear(int slotId, int clearCounter);
