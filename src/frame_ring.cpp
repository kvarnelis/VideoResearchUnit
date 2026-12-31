#include "frame_ring.hpp"
#include "shared_frame_pool.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <mutex>

namespace {
struct RingSlot {
	std::mutex mutex;
	std::vector<std::shared_ptr<const FrameRingFrame>> entries {1};
	int head = 0;
	int count = 0;
	int clearCounter = 0;
	std::shared_ptr<const FrameRingFrame> served;
	int latestRead = -1;
	FrameRingFallback fallback = FrameRingFallback::None;
	int handle = 0;
	bool active = false;
};
std::array<RingSlot, kFrameRingSlotCount> slots;

const std::shared_ptr<shared_frame_pool::Pool<FrameRingFrame>>& framePool() {
	static const auto pool = std::make_shared<shared_frame_pool::Pool<FrameRingFrame>>(4);
	return pool;
}

const std::shared_ptr<shared_frame_pool::Pool<FrameRingFrame>>& signalPool() {
	static const auto pool = std::make_shared<shared_frame_pool::Pool<FrameRingFrame>>(2);
	return pool;
}

// In a positive handle minus one, the low bits identify the physical slot.
// The rest distinguish successive owners.
RingSlot& slotFor(int id) {
	return slots[static_cast<size_t>((id - 1) % kFrameRingSlotCount)];
}

constexpr int counterWrap = 1 << 30;

int ticksSince(int now, int then) {
	return static_cast<int>((static_cast<uint32_t>(now) - static_cast<uint32_t>(then)) & (counterWrap - 1));
}

bool newer(int now, int then) {
	const int age = ticksSince(now, then);
	return age > 0 && age < counterWrap / 2;
}

bool ownsSlot(const RingSlot& slot, int id) {
	return slot.active && slot.handle == id;
}

// Returns the entry to write, or -1 for a superseded or duplicate writer.
// Only Frame Delay supplies a nonzero area. Feedback can read its current tick.
int writeIndex(const RingSlot& slot, int id, int tick, size_t delayArea) {
	if (!ownsSlot(slot, id)) return -1;
	if (!slot.count) return slot.head;
	const auto& latest = *slot.entries[static_cast<size_t>(slot.head)];
	if (newer(tick, latest.frameCounter)) {
		return (slot.head + 1) % static_cast<int>(slot.entries.size());
	}
	const size_t latestArea = static_cast<size_t>(latest.width) * latest.height;
	return tick == latest.frameCounter && delayArea > latestArea ? slot.head : -1;
}
}

namespace {
int allocateSlot(bool tryOnly) {
	for (int i = 0; i < kFrameRingSlotCount; ++i) {
		RingSlot& slot = slots[static_cast<size_t>(i)];
		std::unique_lock<std::mutex> lock(slot.mutex, std::defer_lock);
		if (tryOnly) {
			if (!lock.try_lock()) continue;
		}
		else lock.lock();
		// Retire this slot rather than let an old handle match a later owner.
		if (slot.active || slot.handle > std::numeric_limits<int>::max() - kFrameRingSlotCount) continue;
		slot.handle = slot.handle == 0 ? i + 1 : slot.handle + kFrameRingSlotCount;
		slot.active = true;
		return slot.handle;
	}
	return 0;
}

}

int frameRingAllocateSlot() { return allocateSlot(false); }
int frameRingTryAllocateSlot() { return allocateSlot(true); }

void frameRingReleaseSlot(int slotId) {
	if (slotId <= 0) return;
	std::vector<std::shared_ptr<const FrameRingFrame>> dropped(1);
	RingSlot& slot = slotFor(slotId);
	std::lock_guard<std::mutex> lock(slot.mutex);
	if (!ownsSlot(slot, slotId)) return;
	dropped.swap(slot.entries);
	slot.head = slot.count = slot.clearCounter = 0;
	slot.served.reset();
	slot.latestRead = -1;
	slot.fallback = FrameRingFallback::None;
	slot.active = false;
}

