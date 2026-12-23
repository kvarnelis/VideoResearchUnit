#include "frame_ring.hpp"
#include "shared_frame_pool.hpp"
#include "video_slot_allocator.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <memory>
#include <mutex>

namespace {
struct RingSlot {
	std::mutex mutex;
	std::vector<std::shared_ptr<const FrameRingFrame>> entries {1};
	int head = 0;
	int count = 0;
	int clearCounter = 0;
	bool served = false;  // frameRingReadDelayed has given a picture since the last clear
	std::atomic<bool> byteFallback {false};
};
std::array<RingSlot, kFrameRingSlotCount> slots;
VideoSlotAllocator<kFrameRingSlotCount> slotIds;

const std::shared_ptr<shared_frame_pool::Pool<FrameRingFrame>>& framePool() {
	static const auto pool = std::make_shared<shared_frame_pool::Pool<FrameRingFrame>>(4);
	return pool;
}

bool validSlotId(int id) {
	return id >= 1 && id <= kFrameRingSlotCount;
}
}

int frameRingAllocateSlot() {
	return slotIds.claim(0);
}

void frameRingReleaseSlot(int slotId) {
	if (!validSlotId(slotId)) return;
	{
		RingSlot& slot = slots[static_cast<size_t>(slotId - 1)];
		std::lock_guard<std::mutex> lock(slot.mutex);
		slot.entries = std::vector<std::shared_ptr<const FrameRingFrame>>(1);
		slot.head = slot.count = slot.clearCounter = 0;
		slot.served = false;
		slot.byteFallback.store(false, std::memory_order_relaxed);
	}
	slotIds.release(slotId);
}

void frameRingSetCapacity(int slotId, int frames) {
	if (!validSlotId(slotId)) return;
	RingSlot& slot = slots[static_cast<size_t>(slotId - 1)];
	std::lock_guard<std::mutex> lock(slot.mutex);
	frames = std::clamp(frames, 1, kFrameRingMaxCapacity);
	const int oldCapacity = static_cast<int>(slot.entries.size());
	if (frames == oldCapacity) return;
	const int keep = std::min(slot.count, frames);
	std::vector<std::shared_ptr<const FrameRingFrame>> entries(static_cast<size_t>(frames));
	// Move oldest to newest so the next push can continue at the next entry.
	for (int i = 0; i < keep; ++i) {
		const int index = (slot.head - (keep - 1 - i) + oldCapacity) % oldCapacity;
		entries[static_cast<size_t>(i)] = std::move(slot.entries[static_cast<size_t>(index)]);
	}
	slot.entries.swap(entries);
	slot.head = keep > 0 ? keep - 1 : 0;
	slot.count = keep;
}

namespace {
// `rgba` null: a float-only entry (rgbaF must be given); its byte plane is left empty.
// Copies/swaps into a pooled FrameRingFrame outside `slot.mutex` so concurrent readers never stall on memcpy.
bool pushEntry(int slotId, int frameCounter, const std::vector<unsigned char>* rgba, const std::vector<float>* rgbaF, std::vector<float>* swapF, int width, int height) {
	if (!validSlotId(slotId) || width <= 0 || height <= 0) return false;
	const size_t expected = static_cast<size_t>(width) * static_cast<size_t>(height) * 4u;
	const std::vector<float>* floatIn = swapF ? swapF : rgbaF;
	if (rgba ? rgba->size() != expected : (!floatIn || floatIn->size() != expected)) return false;
	if (rgba && floatIn && floatIn->size() != expected) return false;

	RingSlot& slot = slots[static_cast<size_t>(slotId - 1)];
	{
		std::lock_guard<std::mutex> lock(slot.mutex);
		if (slot.count && slot.entries[static_cast<size_t>(slot.head)] &&
				slot.entries[static_cast<size_t>(slot.head)]->frameCounter == frameCounter) {
			return false;
		}
	}

	std::shared_ptr<FrameRingFrame> built = shared_frame_pool::Pool<FrameRingFrame>::acquire(framePool());
	if (rgba) shared_frame_pool::copyVector(*rgba, built->rgba);
	else if (!built->rgba.empty()) std::vector<unsigned char>().swap(built->rgba);
	if (swapF) {
		built->rgbaF.swap(*swapF);
	}
	else if (rgbaF) {
		shared_frame_pool::copyVector(*rgbaF, built->rgbaF);
	}
	else if (!built->rgbaF.empty()) {
		std::vector<float>().swap(built->rgbaF);
	}
	built->width = width;
	built->height = height;
	built->frameCounter = frameCounter;

	std::shared_ptr<const FrameRingFrame> displaced;
	{
		std::lock_guard<std::mutex> lock(slot.mutex);
		if (slot.count && slot.entries[static_cast<size_t>(slot.head)] &&
				slot.entries[static_cast<size_t>(slot.head)]->frameCounter == frameCounter) {
			if (swapF) built->rgbaF.swap(*swapF);  // restore caller's vector on lost race
			return false;
		}
		const int capacity = static_cast<int>(slot.entries.size());
		if (slot.count) slot.head = (slot.head + 1) % capacity;
		displaced = std::move(slot.entries[static_cast<size_t>(slot.head)]);
		slot.entries[static_cast<size_t>(slot.head)] = std::move(built);
		slot.count = std::min(slot.count + 1, capacity);
	}
	// `displaced` releases back to the pool outside `slot.mutex`.
	return true;
}
}

bool frameRingPush(int slotId, int frameCounter, const std::vector<unsigned char>& rgba, int width, int height) {
	return pushEntry(slotId, frameCounter, &rgba, nullptr, nullptr, width, height);
}

