#pragma once

#include "video_clock.hpp"

#include <array>
#include <cmath>
#include <cstdint>

struct TextureParams {
	uint32_t wantedOutputs = 0;
	uint32_t seed = 1;
	uint32_t timeCell = 0, timePart = 0;
	uint32_t driftXCell = 0, driftXPart = 0;
	uint32_t driftYCell = 0, driftYPart = 0;
	float width = 0.5f, height = 0.5f;
	float soft = 1.f, color = 0.f;
	float contrast = 1.f, offset = 0.5f;
};

namespace texture_math {

constexpr double kFixedUnit = 0x1p-32;

inline double grainSize(float knob) {
	return std::pow(4320.0, knob) / 1080.0;
}

inline double timeStep(float rate) {
	return 4.0 * (std::pow(4096.0, rate) - 1.0) / 4095.0;
}

inline double driftStep(float drift, float size) {
	return static_cast<double>(drift) * std::abs(drift) * (1001.0 / 60000.0) / grainSize(size);
}

struct FieldPosition {
	int64_t lastField = -1;
	uint64_t time = 0, x = 0, y = 0;

	void advance(int64_t field, bool reset, float rate, float driftX, float driftY, float width, float height) {
		if (reset) time = x = y = 0;
		if (!reset && lastField >= 0 && field > lastField) {
			const auto elapsed = static_cast<uint64_t>(field - lastField);
			// The unsigned counters wrap the lattice. Negative steps wrap backwards.
			auto fixed = [](double step) { return static_cast<uint64_t>(std::llround(step / kFixedUnit)); };
			time += elapsed * fixed(timeStep(rate));
			x += elapsed * fixed(driftStep(driftX, width));
			y += elapsed * fixed(driftStep(driftY, height));
		}
		lastField = field;
	}

	void publish(TextureParams& p) const {
		p.timeCell = static_cast<uint32_t>(time >> 32);
		p.timePart = static_cast<uint32_t>(time);
		p.driftXCell = static_cast<uint32_t>(x >> 32);
		p.driftXPart = static_cast<uint32_t>(x);
		p.driftYCell = static_cast<uint32_t>(y >> 32);
		p.driftYPart = static_cast<uint32_t>(y);
	}
};

// The same integer mixer as Snow, addressed by lattice coordinates and a time key.
inline uint32_t mix(uint32_t h) {
	h ^= h >> 16;
	h *= 0x7FEB352Du;
	h ^= h >> 15;
	h *= 0x846CA68Bu;
	return h ^ (h >> 16);
}

inline uint32_t timeKey(uint32_t seed, uint32_t noise, uint32_t slice) {
	return mix(slice * 0x9E3779B1u + 0x7F4A7C15u + mix(4u * seed + noise));
}

inline float latticeValue(uint32_t x, uint32_t y, uint32_t key) {
	const uint32_t bits = mix(x * 0x85EBCA6Bu ^ (y + 0x165667B1u) * 0xC2B2AE35u ^ key);
	return static_cast<float>(bits >> 8) * 0x1p-24f - 0.5f;
}

inline std::array<float, 3> weights(double t, double soft) {
	const double left = soft * 0.5 * (1.0 - t) * (1.0 - t);
	const double centre = (1.0 - soft) + soft * (0.75 - (t - 0.5) * (t - 0.5));
	const double right = soft * 0.5 * t * t;
	const double inv = 1.0 / std::sqrt(left * left + centre * centre + right * right);
	return {static_cast<float>(left * inv), static_cast<float>(centre * inv), static_cast<float>(right * inv)};
}

struct AxisPoint {
	int centre;
	std::array<float, 3> w;
};

inline AxisPoint axisPoint(double position, float softness) {
	const auto whole = std::floor(position);
	return {static_cast<int>(whole), weights(position - whole, softness)};
}

} // namespace texture_math