namespace {
void setCapacity(RingSlot& slot, int frames) {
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

void clear(RingSlot& slot, int clearCounter) {
	for (auto& entry : slot.entries) entry.reset();
	slot.count = 0;
	slot.head = 0;
	slot.served.reset();
	slot.latestRead = -1;
	slot.fallback = FrameRingFallback::None;
	slot.clearCounter = clearCounter;
}

// The displaced entry stops counting unless it is also the held picture.
bool floatStoreFits(const RingSlot& slot, size_t bytes, int writeIndex) {
	if (slot.served) bytes += (slot.served->rgbaF.capacity() + slot.served->signal.v.capacity()) * sizeof(float);
	const int capacity = static_cast<int>(slot.entries.size());
	for (int age = 0; age < slot.count; ++age) {
		const int index = (slot.head - age + capacity) % capacity;
		if (index == writeIndex) continue;
		const auto& entry = slot.entries[static_cast<size_t>(index)];
		if (entry != slot.served) bytes += (entry->rgbaF.capacity() + entry->signal.v.capacity()) * sizeof(float);
	}
	return bytes <= kFrameDelayFloatBudgetBytes;
}

enum class PushStatus { Stored, Rejected, OverBudget };

// `rgba` null: a float-only entry (rgbaF must be given); its byte plane is left empty.
// Copies/swaps into a pooled FrameRingFrame outside `slot.mutex` so concurrent readers never stall on memcpy.
PushStatus pushEntry(int slotId, int frameCounter, const std::vector<unsigned char>* rgba,
		const std::vector<float>* rgbaF, std::vector<float>* swapF, int width, int height,
		const int* delayClearCounter = nullptr, FrameRingFallback fallback = FrameRingFallback::None,
		const SignalView* signal = nullptr) {
	if (slotId <= 0 || width <= 0 || height <= 0) return PushStatus::Rejected;
	const size_t expected = static_cast<size_t>(width) * static_cast<size_t>(height) * 4u;
	const std::vector<float>* floatIn = swapF ? swapF : rgbaF;
	if (!signal) {
		if (rgba ? rgba->size() != expected : (!floatIn || floatIn->size() != expected)) return PushStatus::Rejected;
		if (rgba && floatIn && floatIn->size() != expected) return PushStatus::Rejected;
	}
	const size_t signalValues = signal ? (expected / 4u) * signal->channels : 0;
	const bool delayFloat = delayClearCounter && (rgbaF || signal);
	const size_t delayArea = delayClearCounter ? expected / 4u : 0;

	RingSlot& slot = slotFor(slotId);
	int clearCounter;
	{
		std::lock_guard<std::mutex> lock(slot.mutex);
		clearCounter = slot.clearCounter;
		if (delayClearCounter && clearCounter != *delayClearCounter) return PushStatus::Rejected;
		const int index = writeIndex(slot, slotId, frameCounter, delayArea);
		if (index < 0) return PushStatus::Rejected;
		if (delayFloat && !floatStoreFits(slot, (signal ? signalValues : expected) * sizeof(float), index))
			return PushStatus::OverBudget;
	}

	// Keep the legacy picture pools separate. Signed buffers can be reused at the
	// same size, but spare capacity from larger frames counts against the budget.
	auto built = delayFloat && !signal ? std::make_shared<FrameRingFrame>()
		: shared_frame_pool::Pool<FrameRingFrame>::acquire(signal ? signalPool() : framePool());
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
	if (signal) {
		if (built->signal.v.capacity() != signalValues) {
			std::vector<float>(signalValues).swap(built->signal.v);
		}
		built->signal.begin(width, height, signal->channels);
		const size_t pixels = expected / 4u;
		render_pool::parallelSpan(pixels, 16384u, [&](size_t first, size_t end) {
			for (int c = 0; c < signal->channels; ++c) {
				float* dst = built->signal.plane(c);
				const float* src = signal->c[c];
				for (size_t i = first; i < end; ++i) {
					const float value = storeSignal(src[i]);
					dst[i] = std::abs(value) < 1e-20f ? 0.f : value;
				}
			}
		});
	}
	built->width = width;
	built->height = height;
	built->frameCounter = frameCounter;

	std::shared_ptr<const FrameRingFrame> displaced;
	{
		std::lock_guard<std::mutex> lock(slot.mutex);
		const int index = writeIndex(slot, slotId, frameCounter, delayArea);
		if (slot.clearCounter != clearCounter || index < 0) {
			if (swapF) built->rgbaF.swap(*swapF);  // restore caller's vector on lost race
			return PushStatus::Rejected;
		}
		if (delayFloat && !floatStoreFits(slot, (built->rgbaF.capacity() + built->signal.v.capacity()) * sizeof(float), index))
			return PushStatus::OverBudget;
		displaced = std::move(slot.entries[static_cast<size_t>(index)]);
		slot.entries[static_cast<size_t>(index)] = std::move(built);
		if (!displaced || displaced->frameCounter != frameCounter) {
			slot.count = std::min(slot.count + 1, static_cast<int>(slot.entries.size()));
		}
		slot.head = index;
		if (delayClearCounter) slot.fallback = fallback;
	}
	// Drop the ring's reference outside the mutex. Delay jobs (including retired
	// jobs with live signal views) own their frames through the end of the pass.
	return PushStatus::Stored;
}
}

void frameRingSetCapacity(int slotId, int frames) {
	if (slotId <= 0) return;
	RingSlot& slot = slotFor(slotId);
	std::lock_guard<std::mutex> lock(slot.mutex);
	if (ownsSlot(slot, slotId)) setCapacity(slot, frames);
}

bool frameRingPush(int slotId, int frameCounter, const std::vector<unsigned char>& rgba, int width, int height) {
	return pushEntry(slotId, frameCounter, &rgba, nullptr, nullptr, width, height) == PushStatus::Stored;
}

bool frameRingPushFloatOnly(int slotId, int frameCounter, const std::vector<float>& rgbaF, int width, int height) {
	return pushEntry(slotId, frameCounter, nullptr, &rgbaF, nullptr, width, height) == PushStatus::Stored;
}

bool frameRingPushFloat(int slotId, int frameCounter, const std::vector<unsigned char>& rgba, const std::vector<float>& rgbaF, int width, int height) {
	return pushEntry(slotId, frameCounter, &rgba, &rgbaF, nullptr, width, height) == PushStatus::Stored;
}

bool frameRingPushFloatSwap(int slotId, int frameCounter, const std::vector<unsigned char>& rgba, std::vector<float>& rgbaF, int width, int height) {
	return pushEntry(slotId, frameCounter, &rgba, nullptr, &rgbaF, width, height) == PushStatus::Stored;
}

bool frameRingDelayNeedsPicture(int slotId, int clearCounter, int frameCounter, int width, int height) {
	if (slotId <= 0 || width <= 0 || height <= 0) return false;
	RingSlot& slot = slotFor(slotId);
	std::lock_guard<std::mutex> lock(slot.mutex);
	return clearCounter == slot.clearCounter
		&& writeIndex(slot, slotId, frameCounter, static_cast<size_t>(width) * height) >= 0;
}

bool frameRingDelayNeedsBytes(int slotId, int clearCounter, int frameCounter, int frames,
		const std::vector<float>& rgbaF, int width, int height) {
	if (!frameDelayFloatStoreFits(frames, width, height)) return true;
	return pushEntry(slotId, frameCounter, nullptr, &rgbaF, nullptr, width, height, &clearCounter) == PushStatus::OverBudget;
}

void frameRingPushDelayBytes(int slotId, int clearCounter, int frameCounter,
		const std::vector<unsigned char>& rgba, int width, int height, bool fallback) {
	pushEntry(slotId, frameCounter, &rgba, nullptr, nullptr, width, height, &clearCounter,
		fallback ? FrameRingFallback::Picture : FrameRingFallback::None);
}

bool frameRingPushDelaySignal(int slotId, int clearCounter, int frameCounter, int frames,
	SignalView signal, int width, int height) {
	if (width <= 0 || height <= 0 || frames < 1 || frames > kFrameRingMaxCapacity - 1
		|| (signal.channels != 1 && signal.channels != 3)
		|| signal.pixels != static_cast<size_t>(width) * height) return false;
	for (int c = 0; c < signal.channels; ++c) {
		if (!signal.c[c]) return false;
	}
	if (static_cast<size_t>(width) > kFrameDelayFloatBudgetBytes / sizeof(float)
		/ static_cast<size_t>(signal.channels) / static_cast<size_t>(height) / (static_cast<size_t>(frames) + 1u))
		return true;
	return pushEntry(slotId, frameCounter, nullptr, nullptr, nullptr, width, height, &clearCounter,
		FrameRingFallback::None, &signal) == PushStatus::OverBudget;
}

void frameRingPushDelayClippedSignal(int slotId, int clearCounter, int frameCounter,
	const std::vector<unsigned char>& rgba, int width, int height) {
	pushEntry(slotId, frameCounter, &rgba, nullptr, nullptr, width, height, &clearCounter, FrameRingFallback::Signal);
}

bool frameRingByteFallback(int slotId) {
	return frameRingFallback(slotId) != FrameRingFallback::None;
}

FrameRingFallback frameRingFallback(int slotId) {
	if (slotId <= 0) return FrameRingFallback::None;
	RingSlot& slot = slotFor(slotId);
	std::lock_guard<std::mutex> lock(slot.mutex);
	return ownsSlot(slot, slotId) ? slot.fallback : FrameRingFallback::None;
}

size_t frameRingSignalBytes(int slotId) {
	if (slotId <= 0) return 0;
	RingSlot& slot = slotFor(slotId);
	std::lock_guard<std::mutex> lock(slot.mutex);
	if (!ownsSlot(slot, slotId)) return 0;
	size_t values = slot.served ? slot.served->signal.v.capacity() : 0;
	for (const auto& entry : slot.entries) {
		if (entry && entry != slot.served) values += entry->signal.v.capacity();
	}
	return values * sizeof(float);
}

bool frameRingIsStored(int slotId, int frameCounter) {
	if (slotId <= 0) return false;
	RingSlot& slot = slotFor(slotId);
	std::lock_guard<std::mutex> lock(slot.mutex);
	return ownsSlot(slot, slotId) && slot.count && slot.entries[static_cast<size_t>(slot.head)] &&
		slot.entries[static_cast<size_t>(slot.head)]->frameCounter == frameCounter;
}

std::shared_ptr<const FrameRingFrame> frameRingReadShared(int slotId, int age) {
	if (slotId <= 0 || age < 0) return nullptr;
	RingSlot& slot = slotFor(slotId);
	std::lock_guard<std::mutex> lock(slot.mutex);
	if (!ownsSlot(slot, slotId) || age >= slot.count) return nullptr;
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
	if (slotId <= 0) return 0;
	RingSlot& slot = slotFor(slotId);
	std::lock_guard<std::mutex> lock(slot.mutex);
	return ownsSlot(slot, slotId) ? slot.count : 0;
}

bool frameRingReadAtLeastAge(int slotId, int frameCounter, int minAge, FrameRingFrame& out) {
	if (slotId <= 0 || minAge < 0) return false;
	std::shared_ptr<const FrameRingFrame> held;
	{
		RingSlot& slot = slotFor(slotId);
		std::lock_guard<std::mutex> lock(slot.mutex);
		if (!ownsSlot(slot, slotId)) return false;
		const int capacity = static_cast<int>(slot.entries.size());
		for (int age = 0; age < slot.count; ++age) {
			const auto& entry = slot.entries[static_cast<size_t>((slot.head - age + capacity) % capacity)];
			if (!entry) continue;
			const int ticks = ticksSince(frameCounter, entry->frameCounter);
			if (ticks >= counterWrap / 2) continue;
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

namespace {
std::shared_ptr<const FrameRingFrame> readDelayed(RingSlot& slot, int frameCounter, int minAge) {
	const int capacity = static_cast<int>(slot.entries.size());
	const int heldAge = slot.served ? ticksSince(frameCounter, slot.served->frameCounter) : counterWrap / 2;
	if (heldAge >= counterWrap / 2 && slot.served) return nullptr;
	for (int age = 0; age < slot.count; ++age) {
		const auto& entry = slot.entries[static_cast<size_t>((slot.head - age + capacity) % capacity)];
		const int ticks = ticksSince(frameCounter, entry->frameCounter);
		if (ticks >= counterWrap / 2) continue;
		if (ticks > heldAge) break;
		if (ticks >= minAge) {
			slot.served = entry;
			return entry;
		}
	}
	return heldAge < counterWrap / 2 ? slot.served : nullptr;
}
}

std::shared_ptr<const FrameRingFrame> frameRingReadDelayedShared(int slotId, int frameCounter, int minAge) {
	if (slotId <= 0 || minAge < 0) return nullptr;
	RingSlot& slot = slotFor(slotId);
	std::lock_guard<std::mutex> lock(slot.mutex);
	return ownsSlot(slot, slotId) ? readDelayed(slot, frameCounter, minAge) : nullptr;
}

std::shared_ptr<const FrameRingFrame> frameRingReadDelayTick(int slotId, int clearCounter, int frameCounter, int frames) {
	if (slotId <= 0) return nullptr;
	RingSlot& slot = slotFor(slotId);
	std::lock_guard<std::mutex> lock(slot.mutex);
	if (!ownsSlot(slot, slotId)) return nullptr;
	if (clearCounter != slot.clearCounter) {
		if (!newer(clearCounter, slot.clearCounter)) return nullptr;
		clear(slot, clearCounter);
	}
	if (slot.latestRead != -1 && slot.latestRead != frameCounter && !newer(frameCounter, slot.latestRead)) {
		if (slot.served) {
			const int age = ticksSince(frameCounter, slot.served->frameCounter);
			if (age > 0 && age < counterWrap / 2) return slot.served;
		}
		const int minAge = std::clamp(frames, 1, kFrameRingMaxCapacity - 1);
		const int capacity = static_cast<int>(slot.entries.size());
		for (int age = 0; age < slot.count; ++age) {
			const auto& entry = slot.entries[static_cast<size_t>((slot.head - age + capacity) % capacity)];
			if (!entry) continue;
			const int ticks = ticksSince(frameCounter, entry->frameCounter);
			if (ticks >= minAge && ticks < counterWrap / 2) return entry;
		}
		return nullptr;
	}
	slot.latestRead = frameCounter;
	frames = std::clamp(frames, 1, kFrameRingMaxCapacity - 1);
	setCapacity(slot, frames + 1);
	return readDelayed(slot, frameCounter, frames);
}

bool frameRingReadDelayed(int slotId, int frameCounter, int minAge, FrameRingFrame& out) {
	std::shared_ptr<const FrameRingFrame> held = frameRingReadDelayedShared(slotId, frameCounter, minAge);
	if (!held) return false;
	out = *held;
	return true;
}

void frameRingClear(int slotId, int clearCounter) {
	if (slotId <= 0) return;
	RingSlot& slot = slotFor(slotId);
	std::lock_guard<std::mutex> lock(slot.mutex);
	if (ownsSlot(slot, slotId) && newer(clearCounter, slot.clearCounter)) clear(slot, clearCounter);
}
