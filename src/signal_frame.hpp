#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

class VideoFrame;

constexpr float kSignalLimit = 1024.f;

struct SignalFrame {
	int width = 0;
	int height = 0;
	int channels = 0;
	std::vector<float> v;

	void begin(int w, int h, int ch) {
		width = w;
		height = h;
		channels = ch;
		v.resize(static_cast<size_t>(w) * h * ch);
	}
	float* plane(int c) { return v.data() + static_cast<size_t>(c) * width * height; }
	const float* plane(int c) const { return v.data() + static_cast<size_t>(c) * width * height; }
};

// These planes are borrowed until the pass ends. A mono view repeats its one plane.
struct SignalView {
	const float* c[3] {};
	int channels = 0;
	bool fromSignal = false;
	size_t pixels = 0;
};

enum class SignalRead { Luma, Native };

struct SignalOperand {
	int busId;
	SignalRead read;
};

inline float storeSignal(float value) {
	uint32_t bits;
	static_assert(sizeof(bits) == sizeof(value));
	std::memcpy(&bits, &value, sizeof(bits));
	const uint32_t magnitude = bits & 0x7fffffffu;
	if (magnitude > 0x7f800000u) return 0.f;  // NaN, even with the release maths flags.
	if (magnitude > 0x44800000u) return (bits >> 31) ? -kSignalLimit : kSignalLimit;
	return value;
}

void signalToPicture(const SignalFrame& signal, bool asFloat, VideoFrame& out);
void signalToPicture(SignalView, int width, int height, bool asFloat, VideoFrame& out);
void pictureToLuma(const VideoFrame& picture, int w, int h, SignalFrame& out);
void pictureToColor(const VideoFrame& picture, int w, int h, SignalFrame& out);
