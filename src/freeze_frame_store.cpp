#include "freeze_frame_store.hpp"
#include "shared_frame_pool.hpp"
#include "video_slot_allocator.hpp"

#include <array>
#include <memory>
#include <mutex>

namespace {
struct FreezeSlot {
	std::shared_ptr<const FreezeFrameData> frame;
	bool active = false;
	int seenCounter = 0;
};

std::array<FreezeSlot, kFreezeFrameSlotCount> slots;
std::mutex frameMutex;
VideoSlotAllocator<kFreezeFrameSlotCount> slotIds;

const std::shared_ptr<shared_frame_pool::Pool<FreezeFrameData>>& freezePool() {
	static const auto pool = std::make_shared<shared_frame_pool::Pool<FreezeFrameData>>(4);
	return pool;
}

bool validSlotId(int slotId) {
	return slotId >= 1 && slotId <= kFreezeFrameSlotCount;
}
}

int freezeFrameAllocateSlot() {
	return slotIds.claim(0);
}

void freezeFrameReleaseSlot(int slotId) {
	if (!validSlotId(slotId)) {
		return;
	}
	std::shared_ptr<const FreezeFrameData> dropped;
	{
		std::lock_guard<std::mutex> lock(frameMutex);
		dropped = std::move(slots[static_cast<size_t>(slotId - 1)].frame);
		slots[static_cast<size_t>(slotId - 1)] = FreezeSlot {};
	}
	slotIds.release(slotId);
}

bool freezeFrameCaptureIfNew(int slotId, int captureCounter, const std::vector<unsigned char>& rgba, int width, int height) {
	if (!validSlotId(slotId) || captureCounter == 0 || rgba.empty() || width <= 0 || height <= 0) {
		return false;
	}
	{
		std::lock_guard<std::mutex> lock(frameMutex);
		if (captureCounter == slots[static_cast<size_t>(slotId - 1)].seenCounter) {
			return false;
		}
	}
	std::shared_ptr<FreezeFrameData> built = shared_frame_pool::Pool<FreezeFrameData>::acquire(freezePool());
	shared_frame_pool::copyVector(rgba, built->rgba);
	if (!built->rgbaF.empty()) std::vector<float>().swap(built->rgbaF);
	built->width = width;
	built->height = height;
	built->captureCounter = captureCounter;

	std::shared_ptr<const FreezeFrameData> displaced;
	{
		std::lock_guard<std::mutex> lock(frameMutex);
		FreezeSlot& slot = slots[static_cast<size_t>(slotId - 1)];
		if (captureCounter == slot.seenCounter) {
			return false;
		}
		slot.seenCounter = captureCounter;
		displaced = std::move(slot.frame);
		slot.frame = std::move(built);
		slot.active = true;
	}
	return true;
}

bool freezeFrameCaptureFloatIfNew(int slotId, int captureCounter, const std::vector<float>& rgbaF, int width, int height) {
	if (!validSlotId(slotId) || captureCounter == 0 || rgbaF.empty() || width <= 0 || height <= 0) {
		return false;
	}
	{
		std::lock_guard<std::mutex> lock(frameMutex);
		if (captureCounter == slots[static_cast<size_t>(slotId - 1)].seenCounter) {
			return false;
		}
	}
	std::shared_ptr<FreezeFrameData> built = shared_frame_pool::Pool<FreezeFrameData>::acquire(freezePool());
	if (!built->rgba.empty()) std::vector<unsigned char>().swap(built->rgba);
	shared_frame_pool::copyVector(rgbaF, built->rgbaF);
	built->width = width;
	built->height = height;
	built->captureCounter = captureCounter;

	std::shared_ptr<const FreezeFrameData> displaced;
	{
		std::lock_guard<std::mutex> lock(frameMutex);
		FreezeSlot& slot = slots[static_cast<size_t>(slotId - 1)];
		if (captureCounter == slot.seenCounter) {
			return false;
		}
		slot.seenCounter = captureCounter;
		displaced = std::move(slot.frame);
		slot.frame = std::move(built);
		slot.active = true;
	}
	return true;
}

bool freezeFrameWouldCapture(int slotId, int captureCounter) {
	if (!validSlotId(slotId) || captureCounter == 0) {
		return false;
	}
	std::lock_guard<std::mutex> lock(frameMutex);
	return captureCounter != slots[static_cast<size_t>(slotId - 1)].seenCounter;
}

void freezeFrameClear(int slotId, int captureCounter) {
	if (!validSlotId(slotId)) {
		return;
	}
	std::shared_ptr<const FreezeFrameData> dropped;
	{
		std::lock_guard<std::mutex> lock(frameMutex);
		FreezeSlot& slot = slots[static_cast<size_t>(slotId - 1)];
		slot.active = false;
		dropped = std::move(slot.frame);
		slot.seenCounter = captureCounter;
	}
}

std::shared_ptr<const FreezeFrameData> freezeFrameReadShared(int slotId) {
	if (!validSlotId(slotId)) {
		return nullptr;
	}
	std::lock_guard<std::mutex> lock(frameMutex);
	const FreezeSlot& slot = slots[static_cast<size_t>(slotId - 1)];
	if (!slot.active || !slot.frame) {
		return nullptr;
	}
	if (slot.frame->rgba.empty() && slot.frame->rgbaF.empty()) {
		return nullptr;
	}
	return slot.frame;
}

bool freezeFrameRead(int slotId, FreezeFrameData& frame) {
	std::shared_ptr<const FreezeFrameData> held = freezeFrameReadShared(slotId);
	if (!held) {
		return false;
	}
	frame = *held;
	return !frame.rgba.empty() || !frame.rgbaF.empty();
}