bool frameRingPushFloatOnly(int slotId, int frameCounter, const std::vector<float>& rgbaF, int width, int height) {
	return pushEntry(slotId, frameCounter, nullptr, &rgbaF, nullptr, width, height);
}

bool frameRingPushFloat(int slotId, int frameCounter, const std::vector<unsigned char>& rgba, const std::vector<float>& rgbaF, int width, int height) {
	return pushEntry(slotId, frameCounter, &rgba, &rgbaF, nullptr, width, height);
}

bool frameRingPushFloatSwap(int slotId, int frameCounter, const std::vector<unsigned char>& rgba, std::vector<float>& rgbaF, int width, int height) {
	return pushEntry(slotId, frameCounter, &rgba, nullptr, &rgbaF, width, height);
}

void frameRingSetByteFallback(int slotId, bool fallback) {
	if (!validSlotId(slotId)) return;
	slots[static_cast<size_t>(slotId - 1)].byteFallback.store(fallback, std::memory_order_relaxed);
}

bool frameRingByteFallback(int slotId) {
	if (!validSlotId(slotId)) return false;
	return slots[static_cast<size_t>(slotId - 1)].byteFallback.load(std::memory_order_relaxed);
}

bool frameRingIsStored(int slotId, int frameCounter) {
	if (!validSlotId(slotId)) return false;
	RingSlot& slot = slots[static_cast<size_t>(slotId - 1)];
	std::lock_guard<std::mutex> lock(slot.mutex);
	return slot.count && slot.entries[static_cast<size_t>(slot.head)] &&
		slot.entries[static_cast<size_t>(slot.head)]->frameCounter == frameCounter;
}

std::shared_ptr<const FrameRingFrame> frameRingReadShared(int slotId, int age) {
	if (!validSlotId(slotId) || age < 0) return nullptr;
	RingSlot& slot = slots[static_cast<size_t>(slotId - 1)];
	std::lock_guard<std::mutex> lock(slot.mutex);
	if (age >= slot.count) return nullptr;
	const int capacity = static_cast<int>(slot.entries.size());
	return slot.entries[static_cast<size_t>((slot.head - age + capacity) % capacity)];
}

bool frameRingRead(int slotId, int age, FrameRingFrame& out) {
	std::shared_ptr<const FrameRingFrame> held = frameRingReadShared(slotId, age);
	if (!held) return false;
	out = *held;
	return true;
}

int frameRingCount(int slotId) {
	if (!validSlotId(slotId)) return 0;
	RingSlot& slot = slots[static_cast<size_t>(slotId - 1)];
	std::lock_guard<std::mutex> lock(slot.mutex);
	return slot.count;
}

bool frameRingReadAtLeastAge(int slotId, int frameCounter, int minAge, FrameRingFrame& out) {
	if (!validSlotId(slotId) || minAge < 0) return false;
	constexpr int wrap = 1 << 30;
	std::shared_ptr<const FrameRingFrame> held;
	{
		RingSlot& slot = slots[static_cast<size_t>(slotId - 1)];
		std::lock_guard<std::mutex> lock(slot.mutex);
		const int capacity = static_cast<int>(slot.entries.size());
		for (int age = 0; age < slot.count; ++age) {
			const auto& entry = slot.entries[static_cast<size_t>((slot.head - age + capacity) % capacity)];
			if (!entry) continue;
			const int ticks = ((frameCounter - entry->frameCounter) % wrap + wrap) % wrap;
			if (ticks >= wrap / 2) continue;
			if (ticks >= minAge) {
				held = entry;
				break;
			}
		}
	}
	if (!held) return false;
	out = *held;
	return true;
}

std::shared_ptr<const FrameRingFrame> frameRingReadDelayedShared(int slotId, int frameCounter, int minAge) {
	if (!validSlotId(slotId) || minAge < 0) return nullptr;
	constexpr int wrap = 1 << 30;
	RingSlot& slot = slots[static_cast<size_t>(slotId - 1)];
	std::lock_guard<std::mutex> lock(slot.mutex);
	const int capacity = static_cast<int>(slot.entries.size());
	std::shared_ptr<const FrameRingFrame> oldest;
	for (int age = 0; age < slot.count; ++age) {
		const auto& entry = slot.entries[static_cast<size_t>((slot.head - age + capacity) % capacity)];
		if (!entry) continue;
		const int ticks = ((frameCounter - entry->frameCounter) % wrap + wrap) % wrap;
		if (ticks >= wrap / 2) continue;
		if (ticks >= minAge) {
			slot.served = true;
			return entry;
		}
		oldest = entry;  // entries are visited newest first, so the last one seen is the oldest
	}
	if (slot.served && oldest) {
		return oldest;
	}
	return nullptr;
}

bool frameRingReadDelayed(int slotId, int frameCounter, int minAge, FrameRingFrame& out) {
	std::shared_ptr<const FrameRingFrame> held = frameRingReadDelayedShared(slotId, frameCounter, minAge);
	if (!held) return false;
	out = *held;
	return true;
}

void frameRingClear(int slotId, int clearCounter) {
	if (!validSlotId(slotId)) return;
	std::vector<std::shared_ptr<const FrameRingFrame>> dropped;
	{
		RingSlot& slot = slots[static_cast<size_t>(slotId - 1)];
		std::lock_guard<std::mutex> lock(slot.mutex);
		if (slot.clearCounter == clearCounter) return;
		dropped.swap(slot.entries);
		slot.entries.resize(dropped.size());
		slot.count = 0;
		slot.head = 0;
		slot.served = false;
		slot.clearCounter = clearCounter;
	}
}
