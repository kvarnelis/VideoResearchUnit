#pragma once

#include "signal_ring.hpp"
#include "video_clock.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>

// At x1 use the original complete-field read when it fits. A long field at a high
// sample rate or a slow scan needs a rolling field on the render side. The new
// scan overwrites the previous one from the top, like the slow mode of Raster.
struct BeamCapture {
	int slot = 0;
	int lines = 0;
	int slow = 0;
	int stride = 1;
	float rate = 0.f;
	int64_t last = -1;
	SignalWindow field;

	void reset() {
		slot = 0;
		rate = 0.f;
		last = -1;
		field = {};
	}

	// Called from the render thread, with a scratch window shared by all beam nodes.
	const SignalWindow* read(int id, int count, int factor, bool drive, SignalWindow& chunk, bool scanProcessor = true, bool extra = false) {
		const bool trackPhase = scanProcessor && !drive;
		const bool auxiliary = drive || extra;
		const float hz = signalRingRate(id);
		// A 1050-line field at 384 kHz exceeds the ring's single-copy limit
		// even at x1. Use the same three-sample margin as SignalRing::readField.
		if (factor <= 1 && std::floor(vclock::Clock(hz, count).samplesPerField()) + 3 <= kSignalRingMaxCopy) {
			if (signalRingReadField(id, chunk, count, auxiliary)) {
				if (slot) reset();
				return &chunk;
			}
			if (!trackPhase) {
				if (slot) reset();
				return nullptr;
			}
		}
		if (slot != id || lines != count || slow != factor || rate != hz
				|| field.channels != (auxiliary ? kYokeSignalChannels : kSignalRingChannels)
				|| (!field.sampleOffsets.empty() != trackPhase)) reset();
		if (!signalRingReadSince(id, last, kSignalRingMaxCopy, chunk, auxiliary))
			return field.valid() ? &field : nullptr;
		const vclock::Clock clock(chunk.sampleRate, count, factor);
		const double spf = clock.samplesPerField();
		if (!field.valid() || chunk.firstFrame != last + 1) {
			// Preserve every Rack sample at ordinary rates. At very long periods keep
			// the closest sample at a regular stride, up to 262144 samples/channel.
			constexpr int capacity = 1 << 18;
			stride = std::max(1, static_cast<int>(std::ceil(spf / capacity)));
			slot = id;
			lines = count;
			slow = factor;
			rate = chunk.sampleRate;
			field.sampleRate = rate / stride;
			field.channels = chunk.channels;
			field.fieldWindow = true;
			field.framePeriodSeconds = clock.fieldSeconds();
			field.length = static_cast<int>(std::ceil(spf / stride)) + 3;
			field.data.assign(static_cast<size_t>(field.length) * field.channels, 0.f);
			if (drive) field.sampleFields.assign(field.length, 0);
			if (trackPhase) field.sampleOffsets.assign(field.length, -1.0);
		}
		int i = 0;
		while (i < chunk.length) {
			const int64_t frame = chunk.firstFrame + i;
			const int64_t n = clock.fromFrame(static_cast<double>(frame)).field;
			const double start = static_cast<double>(n) * spf;
			const int64_t first = static_cast<int64_t>(std::floor(start + vclock::kSnap));
			const int64_t next = static_cast<int64_t>(std::ceil(start + spf - vclock::kSnap));
			const int end = std::min<int64_t>(chunk.length, std::max<int64_t>(i + 1, next - chunk.firstFrame));
			field.field = n;
			const double fraction = std::max(0.0, start - first) / stride;
			if (!trackPhase) field.startFraction = fraction;
			const int rem = static_cast<int>((frame - first) % stride);
			const int begin = i + (rem ? stride - rem : 0);
			const bool atStart = frame > first && frame == static_cast<int64_t>(std::ceil(start - vclock::kSnap));
			const bool haveMargin = i > 0 || (last >= 0 && last + 1 == frame);
			if (drive) {
				// Index zero serves as the interpolation margin for the new scan.
				field.sampleFields[0] = n;
				for (int j = begin; j < end; j += stride) {
					const int k = static_cast<int>((chunk.firstFrame + j - first) / stride);
					if (k >= 0 && k < field.length) field.sampleFields[k] = n;
				}
			}
			if (trackPhase) {
				if (atStart && haveMargin) field.sampleOffsets[0] = fraction;
				for (int j = begin; j < end; j += stride) {
					const int k = static_cast<int>((chunk.firstFrame + j - first) / stride);
					if (k >= 0 && k < field.length) field.sampleOffsets[k] = fraction;
				}
			}
			for (int c = 0; c < field.channels; ++c) {
				float* dst = field.data.data() + static_cast<size_t>(c) * field.length;
				const float* src = chunk.data.data() + static_cast<size_t>(c) * chunk.length;
				if (atStart && (!trackPhase || haveMargin)) {
					// Interpolation at the left edge needs the preceding audio sample.
					dst[0] = i > 0 ? src[i - 1] : (last + 1 == frame ? previous[c] : src[i]);
				}
				for (int j = begin; j < end; j += stride) {
					const int k = static_cast<int>((chunk.firstFrame + j - first) / stride);
					if (k >= 0 && k < field.length) dst[k] = src[j];
				}
				previous[c] = src[end - 1];
			}
			i = end;
		}
		last = chunk.firstFrame + chunk.length - 1;
		field.audioSeconds = (last + 1) / static_cast<double>(chunk.sampleRate);
		return &field;
	}

private:
	float previous[kYokeSignalChannels] {};
};
