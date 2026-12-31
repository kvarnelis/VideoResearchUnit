#include "signal_ring.hpp"
#include "scope_capture.hpp"
#include "raster_capture.hpp"
#include "video_slot_allocator.hpp"

#include <algorithm>
#include <cmath>
#include <memory>
#include <mutex>

#include "video_clock.hpp"

namespace {
constexpr uint64_t kCapacity = static_cast<uint64_t>(kSignalRingCapacity);
}

float SignalWindow::sampleAt(int channel, double pos) const {
	if (!valid() || channel < 0 || channel >= channels) {
		return 0.f;
	}
	const double last = static_cast<double>(length - 1);
	pos = std::clamp(pos, 0.0, last);
	const int i0 = std::clamp(static_cast<int>(std::floor(pos)), 0, length - 1);
	const int i1 = std::min(i0 + 1, length - 1);
	const float frac = static_cast<float>(pos - static_cast<double>(i0));
	const float* base = data.data() + static_cast<size_t>(channel) * static_cast<size_t>(length);
	return base[i0] + (base[i1] - base[i0]) * frac;
}

bool SignalWindow::scanSpan(float t, int& first, int& next, float& fraction) const {
	const double pos = static_cast<double>(t) * sampleRate;
	first = std::clamp(static_cast<int>(pos), 0, length - 1);
	next = std::min(first + 1, length - 1);
	if (sampleOffsets[next] >= 0.0 && next - sampleOffsets[next] <= pos) {
		first = next;
		next = std::min(next + 1, length - 1);
	}
	const double left = first - sampleOffsets[first];
	if (sampleOffsets[first] < 0.0) return false;
	if (std::abs(pos - left) <= vclock::kSnap) {
		next = first;
		fraction = 0.f;
		return true;
	}
	if (next == first || sampleOffsets[next] < 0.0) return false;
	const double right = next - sampleOffsets[next];
	fraction = static_cast<float>((pos - left) / (right - left));
	return true;
}

float SignalWindow::valueAtScanTime(int channel, float t) const {
	if (!sampleOffsets.empty()) {
		if (channel < 0 || channel >= channels) return 0.f;
		int first, next;
		float fraction;
		return scanSpan(t, first, next, fraction) ? sampleBetween(channel, first, next, fraction) : 0.f;
	}
	if (fieldWindow) {
		return sampleAt(channel, startFraction + static_cast<double>(t) * static_cast<double>(sampleRate));
	}
	// readFrame() windows hold S + 2 samples: the frame plus one sample of interpolation margin.
	if (framePeriodSamples <= 0) {
		return 0.f;
	}
	const double pos = static_cast<double>(t) / framePeriodSeconds * static_cast<double>(framePeriodSamples);
	return sampleAt(channel, pos);
}

template <int kCapacity>
void BasicSignalRing<kCapacity>::push(const float* values) {
	const uint64_t n = writes.load(std::memory_order_relaxed);
	const size_t index = static_cast<size_t>(n & (kCapacity - 1));
	if constexpr (kCapacity == kRasterCaptureCapacity) std::atomic_thread_fence(std::memory_order_release);
	for (int ch = 0; ch < kSignalRingChannels; ++ch) {
		samples[static_cast<size_t>(ch) * kCapacity + index].store(values[ch], std::memory_order_relaxed);
	}
	writes.store(n + 1, std::memory_order_release);
}

template <int kCapacity>
void BasicSignalRing<kCapacity>::pushAt(const float* values, int64_t frame) {
	const uint64_t n = writes.load(std::memory_order_relaxed);
	const int64_t expected = static_cast<int64_t>(n) + frameOffset.load(std::memory_order_relaxed);
	if (frame != expected) {
		// The frame counter did not advance by one: restart the stamping here and hide what came before.
		frameOffset.store(frame - static_cast<int64_t>(n), std::memory_order_relaxed);
		origin.store(n, std::memory_order_release);
	}
	push(values);
}

template <int kCapacity>
void BasicSignalRing<kCapacity>::setSampleRate(float sampleRate) {
	if (rate.load(std::memory_order_relaxed) != sampleRate) {
		rate.store(sampleRate, std::memory_order_relaxed);
	}
}

template <int kCapacity>
void BasicSignalRing<kCapacity>::clear() {
	origin.store(writes.load(std::memory_order_relaxed), std::memory_order_release);
}

