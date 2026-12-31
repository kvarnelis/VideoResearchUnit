#include "waveform_store.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <mutex>

struct WaveformBank::Snapshot {
	std::atomic<uint64_t> sequence{0};
	std::atomic<uint64_t> capture{0};
	std::atomic<int> length{0};
	std::atomic<float> sampleRate{0.f};
	std::array<std::atomic<float>, kWaveformMaxSamples> samples;
};

namespace {
struct Slot {
	std::atomic<WaveformBank*> bank{nullptr};
	// Keeps the bank alive during a copy. Audio never uses this mutex.
	std::mutex lifetime;
};
std::array<Slot, kWaveformSlotCount> slots;
std::atomic<uint64_t> nextOwner{1};
static_assert(std::atomic<WaveformBank*>::is_always_lock_free &&
	std::atomic<uint64_t>::is_always_lock_free && std::atomic<float>::is_always_lock_free &&
	std::atomic<int>::is_always_lock_free);
}

WaveformBank::WaveformBank()
	: buffers(new Snapshot[kBuffers]), ownerId(nextOwner.fetch_add(1, std::memory_order_relaxed)) {
	for (unsigned index = 0; index < kBuffers; ++index) {
		for (auto& sample : buffers[index].samples) sample.store(0.f, std::memory_order_relaxed);
	}
	tryClaim();
}

WaveformBank::~WaveformBank() {
	if (!slotId) return;
	auto& slot = slots[slotId - 1];
	const std::lock_guard<std::mutex> lock(slot.lifetime);
	slot.bank.store(nullptr, std::memory_order_release);
}

void WaveformBank::tryClaim() {
	if (slotId) return;
	for (int i = 0; i < kWaveformSlotCount; ++i) {
		WaveformBank* empty = nullptr;
		if (slots[i].bank.compare_exchange_strong(empty, this, std::memory_order_release,
			std::memory_order_relaxed)) {
			slotId = i + 1;
			return;
		}
	}
}

void WaveformBank::start(int length, float sampleRate) {
	if (!slotId || recording()) return;
	const unsigned next = (writeIndex + 1) % kBuffers;
	auto& buffer = buffers[next];
	buffer.sequence.fetch_add(1, std::memory_order_relaxed);
	std::atomic_thread_fence(std::memory_order_release);
	buffer.capture.store(0, std::memory_order_relaxed);
	writePos = 0;
	targetLength = std::clamp(length, 2, kWaveformMaxSamples);
	rate = sampleRate;
}

void WaveformBank::push(float sample) {
	if (!recording()) return;
	const unsigned next = (writeIndex + 1) % kBuffers;
	auto& buffer = buffers[next];
	buffer.samples[writePos++].store(sample, std::memory_order_relaxed);
	if (writePos != targetLength) return;
	buffer.length.store(targetLength, std::memory_order_relaxed);
	buffer.sampleRate.store(rate, std::memory_order_relaxed);
	buffer.capture.store(++nextCapture, std::memory_order_relaxed);
	buffer.sequence.fetch_add(1, std::memory_order_release);
	writeIndex = next;
	latest = nextCapture;
	targetLength = 0;
}

void WaveformBank::abort() {
	if (!recording()) return;
	buffers[(writeIndex + 1) % kBuffers].sequence.fetch_add(1, std::memory_order_release);
	targetLength = 0;
}

void WaveformBank::clear() {
	abort();
	latest = 0;
}

bool readWaveform(int id, uint64_t owner, uint64_t capture, std::vector<float>& destination,
	uint64_t* copiedCapture) {
	if (id < 1 || id > kWaveformSlotCount || !owner || !capture) return false;
	auto& slot = slots[id - 1];
	const std::lock_guard<std::mutex> lock(slot.lifetime);
	const auto* bank = slot.bank.load(std::memory_order_acquire);
	if (!bank || bank->ownerId != owner) return false;

	std::vector<float> temp;
	const auto copySnapshot = [&](const WaveformBank::Snapshot& buffer, uint64_t expectedCapture) -> bool {
		const uint64_t before = buffer.sequence.load(std::memory_order_acquire);
		if ((before & 1u) || buffer.capture.load(std::memory_order_relaxed) != expectedCapture) return false;
		const int length = buffer.length.load(std::memory_order_relaxed);
		if (length < 2 || length > kWaveformMaxSamples) return false;
		temp.resize(static_cast<size_t>(length));
		for (int i = 0; i < length; ++i) {
			temp[i] = buffer.samples[i].load(std::memory_order_relaxed);
		}
		std::atomic_thread_fence(std::memory_order_acquire);
		if (buffer.sequence.load(std::memory_order_relaxed) != before) return false;
		destination.swap(temp);
		if (copiedCapture) *copiedCapture = expectedCapture;
		return true;
	};

	for (int attempt = 0; attempt < 8; ++attempt) {
		for (unsigned index = 0; index < WaveformBank::kBuffers; ++index) {
			if (copySnapshot(bank->buffers[index], capture)) return true;
		}
		unsigned bestIndex = WaveformBank::kBuffers;
		uint64_t bestCapture = 0;
		for (unsigned index = 0; index < WaveformBank::kBuffers; ++index) {
			const auto& buffer = bank->buffers[index];
			const uint64_t before = buffer.sequence.load(std::memory_order_acquire);
			if (before & 1u) continue;
			const uint64_t found = buffer.capture.load(std::memory_order_relaxed);
			const int length = buffer.length.load(std::memory_order_relaxed);
			if (found > bestCapture && length >= 2 && length <= kWaveformMaxSamples) {
				bestCapture = found;
				bestIndex = index;
			}
		}
		if (bestIndex < WaveformBank::kBuffers && copySnapshot(bank->buffers[bestIndex], bestCapture)) return true;
	}
	return false;
}
