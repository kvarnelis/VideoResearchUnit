#pragma once

#include <algorithm>
#include <array>
#include <cstdint>

enum class ComponentSource : int { Picture, RGB, Luma };
enum class ChromaFormat : int { Signed, Axes };

struct ColorComponentsParams {
	uint32_t wantedOutputs = 0;
	int pictureBus = 0;
	int rgbBus[3] = {};
	int componentBus[3] = {};
	ComponentSource source = ComponentSource::Picture;
	ChromaFormat chroma = ChromaFormat::Signed;
};

struct ColorDifferences {
	float luma;
	float blue;
	float red;
};

inline constexpr float kBlueDifferenceScale = 1.8556f;
inline constexpr float kRedDifferenceScale = 1.5748f;

inline float componentLuma(const std::array<float, 3>& rgb) {
	const auto [r, g, b] = rgb;
	if (r == g && g == b) return r;
	return 0.2126f * r + 0.7152f * g + 0.0722f * b;
}

inline ColorDifferences colorDifferences(const std::array<float, 3>& rgb) {
	const auto [r, g, b] = rgb;
	if (r == g && g == b) return {r, 0.f, 0.f};
	const float y = componentLuma(rgb);
	return {y, (b - y) / kBlueDifferenceScale, (r - y) / kRedDifferenceScale};
}

inline std::array<float, 3> colorFromDifferences(ColorDifferences c) {
	if (c.blue == 0.f && c.red == 0.f) return {c.luma, c.luma, c.luma};
	const float r = c.luma + kRedDifferenceScale * c.red;
	const float b = c.luma + kBlueDifferenceScale * c.blue;
	return {r, (c.luma - 0.2126f * r - 0.0722f * b) / 0.7152f, b};
}

struct ChromaAxes {
	float blueScale;
	float redScale;

	explicit ChromaAxes(float aspect)
		: blueScale(0.5f * std::min(1.f, aspect) / aspect),
		  redScale(0.5f * std::min(1.f, aspect)) {}

	ColorDifferences encode(ColorDifferences c) const {
		return {c.luma, 0.5f + blueScale * c.blue, 0.5f + redScale * c.red};
	}
	ColorDifferences decode(ColorDifferences c) const {
		return {c.luma, (c.blue - 0.5f) / blueScale, (c.red - 0.5f) / redScale};
	}
};