template <int kCapacity>
void BasicSignalRing<kCapacity>::reset() {
	// Write count first, so a reader that catches this between the two stores sees an empty ring
	// (written < first) rather than the old samples. The stamps need no clearing: readTriggered() only
	// looks at the newest min(stampCount, history) of them, and every one of those is written again first.
	writes.store(0, std::memory_order_release);
	origin.store(0, std::memory_order_release);
	rate.store(0.f, std::memory_order_relaxed);
	frameOffset.store(0, std::memory_order_relaxed);
	stampCount.store(0, std::memory_order_release);
}

template <int kCapacity>
void BasicSignalRing<kCapacity>::copyRange(uint64_t start, int count, SignalWindow& out, const std::atomic<float>* aux) const {
	out.channels = aux ? kYokeSignalChannels : kSignalRingChannels;
	out.length = count;
	out.fieldWindow = false;
	out.startFraction = 0.0;
	out.field = 0;
	out.sampleFields.clear();
	out.data.resize(static_cast<size_t>(out.channels) * static_cast<size_t>(count));
	for (int ch = 0; ch < kSignalRingChannels; ++ch) {
		const auto* source = samples + static_cast<size_t>(ch) * kCapacity;
		float* dst = out.data.data() + static_cast<size_t>(ch) * static_cast<size_t>(count);
		for (int i = 0; i < count; ++i) {
			const size_t index = static_cast<size_t>((start + static_cast<uint64_t>(i)) & (kCapacity - 1));
			dst[i] = source[index].load(std::memory_order_relaxed);
		}
	}
	if (aux) {
		// The Yoke writes all auxiliary values for a sample together. Unpack them
		// here so the renderer still sees one contiguous span per channel.
		for (int i = 0; i < count; ++i) {
			const size_t index = static_cast<size_t>((start + i) & (kCapacity - 1));
			const auto* extra = aux + index * kYokeAuxChannels;
			for (int ch = 0; ch < kYokeAuxChannels; ++ch) {
				out.data[static_cast<size_t>(kSignalRingChannels + ch) * count + i] = extra[ch].load(std::memory_order_relaxed);
			}
		}
	}
}

template <int kCapacity>
bool BasicSignalRing<kCapacity>::readFrame(SignalWindow& out, double periodSeconds) const {
	const float sr = rate.load(std::memory_order_relaxed);
	if (!(sr > 0.f) || !(periodSeconds > 0.0)) {
		return false;
	}
	const int frameSamples = static_cast<int>(std::lround(static_cast<double>(sr) * periodSeconds));
	if (frameSamples < 2 || frameSamples + 2 > kMaxCopy) {
		return false;
	}

	const uint64_t written = writes.load(std::memory_order_acquire);
	const uint64_t first = origin.load(std::memory_order_acquire);
	// Newest frame boundary f with f * S <= written - 2, so the window (one frame plus margin)
	// is complete. The window is the frame that ends at boundary f.
	const uint64_t S = static_cast<uint64_t>(frameSamples);
	if (written < first + S + 2) {
		return false;
	}
	const uint64_t boundary = (written - 2) / S;
	if (boundary < 1) {
		return false;
	}
	const uint64_t start = (boundary - 1) * S;
	if (start < first) {
		return false;
	}

	const int length = frameSamples + 2;
	copyRange(start, length, out);
	out.framePeriodSamples = frameSamples;
	out.framePeriodSeconds = periodSeconds;
	out.sampleRate = sr;

	// Copy is valid only if the writer did not wrap onto the first sample we read.
	if (writes.load(std::memory_order_acquire) > start + kCapacity) {
		return false;
	}
	return true;
}

