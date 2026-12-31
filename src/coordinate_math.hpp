#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

struct CoordinateParams {
	uint32_t wantedOutputs = 0;
	int xBus = 0;
	int yBus = 0;
	bool mirrorX = false;
	bool mirrorY = false;
	float scaleX = 1.f;
	float scaleY = 1.f;
	float rotate = 0.f;
	float offsetX = 0.f;
	float offsetY = 0.f;
};

struct CoordinateTransform {
	float cosine = 1.f;
	float sine = 0.f;
	float aspect = 1.f;
};

inline CoordinateTransform coordinateTransform(float turns, float aspect) {
	const float radians = turns * 6.2831853071795864769f;
	return {std::cos(radians), std::sin(radians), aspect};
}

inline float inverseCoordinateScale(float coordinate, float scale) {
	if (scale == 1.f) return coordinate;
	const float divisor = std::copysign(std::max(std::abs(scale), 0.001f), scale);
	return (coordinate - 0.5f) / divisor + 0.5f;
}

// To sample a picture that was mirrored, scaled, rotated and moved, walk that transform backwards.
// Subtract the screen offsets, use Rotator's output-to-source rotation with aspect-correct axes,
// divide by the signed scales about the centre, then fold into the source's right and bottom halves.
inline std::array<float, 2> coordinatePoint(float x, float y, const CoordinateParams& p,
	const CoordinateTransform& turn) {
	x -= p.offsetX;
	y -= p.offsetY;
	if (p.rotate != 0.f) {
		const float dx = (x - 0.5f) * turn.aspect;
		const float dy = y - 0.5f;
		x = (turn.cosine * dx - turn.sine * dy) / turn.aspect + 0.5f;
		y = turn.sine * dx + turn.cosine * dy + 0.5f;
	}
	x = inverseCoordinateScale(x, p.scaleX);
	y = inverseCoordinateScale(y, p.scaleY);
	if (p.mirrorX) x = 0.5f + std::abs(x - 0.5f);
	if (p.mirrorY) y = 0.5f + std::abs(y - 0.5f);
	return {x, y};
}
