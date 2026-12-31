#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>

enum class RouterMode : int { Switch, Stack };

struct RouterOutputParams {
	int controlBus = 0;
	RouterMode mode = RouterMode::Switch;
	int from = 0;
	float softness = 0.1f;
	float key = 0.1f;
};

struct VideoRouterParams {
	uint32_t wantedOutputs = 0;
	int sourceBus[4] {};
	RouterOutputParams output[2] {{}, {0, RouterMode::Switch, 1, 0.1f, 0.1f}};
};

namespace video_router {

inline int fromWithCv(float knob, float voltage) {
	const double position = std::round(static_cast<double>(knob) + voltage);
	const int wrapped = static_cast<int>(std::fmod(position, 4.0));
	return (wrapped + 4) % 4;
}

struct SourceOrder {
	std::array<int, 4> slot {};
	int count = 0;
};

inline SourceOrder sourceOrder(const int (&buses)[4], int from) {
	SourceOrder order;
	for (int i = 0; i < 4; ++i) {
		const int slot = (from + i) % 4;
		if (buses[slot]) order.slot[order.count++] = slot;
	}
	return order;
}

struct Selection {
	int first;
	int second;
	float fade;
};

inline bool isFiniteControl(float value) {
	uint32_t bits;
	static_assert(sizeof(bits) == sizeof(value));
	std::memcpy(&bits, &value, sizeof(bits));
	return (bits & 0x7f800000u) != 0x7f800000u;
}

// The bands meet at integer positions. A softness of at most one band
// means that only the nearest boundary can blend two sources at a pixel.
inline Selection select(int count, float control, double inverseSoftness) {
	if (count <= 1) return {0, 0, 0.f};
	const float safe = isFiniteControl(control) ? control : 0.f;
	const float position = count * std::clamp(safe, 0.f, 1.f);
	const int hard = std::min(static_cast<int>(position), count - 1);
	if (inverseSoftness == 0.0) return {hard, hard, 0.f};
	const int boundary = static_cast<int>(position + 0.5f);
	if (boundary == 0 || boundary >= count) return {hard, hard, 0.f};
	const double fade = (static_cast<double>(position) - boundary) * inverseSoftness + 0.5;
	if (fade <= 0.0) return {boundary - 1, boundary - 1, 0.f};
	if (fade >= 1.0) return {boundary, boundary, 0.f};
	return {boundary - 1, boundary, static_cast<float>(fade)};
}

inline float opacity(float level, float key, double inverseSoftness) {
	if (!isFiniteControl(level) || level <= key) return 0.f;
	if (inverseSoftness == 0.0) return 1.f;
	return static_cast<float>(std::min(1.0, (static_cast<double>(level) - key) * inverseSoftness));
}

} // namespace video_router
