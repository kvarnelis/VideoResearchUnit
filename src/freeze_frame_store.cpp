#include "freeze_frame_store.hpp"
#include "shared_frame_pool.hpp"

#include <array>
#include <atomic>
#include <mutex>

namespace {
struct FreezeSlot {
	std::atomic<uint64_t> generation {0};
	std::shared_ptr<const FreezeFrameData> frame;
};

std::array<FreezeSlot, kFreezeFrameSlotCount> slots;
std::atomic<uint64_t> nextGeneration {1};
std::mutex frameMutex;

FreezeSlot* findSlot(int slotId) {
	return slotId >= 1 && slotId <= kFreezeFrameSlotCount ? &slots[slotId - 1] : nullptr;
}

uint64_t newGeneration() {
	// Zero denotes a free slot. A wrap can occur only after 2^64 events.
	uint64_t generation = nextGeneration.fetch_add(1, std::memory_order_relaxed);
	if (generation == 0) {
		generation = nextGeneration.fetch_add(1, std::memory_order_relaxed);
	}
	return generation;
}

const std::shared_ptr<shared_frame_pool::Pool<FreezeFrameData>>& freezePool() {
	static const auto pool = std::make_shared<shared_frame_pool::Pool<FreezeFrameData>>(4);
	return pool;
}

// Called with frameMutex held, before copying and again before publishing.
bool acceptsCapture(const FreezeSlot& slot, uint64_t generation, uint64_t counter) {
	return slot.generation.load(std::memory_order_acquire) == generation
		&& (!slot.frame || slot.frame->generation != generation || slot.frame->captureCounter < counter);
}

template <typename Pixel, typename OtherPixel>
bool capture(int slotId, uint64_t generation, uint64_t counter, const std::vector<Pixel>& pixels, int width, int height,
	std::vector<Pixel> FreezeFrameData::*plane, std::vector<OtherPixel> FreezeFrameData::*other) {
	FreezeSlot* slot = findSlot(slotId);
	if (!slot || generation == 0 || counter == 0 || pixels.empty() || width <= 0 || height <= 0) {
		return false;
	}
	{
		std::lock_guard<std::mutex> lock(frameMutex);
		if (!acceptsCapture(*slot, generation, counter)) {
			return false;
		}
	}

	auto built = shared_frame_pool::Pool<FreezeFrameData>::acquire(freezePool());
	shared_frame_pool::copyVector(pixels, built.get()->*plane);
	auto& unused = built.get()->*other;
	if (!unused.empty()) {
		std::vector<OtherPixel>().swap(unused);
	}
	built->width = width;
	built->height = height;
	built->generation = generation;
	built->captureCounter = counter;

	std::shared_ptr<const FreezeFrameData> displaced;
	{
		std::lock_guard<std::mutex> lock(frameMutex);
		if (!acceptsCapture(*slot, generation, counter)) {
			return false;
		}
		displaced = std::move(slot->frame);
		slot->frame = std::move(built);
	}
	return true;
}
}

int freezeFrameAllocateSlot(uint64_t& generation) {
	const uint64_t candidate = newGeneration();
	for (int i = 0; i < kFreezeFrameSlotCount; ++i) {
		uint64_t free = 0;
		if (slots[i].generation.compare_exchange_strong(free, candidate, std::memory_order_acq_rel)) {
			generation = candidate;
			return i + 1;
		}
	}
	generation = 0;
	return 0;
}

void freezeFrameReleaseSlot(int slotId) {
	if (FreezeSlot* slot = findSlot(slotId)) {
		std::shared_ptr<const FreezeFrameData> dropped;
		{
			std::lock_guard<std::mutex> lock(frameMutex);
			dropped = std::move(slot->frame);
			slot->generation.store(0, std::memory_order_release);
		}
	}
}

uint64_t freezeFrameInvalidate(int slotId, uint64_t generation) {
	FreezeSlot* slot = findSlot(slotId);
	if (!slot || generation == 0) {
		return 0;
	}
	const uint64_t next = newGeneration();
	return slot->generation.compare_exchange_strong(generation, next, std::memory_order_acq_rel) ? next : 0;
}

bool freezeFrameCaptureIfNew(int slotId, uint64_t generation, uint64_t counter, const std::vector<unsigned char>& rgba, int width, int height) {
	return capture(slotId, generation, counter, rgba, width, height, &FreezeFrameData::rgba, &FreezeFrameData::rgbaF);
}

bool freezeFrameCaptureFloatIfNew(int slotId, uint64_t generation, uint64_t counter, const std::vector<float>& rgbaF, int width, int height) {
	return capture(slotId, generation, counter, rgbaF, width, height, &FreezeFrameData::rgbaF, &FreezeFrameData::rgba);
}

std::shared_ptr<const FreezeFrameData> freezeFrameReadShared(int slotId, uint64_t generation) {
	FreezeSlot* slot = findSlot(slotId);
	if (!slot || generation == 0) {
		return nullptr;
	}
	std::shared_ptr<const FreezeFrameData> dropped;
	{
		std::lock_guard<std::mutex> lock(frameMutex);
		if (slot->generation.load(std::memory_order_acquire) != generation) {
			return nullptr;
		}
		if (slot->frame && slot->frame->generation == generation) {
			return slot->frame;
		}
		dropped = std::move(slot->frame);
	}
	return nullptr;
}

bool freezeFrameRead(int slotId, FreezeFrameData& frame) {
	FreezeSlot* slot = findSlot(slotId);
	const auto held = slot ? freezeFrameReadShared(slotId, slot->generation.load(std::memory_order_acquire)) : nullptr;
	if (!held) {
		return false;
	}
	frame = *held;
	return true;
}