template <int kCapacity>
bool BasicSignalRing<kCapacity>::readField(SignalWindow& out, int lines, const std::atomic<float>* aux, int64_t field) const {
	const float sr = rate.load(std::memory_order_relaxed);
	if (!(sr > 0.f) || lines < 1) {
		return false;
	}
	const vclock::Clock clock(static_cast<double>(sr), lines);
	const double spf = clock.samplesPerField();
	// Interpolating anywhere in the field reads at most floor(startFraction + spf) + 1, so this many samples.
	const int length = static_cast<int>(std::floor(spf)) + 3;
	if (length < 3 || length > kMaxCopy) {
		return false;
	}

	const uint64_t written = writes.load(std::memory_order_acquire);
	const uint64_t first = origin.load(std::memory_order_acquire);
	const int64_t offset = frameOffset.load(std::memory_order_relaxed);
	// The window of field n begins at ring index floor(n x spf) - offset and holds `length` samples; it is
	// complete when that index + length <= written. Take the newest such field.
	const double newestStart = static_cast<double>(static_cast<int64_t>(written) + offset - length);
	if (newestStart < 0.0) {
		return false;
	}
	int64_t n = static_cast<int64_t>(std::floor((newestStart + 1.0) / spf));
	while (n >= 0 && static_cast<int64_t>(std::floor(static_cast<double>(n) * spf + vclock::kSnap)) - offset + length > static_cast<int64_t>(written)) {
		--n;
	}
	if (field >= 0) {
		if (field > n) return false;
		n = field;
	}
	if (n < 0) return false;
	const double startFrame = static_cast<double>(n) * spf;
	const int64_t baseFrame = static_cast<int64_t>(std::floor(startFrame + vclock::kSnap));
	const int64_t baseIndex = baseFrame - offset;
	if (baseIndex < 0 || static_cast<uint64_t>(baseIndex) < first ||
			written > static_cast<uint64_t>(baseIndex) + kCapacity) {
		return false;
	}

	copyRange(static_cast<uint64_t>(baseIndex), length, out, aux);
	out.audioSeconds = (static_cast<int64_t>(written) + offset) / static_cast<double>(sr);
	out.framePeriodSamples = 0;
	out.framePeriodSeconds = clock.fieldSeconds();
	out.sampleRate = sr;
	out.fieldWindow = true;
	out.startFraction = std::max(0.0, startFrame - static_cast<double>(baseFrame));
	out.field = n;
	out.firstFrame = baseFrame;
	if constexpr (kCapacity == kRasterCaptureCapacity) std::atomic_thread_fence(std::memory_order_acquire);
	if (writes.load(std::memory_order_acquire) > static_cast<uint64_t>(baseIndex) + kCapacity - (kCapacity == kRasterCaptureCapacity ? 1 : 0) ||
			origin.load(std::memory_order_acquire) != first || frameOffset.load(std::memory_order_relaxed) != offset) {
		return false;
	}
	return true;
}

template <int kCapacity>
bool BasicSignalRing<kCapacity>::readSince(int64_t afterFrame, int maxCount, SignalWindow& out, const std::atomic<float>* aux) const {
	const float sr = rate.load(std::memory_order_relaxed);
	if (!(sr > 0.f) || maxCount < 1) {
		return false;
	}
	const uint64_t written = writes.load(std::memory_order_acquire);
	const uint64_t first = origin.load(std::memory_order_acquire);
	const int64_t offset = frameOffset.load(std::memory_order_relaxed);
	const int64_t newest = static_cast<int64_t>(written) - 1 + offset;
	// A reader that is ahead of the writer (the ring restarted) starts again from what is there.
	if (afterFrame > newest) afterFrame = INT64_MIN / 2;
	afterFrame = std::max<int64_t>(afterFrame, INT64_MIN / 2);
	const int64_t want = afterFrame + 1 - offset;   // ring index of the first wanted sample
	int64_t start = std::max<int64_t>(want, static_cast<int64_t>(first));
	start = std::max<int64_t>(start, static_cast<int64_t>(written) - std::min(maxCount, kMaxCopy));
	if (start < 0 || start >= static_cast<int64_t>(written)) {
		return false;
	}
	const int count = static_cast<int>(static_cast<int64_t>(written) - start);
	copyRange(static_cast<uint64_t>(start), count, out, aux);
	out.framePeriodSamples = 0;
	out.sampleRate = sr;
	out.firstFrame = start + offset;
	if constexpr (kCapacity == kRasterCaptureCapacity) std::atomic_thread_fence(std::memory_order_acquire);
	if (writes.load(std::memory_order_acquire) > static_cast<uint64_t>(start) + kCapacity - (kCapacity == kRasterCaptureCapacity ? 1 : 0) ||
			origin.load(std::memory_order_acquire) != first || frameOffset.load(std::memory_order_relaxed) != offset) {
		return false;
	}
	return true;
}

