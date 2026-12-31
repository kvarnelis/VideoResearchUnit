#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>

enum class BandOutput : int { Picture, Mask };

struct BandSeparatorParams {
	uint32_t wantedOutputs = 0;
	int inputBus = 0;
	float low = 1.f / 3.f;
	float high = 2.f / 3.f;
	float softness = 0.08f;
	BandOutput output = BandOutput::Picture;
};

inline float finiteBandLuma(float luma) {
	uint32_t bits;
	static_assert(sizeof(bits) == sizeof(luma));
	std::memcpy(&bits, &luma, sizeof(bits));
	return (bits & 0x7f800000u) == 0x7f800000u ? 0.f : luma;
}

struct BandThresholds {
	float low;
	float high;
	// A positive subnormal softness still needs a finite reciprocal at the boundary.
	double inverseSoftness;

	explicit BandThresholds(const BandSeparatorParams& p)
		: low(std::min(p.low, p.high)), high(std::max(p.low, p.high)),
		  inverseSoftness(p.softness > 0.f ? 1.0 / p.softness : 0.0) {}

	float transition(float luma, float boundary) const {
		luma = finiteBandLuma(luma);
		if (inverseSoftness == 0.0) return luma >= boundary ? 1.f : 0.f;
		return static_cast<float>(std::clamp((luma - boundary) * inverseSoftness + 0.5, 0.0, 1.0));
	}
};

struct BandWeights {
	float dark;
	float middle;
	float light;
};

inline BandWeights bandWeights(float luma, const BandThresholds& thresholds) {
	const float low = thresholds.transition(luma, thresholds.low);
	const float high = thresholds.transition(luma, thresholds.high);
	return {1.f - low, low - high, high};
}
