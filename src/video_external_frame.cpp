#include "video_external_frame.hpp"
#include "shared_frame_pool.hpp"
#include "video_slot_allocator.hpp"

#include <array>
#include <cmath>
#include <cstddef>
#include <memory>
#include <mutex>

namespace {
std::array<std::shared_ptr<const ExternalVideoFrame>, kExternalFrameCount> frames;
std::array<bool, kExternalFrameCount> active {};
std::mutex frameMutex;
VideoSlotAllocator<kExternalFrameCount> frameIds;

const std::shared_ptr<shared_frame_pool::Pool<ExternalVideoFrame>>& externalPool() {
	static const auto pool = std::make_shared<shared_frame_pool::Pool<ExternalVideoFrame>>(4);
	return pool;
}

bool validFrameId(int frameId) {
	return frameId >= 1 && frameId <= kExternalFrameCount;
}
}

int videoExternalFrameAllocate() {
	return frameIds.claim(0);
}

void videoExternalFrameRelease(int frameId) {
	if (!validFrameId(frameId)) {
		return;
	}
	videoExternalFrameClear(frameId);
	frameIds.release(frameId);
}

void videoExternalFramePublish(int frameId, const unsigned char* rgba, int width, int height, double timestampSeconds) {
	videoExternalFramePublish(frameId, rgba, width, height, timestampSeconds, false, 1.f);
}

void videoExternalFramePublish(int frameId, const unsigned char* rgba, int width, int height, double timestampSeconds,
							   bool preserveAspect, float pixelAspect) {
	if (!validFrameId(frameId) || !rgba || width <= 0 || height <= 0) {
		return;
	}

	const size_t byteCount = static_cast<size_t>(width) * static_cast<size_t>(height) * 4u;
	std::shared_ptr<ExternalVideoFrame> built = shared_frame_pool::Pool<ExternalVideoFrame>::acquire(externalPool());
	shared_frame_pool::copyFromRaw(rgba, byteCount, built->rgba);
	built->width = width;
	built->height = height;
	built->timestampSeconds = timestampSeconds;
	built->preserveAspect = preserveAspect;
	built->pixelAspect = std::isfinite(pixelAspect) && pixelAspect > 0.f ? pixelAspect : 1.f;

	std::shared_ptr<const ExternalVideoFrame> displaced;
	{
		std::lock_guard<std::mutex> lock(frameMutex);
		displaced = std::move(frames[static_cast<size_t>(frameId - 1)]);
		frames[static_cast<size_t>(frameId - 1)] = std::move(built);
		active[static_cast<size_t>(frameId - 1)] = true;
	}
}

std::shared_ptr<const ExternalVideoFrame> videoExternalFrameReadShared(int frameId) {
	if (!validFrameId(frameId)) {
		return nullptr;
	}

	std::lock_guard<std::mutex> lock(frameMutex);
	const size_t idx = static_cast<size_t>(frameId - 1);
	if (!active[idx] || !frames[idx]) {
		return nullptr;
	}
	const auto& frame = frames[idx];
	if (frame->rgba.empty() || frame->width <= 0 || frame->height <= 0) {
		return nullptr;
	}
	return frame;
}

bool videoExternalFrameRead(int frameId, ExternalVideoFrame& frame) {
	std::shared_ptr<const ExternalVideoFrame> held = videoExternalFrameReadShared(frameId);
	if (!held) {
		return false;
	}
	frame = *held;
	return !frame.rgba.empty() && frame.width > 0 && frame.height > 0;
}

void videoExternalFrameClear(int frameId) {
	if (!validFrameId(frameId)) {
		return;
	}

	std::shared_ptr<const ExternalVideoFrame> dropped;
	{
		std::lock_guard<std::mutex> lock(frameMutex);
		active[static_cast<size_t>(frameId - 1)] = false;
		dropped = std::move(frames[static_cast<size_t>(frameId - 1)]);
	}
}

bool videoExternalFrameSize(int frameId, int& width, int& height) {
	if (!validFrameId(frameId)) {
		return false;
	}
	std::lock_guard<std::mutex> lock(frameMutex);
	const size_t idx = static_cast<size_t>(frameId - 1);
	if (!active[idx] || !frames[idx]) {
		return false;
	}
	const ExternalVideoFrame& frame = *frames[idx];
	if (frame.rgba.empty() || frame.width <= 0 || frame.height <= 0) {
		return false;
	}
	width = frame.width;
	height = frame.height;
	return true;
}