template <int kCapacity>
bool BasicSignalRing<kCapacity>::readLatest(int count, SignalWindow& out) const {
	const uint64_t written = writes.load(std::memory_order_acquire);
	const uint64_t first = origin.load(std::memory_order_acquire);
	const uint64_t available = written > first ? written - first : 0u;
	const int wanted = std::min(count, kMaxCopy);
	const int n = static_cast<int>(std::min<uint64_t>(available, static_cast<uint64_t>(wanted)));
	if (n < 2) {
		return false;
	}

	const uint64_t start = written - static_cast<uint64_t>(n);
	copyRange(start, n, out);
	out.framePeriodSamples = 0;
	out.sampleRate = rate.load(std::memory_order_relaxed);

	if (writes.load(std::memory_order_acquire) > start + kCapacity) {
		return false;
	}
	return true;
}

template <int kCapacity>
void BasicSignalRing<kCapacity>::markTrigger() {
	const uint64_t written = writes.load(std::memory_order_relaxed);
	if (written == 0) {
		return;
	}
	const uint64_t n = stampCount.load(std::memory_order_relaxed);
	// The stamp is the index of the newest sample, the first sample of a window that starts here.
	stamps[n % kSignalRingTriggerHistory].store(written - 1, std::memory_order_relaxed);
	stampCount.store(n + 1, std::memory_order_release);
}

template <int kCapacity>
bool BasicSignalRing<kCapacity>::readTriggered(int count, SignalWindow& out) const {
	const int wanted = std::min(count, kMaxCopy);
	if (wanted < 2) {
		return false;
	}
	const uint64_t n = stampCount.load(std::memory_order_acquire);
	const uint64_t written = writes.load(std::memory_order_acquire);
	const uint64_t first = origin.load(std::memory_order_acquire);
	const uint64_t recent = std::min<uint64_t>(n, kSignalRingTriggerHistory);
	for (uint64_t k = 0; k < recent; ++k) {
		const uint64_t stamp = stamps[(n - 1 - k) % kSignalRingTriggerHistory].load(std::memory_order_relaxed);
		if (stamp < first || written < stamp + static_cast<uint64_t>(wanted)) {
			continue;  // too new: its window is not complete yet
		}
		if (written - stamp > kCapacity - static_cast<uint64_t>(wanted)) {
			break;  // older stamps are overwritten too
		}
		copyRange(stamp, wanted, out);
		out.framePeriodSamples = 0;
		out.sampleRate = rate.load(std::memory_order_relaxed);
		if (writes.load(std::memory_order_acquire) > stamp + kCapacity) {
			return false;
		}
		return true;
	}
	return false;
}

template class BasicSignalRing<kSignalRingCapacity>;

namespace {
SignalRing rings[kSignalRingSlotCount];
VideoSlotAllocator<kSignalRingSlotCount> slotIds;
// Allocate an auxiliary bank once, on first use by a Yoke or Scan Processor.
// A released slot can be reused during a render, so its backing store lives
// until plugin unload. A stale reader never sees a dangling pointer.
struct YokeBank {
	std::once_flag initialize;
	std::unique_ptr<std::atomic<float>[]> storage;
	std::atomic<std::atomic<float>*> published {nullptr};
};
YokeBank yokeAux[kSignalRingSlotCount];

bool validSlot(int slotId) {
	return slotId >= 1 && slotId <= kSignalRingSlotCount;
}
}

int signalRingAllocate() {
	return slotIds.claim(0);
}

void signalRingEnsureAux(int slotId) {
	if (!validSlot(slotId)) return;
	YokeBank& bank = yokeAux[slotId - 1];
	std::call_once(bank.initialize, [&bank] {
		bank.storage = std::make_unique<std::atomic<float>[]>(kYokeAuxChannels * kSignalRingCapacity);
		bank.published.store(bank.storage.get(), std::memory_order_release);
	});
}

bool signalRingHasAux(int slotId) {
	return validSlot(slotId) && yokeAux[slotId - 1].published.load(std::memory_order_acquire);
}

int signalRingAllocateYoke() {
	const int id = signalRingAllocate();
	signalRingEnsureAux(id);
	return id;
}

int signalRingTryAllocate() {
	return slotIds.tryClaim();
}

void signalRingRelease(int slotId) {
	if (!validSlot(slotId)) {
		return;
	}
	// The next module to claim this slot gets a ring like a new one: no leftover rate or trigger stamps,
	// and a write count of 0, so readFrame()'s frame boundaries (multiples of S counted from the first
	// sample) sit where they do on a ring nobody has used.
	rings[slotId - 1].reset();
	slotIds.release(slotId);
}

void signalRingPush(int slotId, const float* values) {
	if (validSlot(slotId)) {
		rings[slotId - 1].push(values);
	}
}

