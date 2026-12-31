#pragma once

#include <cmath>
#include <cstdint>

enum class FilterDirection : int { Across, Down, Both };

struct VideoFilterParams {
	uint32_t wantedOutputs = 0;
	int inputBus = 0;
	float fine = 0.15f;
	float broad = 0.5f;
	float edgeGain = 2.f;
	FilterDirection direction = FilterDirection::Both;
};

namespace video_filter {

inline float radius(float knob, int width) {
	return 0.12f * knob * knob * width;
}

inline float edgeNormalization(float radius) {
	const float half = radius * 0.5f;
	if (half < 1e-4f) return 1.f;
	const float whole = std::floor(half);
	const float fraction = half - whole;
	const float norm = 1.f / (2.f * whole + 1.f + 2.f * fraction);
	return norm * norm * ((2.f * whole + 1.f + 2.f * fraction * fraction) + (2.f * whole + 2.f * fraction));
}

} // namespace video_filter
