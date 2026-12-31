#pragma once

#include "waveform_store.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

enum class WaveformCaptureMode : int { Free, Trig, Hold };
enum class WaveformAxis : int { Across, Down, Radial, Angle };
enum class WaveformEdge : int { Wrap, Clamp, Mirror };
enum class WaveformContour : int { Fill, Line, Signed };

struct WaveformSamplerParams {
	uint32_t wantedOutputs = 0;
	int coordXBus = 0;
	int coordYBus = 0;
	int storeSlotId = 0;
	uint64_t ownerId = 0;
	uint64_t captureId = 0;
	WaveformAxis axis = WaveformAxis::Across;
	WaveformEdge edge = WaveformEdge::Wrap;
	WaveformContour contour = WaveformContour::Fill;
	float scale = 0.f;
	float phase = 0.f;
	float gain = 0.5f;
	float offset = 0.5f;
	bool stepInterp = false;
};

namespace waveform_sampler {

inline double lengthMilliseconds(float normalized) {
	return 0.5 * std::pow(400.0, normalized);
}

inline int captureSamples(float normalized, float sampleRate) {
	const double length = lengthMilliseconds(normalized) * sampleRate / 1000.0;
	return static_cast<int>(std::lround(std::clamp(length, 2.0, static_cast<double>(kWaveformMaxSamples))));
}

inline float scaleMultiplier(float exponent) {
	return std::exp2(exponent);
}

inline float finiteOrZero(float value) {
	uint32_t bits;
	std::memcpy(&bits, &value, sizeof(bits));
	return (bits & 0x7f800000u) == 0x7f800000u ? 0.f : value;
}

inline float wrap(float pos) {
	const float fraction = pos - std::floor(pos);
	return fraction >= 0.f && fraction < 1.f ? fraction : 0.f;
}

inline float lookup(const float* samples, int n, float pos, WaveformEdge edge, bool step) {
	pos = finiteOrZero(pos);
	if (edge == WaveformEdge::Wrap) pos = wrap(pos);
	else if (edge == WaveformEdge::Mirror) {
		const float t = pos - 2.f * std::floor(pos * 0.5f);
		pos = std::clamp(t <= 1.f ? t : 2.f - t, 0.f, 1.f);
	}
	else pos = std::clamp(pos, 0.f, 1.f);

	if (step) return samples[std::min(n - 1, static_cast<int>(pos * n))];
	if (edge == WaveformEdge::Wrap) {
		const float f = pos * n;
		const int i = static_cast<int>(f);
		const int left = i == n ? 0 : i;
		const int right = left + 1 == n ? 0 : left + 1;
		return samples[left] + (samples[right] - samples[left]) * (f - i);
	}
	const float f = pos * (n - 1);
	const int left = std::min(n - 2, static_cast<int>(f));
	return samples[left] + (samples[left + 1] - samples[left]) * (f - left);
}

struct Axes {
	float along;
	float orthogonal;
};

inline Axes axes(WaveformAxis axis, float x, float y, int width, int height, float inverseRadius) {
	if (axis == WaveformAxis::Across) return {x, 1.f - y};
	if (axis == WaveformAxis::Down) return {y, x};
	const float dx = (x - 0.5f) * width;
	const float dy = (y - 0.5f) * height;
	const float radius = std::sqrt(dx * dx + dy * dy) * inverseRadius;
	if (axis == WaveformAxis::Radial) return {radius, 0.5f};
	constexpr float tau = 6.2831853071795864769f;
	return {wrap(std::atan2(dy, dx) / tau), radius};
}

inline float contour(WaveformContour mode, float distance, float edge, float halfWidth) {
	switch (mode) {
		case WaveformContour::Fill: return std::clamp(distance / edge + 0.5f, 0.f, 1.f);
		case WaveformContour::Line: return std::clamp(1.f - std::abs(distance) / halfWidth, 0.f, 1.f);
		case WaveformContour::Signed: return distance;
	}
	return 0.f;
}

} // namespace waveform_sampler