void signalRingSetSampleRate(int slotId, float sampleRate) {
	if (validSlot(slotId)) {
		rings[slotId - 1].setSampleRate(sampleRate);
	}
}

void signalRingClear(int slotId) {
	if (validSlot(slotId)) {
		rings[slotId - 1].clear();
	}
}

bool signalRingReadFrame(int slotId, SignalWindow& out, double periodSeconds) {
	return validSlot(slotId) && rings[slotId - 1].readFrame(out, periodSeconds);
}

void signalRingPushAt(int slotId, const float* values, int64_t frame) {
	if (validSlot(slotId)) {
		rings[slotId - 1].pushAt(values, frame);
	}
}

void signalRingPushYokeAt(int slotId, const float* values, const float* aux, int64_t frame) {
	if (!validSlot(slotId)) return;
	SignalRing& ring = rings[slotId - 1];
	auto* bank = yokeAux[slotId - 1].published.load(std::memory_order_acquire);
	if (!bank) return;
	// Keep this sample’s auxiliary stores adjacent on the audio thread.
	// A channel-major bank would put them 128 KiB apart.
	const size_t index = ring.writeCount() & (kCapacity - 1);
	for (int ch = 0; ch < kYokeAuxChannels; ++ch) {
		bank[index * kYokeAuxChannels + ch].store(aux[ch], std::memory_order_relaxed);
	}
	// pushAt publishes both banks with a single release store.
	ring.pushAt(values, frame);
}

bool signalRingReadField(int slotId, SignalWindow& out, int lines, bool yoke, int64_t field) {
	if (!validSlot(slotId)) return false;
	const auto* aux = yoke ? yokeAux[slotId - 1].published.load(std::memory_order_acquire) : nullptr;
	return (!yoke || aux) && rings[slotId - 1].readField(out, lines, aux, field);
}

bool signalRingReadSince(int slotId, int64_t afterFrame, int maxCount, SignalWindow& out, bool yoke) {
	if (!validSlot(slotId)) return false;
	const auto* aux = yoke ? yokeAux[slotId - 1].published.load(std::memory_order_acquire) : nullptr;
	return (!yoke || aux) && rings[slotId - 1].readSince(afterFrame, maxCount, out, aux);
}

bool signalRingReadLatest(int slotId, int count, SignalWindow& out) {
	return validSlot(slotId) && rings[slotId - 1].readLatest(count, out);
}

void signalRingMarkTrigger(int slotId) {
	if (validSlot(slotId)) {
		rings[slotId - 1].markTrigger();
	}
}

bool signalRingReadTriggered(int slotId, int count, SignalWindow& out) {
	return validSlot(slotId) && rings[slotId - 1].readTriggered(count, out);
}

float signalRingRate(int slotId) {
	return validSlot(slotId) ? rings[slotId - 1].sampleRate() : 0.f;
}

bool signalRingReadSeconds(int slotId, double seconds, SignalWindow& out) {
	if (!validSlot(slotId)) {
		return false;
	}
	const SignalRing& ring = rings[slotId - 1];
	const double rate = static_cast<double>(ring.sampleRate());
	if (!(rate > 0.0) || !(seconds > 0.0)) {
		return false;
	}
	return ring.readLatest(static_cast<int>(std::lround(seconds * rate)), out);
}

namespace {
struct ScopeCapture {
	static constexpr size_t kMask = kScopeCaptureCapacity - 1;
	static constexpr int kChannels = 3;
	struct Sample {
		std::atomic<float> values[kChannels] {};
		// Samples since the last edge, capped at capacity to mark an absent
		// or overwritten edge. The entry at written - count points to the
		// latest complete trigger, regardless of how many newer edges arrived.
		std::atomic<uint32_t> sinceEdge {kScopeCaptureCapacity};
	};
	Sample samples[kScopeCaptureCapacity];
	std::atomic<uint64_t> owner {0};
	std::atomic<uint64_t> written {0};
	std::atomic<uint64_t> origin {0};
	std::atomic<uint64_t> triggerOrigin {0};
	std::atomic<float> rate {0.f};
	uint64_t latestEdge = 0;  // writer only

	void resetForOwner(uint64_t id) {
		origin.store(written.load(std::memory_order_relaxed), std::memory_order_relaxed);
		triggerOrigin.store(origin.load(std::memory_order_relaxed), std::memory_order_relaxed);
		rate.store(0.f, std::memory_order_relaxed);
		latestEdge = 0;
		owner.store(id, std::memory_order_release);
	}

