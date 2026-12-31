#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

enum class ChromaKeyMode : int { Red, Green, Blue, Hue };

struct ChromaKeyerParams {
	uint32_t wantedOutputs = 0;
	int frontBus = 0;
	int backBus = 0;
	ChromaKeyMode mode = ChromaKeyMode::Green;
	float hue = 1.f / 3.f;
	float tolerance = 0.25f;
	float softness = 0.10f;
	float minSaturation = 0.15f;
	bool invert = false;
};

inline float chromaHueDistance(float hue, float target) {
	float delta = std::abs(hue - target);
	if (delta >= 1.f) delta -= std::floor(delta);
	return 2.f * std::min(delta, 1.f - delta);
}

inline float chromaSelection(float distance, const ChromaKeyerParams& p) {
	if (distance <= p.tolerance) return 1.f;
	if (p.softness == 0.f) return 0.f;
	return std::clamp(1.f - (distance - p.tolerance) / p.softness, 0.f, 1.f);
}

inline float chromaDominance(const std::array<float, 3>& rgb, float peak, int channel) {
	const float primary = rgb[channel];
	const float next = std::max(rgb[(channel + 1) % 3], rgb[(channel + 2) % 3]);
	// A distance above one is outside the selection range. The caller treats ties as ineligible.
	return primary > next ? next / peak : 2.f;
}

inline float chromaComposite(float front, float back, float matte) {
	if (matte == 0.f) return front;
	if (matte == 1.f) return back;
	return (1.f - matte) * front + matte * back;
}
