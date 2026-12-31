#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

enum class VideoArithmeticMode : int { Add, Subtract, Multiply, Difference, Minimum, Maximum };
enum class VideoRectify : int { Off, Half, Full };

struct VideoArithmeticParams {
	uint32_t wantedOutputs = 0;
	int aBus = 0;
	int bBus = 0;
	int gainBus = 0;
	VideoArithmeticMode mode = VideoArithmeticMode::Add;
	VideoRectify rectify = VideoRectify::Off;
	float gain = 1.f;
	float offset = 0.f;
	float gamma = 1.f;
};

inline float videoArithmeticPoint(float a, float b, float gain, const VideoArithmeticParams& p) {
	float value = 0.f;
	switch (p.mode) {
		case VideoArithmeticMode::Add: value = a + b; break;
		case VideoArithmeticMode::Subtract: value = a - b; break;
		case VideoArithmeticMode::Multiply: value = a * b; break;
		case VideoArithmeticMode::Difference: value = std::abs(a - b); break;
		case VideoArithmeticMode::Minimum: value = std::min(a, b); break;
		case VideoArithmeticMode::Maximum: value = std::max(a, b); break;
	}
	value = value * (p.gain * gain) + p.offset;
	if (p.rectify == VideoRectify::Half) value = std::max(value, 0.f);
	if (p.rectify == VideoRectify::Full) value = std::abs(value);
	if (p.gamma != 1.f) value = std::copysign(std::pow(std::abs(value), p.gamma), value);
	return value;
}