	void push(float newRate, const float* values, bool reset, bool triggerChanged, bool triggerEdge) {
		const uint64_t index = written.load(std::memory_order_relaxed);
		const bool rateChanged = rate.load(std::memory_order_relaxed) != newRate;
		if (reset || rateChanged) {
			origin.store(index, std::memory_order_release);
			rate.store(newRate, std::memory_order_release);
		}
		if (reset || rateChanged || triggerChanged) {
			triggerOrigin.store(index, std::memory_order_release);
			latestEdge = 0;
		}
		if (triggerEdge) {
			latestEdge = index + 1;
		}
		// Pair with the reader's fence so an observed overwrite also exposes
		// the write count before that overwrite began.
		std::atomic_thread_fence(std::memory_order_release);
		Sample& sample = samples[index & kMask];
		for (int ch = 0; ch < kChannels; ++ch) {
			sample.values[ch].store(values[ch], std::memory_order_relaxed);
		}
		const uint64_t age = latestEdge ? index + 1 - latestEdge : kScopeCaptureCapacity;
		sample.sinceEdge.store(static_cast<uint32_t>(std::min<uint64_t>(age, kScopeCaptureCapacity)), std::memory_order_relaxed);
		written.store(index + 1, std::memory_order_release);
	}

	bool read(uint64_t id, float expectedRate, int count, bool triggered, SignalWindow& out, int minimum) const {
		if (owner.load(std::memory_order_acquire) != id || count < 2 || count > 2 * kScopeMaxWindowSamples) {
			return false;
		}
		const uint64_t end = written.load(std::memory_order_acquire);
		const uint64_t first = origin.load(std::memory_order_acquire);
		const uint64_t firstEdge = triggerOrigin.load(std::memory_order_acquire);
		if (rate.load(std::memory_order_acquire) != expectedRate || end < first + (minimum ? minimum : count)) {
			return false;
		}
		count = static_cast<int>(std::min<uint64_t>(count, end - first));
		uint64_t start = end - count;
		if (triggered) {
			const uint64_t age = samples[start & kMask].sinceEdge.load(std::memory_order_relaxed);
			if (age > start || age + count >= kScopeCaptureCapacity || start - age < std::max(first, firstEdge)) {
				return false;
			}
			start -= age;
		}
		out.data.resize(static_cast<size_t>(kChannels) * count);
		for (int i = 0; i < count; ++i) {
			const Sample& sample = samples[(start + i) & kMask];
			for (int ch = 0; ch < kChannels; ++ch) {
				out.data[static_cast<size_t>(ch) * count + i] = sample.values[ch].load(std::memory_order_relaxed);
			}
		}
		// Reject an overwrite, including a writer currently filling the first
		// cell, or a reset/rate/source change during the copy.
		std::atomic_thread_fence(std::memory_order_acquire);
		if (written.load(std::memory_order_acquire) >= start + kScopeCaptureCapacity ||
				origin.load(std::memory_order_acquire) != first ||
				(triggered && triggerOrigin.load(std::memory_order_acquire) != firstEdge) ||
				rate.load(std::memory_order_acquire) != expectedRate ||
				owner.load(std::memory_order_acquire) != id) {
			return false;
		}
		out.channels = kChannels;
		out.length = count;
		out.framePeriodSamples = 0;
		out.sampleRate = expectedRate;
		out.fieldWindow = false;
		out.sampleOffsets.clear();
		return true;
	}
};

VideoSlotAllocator<kSignalRingSlotCount> scopeSlots;
// Like the Yoke bank, keep an allocated slot's storage alive for in-flight
// readers. The owner tag prevents an old node from reading a replacement.
std::unique_ptr<ScopeCapture> scopeStorage[kSignalRingSlotCount];
std::atomic<ScopeCapture*> scopePublished[kSignalRingSlotCount] {};

ScopeCapture* scopeSlot(int id) {
	return validSlot(id) ? scopePublished[id - 1].load(std::memory_order_acquire) : nullptr;
}
}

int scopeCaptureAllocate(uint64_t captureId) {
	const int id = scopeSlots.claim();
	if (id == 0) return 0;
	auto& bank = scopeStorage[id - 1];
	if (!bank) {
		bank = std::make_unique<ScopeCapture>();
	}
	bank->resetForOwner(captureId);
	scopePublished[id - 1].store(bank.get(), std::memory_order_release);
	return id;
}

int scopeCaptureTryAllocate(uint64_t captureId) {
	// Only called after constructor allocation found all slots in use.
	// A slot released since then already has backing storage.
	const int id = scopeSlots.tryClaim();
	if (auto* bank = scopeSlot(id)) {
		bank->resetForOwner(captureId);
	}
	return id;
}

void scopeCaptureRelease(int slotId) {
	if (auto* bank = scopeSlot(slotId)) {
		bank->owner.store(0, std::memory_order_release);
		scopeSlots.release(slotId);
	}
}

void scopeCapturePush(int slotId, float rate, const float* values, bool reset, bool triggerChanged, bool triggerEdge) {
	if (auto* bank = scopeSlot(slotId)) {
		bank->push(rate, values, reset, triggerChanged, triggerEdge);
	}
}

float scopeCaptureRate(int slotId, uint64_t captureId) {
	const auto* bank = scopeSlot(slotId);
	return bank && bank->owner.load(std::memory_order_acquire) == captureId
		? bank->rate.load(std::memory_order_acquire) : 0.f;
}

bool scopeCaptureRead(int slotId, uint64_t captureId, float rate, int count, bool triggered, SignalWindow& out, int minimum) {
	const auto* bank = scopeSlot(slotId);
	return bank && bank->read(captureId, rate, count, triggered, out, minimum);
}

namespace {
struct RasterCapture {
	BasicSignalRing<kRasterCaptureCapacity> ring;
	std::atomic<uint64_t> captureId {0};
};

VideoSlotAllocator<kSignalRingSlotCount> rasterSlots;
std::unique_ptr<RasterCapture> rasterStorage[kSignalRingSlotCount];
std::atomic<RasterCapture*> rasterPublished[kSignalRingSlotCount] {};
std::atomic<uint64_t> nextRasterCaptureId {1};

RasterCapture* rasterSlot(int id) {
	return validSlot(id) ? rasterPublished[id - 1].load(std::memory_order_acquire) : nullptr;
}

template <class Read>
bool readRasterCapture(int slotId, uint64_t captureId, Read read) {
	const auto* bank = rasterSlot(slotId);
	return bank && captureId && bank->captureId.load(std::memory_order_acquire) == captureId &&
		read(bank->ring) && bank->captureId.load(std::memory_order_acquire) == captureId;
}
}  // namespace

int rasterCaptureAllocate() {
	const int id = rasterSlots.claim();
	if (id == 0) return 0;
	auto& bank = rasterStorage[id - 1];
	if (!bank) bank = std::make_unique<RasterCapture>();
	rasterPublished[id - 1].store(bank.get(), std::memory_order_release);
	return id;
}

int rasterCaptureTryAllocate() {
	// An exhausted pool already has backing storage for each slot.
	return rasterSlots.tryClaim();
}

void rasterCaptureRelease(int slotId) {
	if (auto* bank = rasterSlot(slotId)) {
		bank->captureId.store(0, std::memory_order_release);
		rasterSlots.release(slotId);
	}
}

void rasterCaptureInvalidate(int slotId) {
	if (auto* bank = rasterSlot(slotId)) bank->captureId.store(0, std::memory_order_release);
}

uint64_t rasterCaptureStart(int slotId, float rate) {
	auto* bank = rasterSlot(slotId);
	if (!bank) return 0;
	bank->captureId.store(0, std::memory_order_release);
	bank->ring.clear();
	bank->ring.setSampleRate(rate);
	const uint64_t captureId = nextRasterCaptureId.fetch_add(1, std::memory_order_relaxed);
	bank->captureId.store(captureId, std::memory_order_release);
	return captureId;
}

void rasterCapturePush(int slotId, const float* values, int64_t frame) {
	if (auto* bank = rasterSlot(slotId)) bank->ring.pushAt(values, frame);
}

bool rasterCaptureReadField(int slotId, uint64_t captureId, int lines, SignalWindow& out) {
	return readRasterCapture(slotId, captureId, [&](const auto& ring) {
		return ring.readField(out, lines);
	});
}

bool rasterCaptureReadSince(int slotId, uint64_t captureId, int64_t afterFrame, SignalWindow& out) {
	return readRasterCapture(slotId, captureId, [&](const auto& ring) {
		return ring.readSince(afterFrame, kRasterMaxBatch, out);
	});
}
