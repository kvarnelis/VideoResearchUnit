#pragma once

#include "crt_beam.hpp"
#include "render_pool.hpp"

#include <algorithm>
#include <array>
#include <cmath>

// Optical controls are applied to this pass's light, before it reaches the
// phosphor. Previous frames do not shift when convergence is adjusted.
namespace beam_response {

struct Params {
	bool timed = false;
	float decay[3] {1.f, 1.f, 1.f};
	float spotX = 0.f;  // horizontal sigma, in line pitches
	float offset[3] {}; // positive is to the right, as a fraction of the screen

	bool active() const {
		return timed || spotX > 0.f || offset[0] != 0.f || offset[1] != 0.f || offset[2] != 0.f;
	}
};

// Retain the brightness calibration at 60 Hz. For example two half-duration
// exposures of the same picture add exactly as much light as one whole one.
struct Exposure {
	float keep[3] {};
	float add[3] {1.f, 1.f, 1.f};

	Exposure(const Params& p, float retention, double now, double& last) {
		const bool running = p.timed && now >= 0.0 && last >= 0.0 && now >= last;
		const double frames = running ? (now - last) * 60.0 : 1.0;
		last = p.timed ? now : -1.0;
		for (int c = 0; c < 3; ++c) {
			if (!p.timed || retention <= 0.f) {
				keep[c] = retention;
				continue;
			}
			const double base = std::pow(retention, 1.0 / std::clamp(p.decay[c], 0.25f, 4.f));
			keep[c] = static_cast<float>(std::pow(base, frames));
			add[c] = static_cast<float>((1.0 - keep[c]) / (1.0 - base));
		}
	}
};

inline crt::EnergyField& begin(crt::EnergyField& history, crt::EnergyField& scratch, const Params& p,
		float retention, double& last) {
	if (!p.active()) {
		last = -1.0;
		history.decay(retention);
		return history;
	}
	if (!scratch.matches(history.width(), history.height())) scratch.resize(history.width(), history.height());
	else scratch.clear();
	return scratch;
}

inline void finish(crt::EnergyField& history, const crt::EnergyField& light, const Params& p,
		float pitch, float retention, double now, double& last) {
	if (!p.active()) return;
	const Exposure exposure(p, retention, now, last);
	const int w = history.width(), h = history.height();
	const float sigma = std::min(8.f, p.spotX * pitch);
	const int radius = sigma > 0.01f ? static_cast<int>(std::ceil(2.5f * sigma)) : 0;
	std::array<float, 41> kernel {};
	kernel[0] = 1.f;
	if (radius) {
		float sum = 0.f;
		for (int t = -radius; t <= radius; ++t) {
			kernel[t + radius] = std::exp(-0.5f * t * t / (sigma * sigma));
			sum += kernel[t + radius];
		}
		for (float& v : kernel) v /= sum;
	}
	int offset[3];
	float frac[3];
	for (int c = 0; c < 3; ++c) {
		const float shift = -std::clamp(p.offset[c], -0.1f, 0.1f) * w;
		offset[c] = static_cast<int>(std::floor(shift));
		frac[c] = shift - offset[c];
	}
	const bool aligned = !radius && !p.offset[0] && !p.offset[1] && !p.offset[2];
	render_pool::parallelSpan(h, 8u, [&](size_t lo, size_t hi) {
		for (size_t y = lo; y < hi; ++y) {
			const float* row = light.data() + y * w * 3;
			float* dest = history.data() + y * w * 3;
			for (int x = 0; x < w; ++x) {
				for (int c = 0; c < 3; ++c) {
					const int i = 3 * x + c;
					float v = row[i];
					if (!aligned) {
						v = 0.f;
						for (int t = -radius; t <= radius; ++t) {
							const int j = x + offset[c] + t;
							const float left = j >= 0 && j < w ? row[3 * j + c] : 0.f;
							const float right = j + 1 >= 0 && j + 1 < w ? row[3 * (j + 1) + c] : 0.f;
							v += kernel[t + radius] * (left + frac[c] * (right - left));
						}
					}
					dest[i] = exposure.keep[c] * dest[i] + exposure.add[c] * v;
				}
			}
		}
	});
}

// Separate spinning-path optical finish so stationary callers use finish() unchanged.
// Rotated SPOT X blurs along the turned scanline direction (cosSpin, -sinSpin) while keeping
// screen-relative convergence shift and persistence.
inline void finishRotated(crt::EnergyField& history, const crt::EnergyField& light, const Params& p,
		float pitch, float retention, double now, double& last, float cosSpin, float sinSpin) {
	if (!p.active()) return;
	const float sigma = std::min(8.f, p.spotX * pitch);
	const int radius = sigma > 0.01f ? static_cast<int>(std::ceil(2.5f * sigma)) : 0;
	if (!radius) {
		finish(history, light, p, pitch, retention, now, last);
		return;
	}
	const Exposure exposure(p, retention, now, last);
	const int w = history.width(), h = history.height();
	std::array<float, 41> kernel {};
	float sum = 0.f;
	for (int t = -radius; t <= radius; ++t) {
		kernel[t + radius] = std::exp(-0.5f * t * t / (sigma * sigma));
		sum += kernel[t + radius];
	}
	for (float& v : kernel) v /= sum;
	float shiftX[3];
	for (int c = 0; c < 3; ++c) shiftX[c] = -std::clamp(p.offset[c], -0.1f, 0.1f) * w;
	const float* src = light.data();
	const size_t rowStride = static_cast<size_t>(w) * 3u;
	render_pool::parallelSpan(h, 8u, [&](size_t lo, size_t hi) {
		for (size_t y = lo; y < hi; ++y) {
			float* dest = history.data() + y * rowStride;
			const float fy = static_cast<float>(y);
			for (int x = 0; x < w; ++x) {
				const float fx = static_cast<float>(x);
				for (int c = 0; c < 3; ++c) {
					float v = 0.f;
					const float sx0 = fx + shiftX[c];
					for (int t = -radius; t <= radius; ++t) {
						const float px = sx0 + static_cast<float>(t) * cosSpin;
						const float py = fy - static_cast<float>(t) * sinSpin;
						const int ix = static_cast<int>(std::floor(px));
						const int iy = static_cast<int>(std::floor(py));
						const float ax = px - static_cast<float>(ix);
						const float ay = py - static_cast<float>(iy);
						auto sampleAt = [&](int sx, int sy) -> float {
							if (sx < 0 || sx >= w || sy < 0 || sy >= h) return 0.f;
							return src[static_cast<size_t>(sy) * rowStride + static_cast<size_t>(sx) * 3u + c];
						};
						const float top = sampleAt(ix, iy) * (1.f - ax) + sampleAt(ix + 1, iy) * ax;
						const float bot = sampleAt(ix, iy + 1) * (1.f - ax) + sampleAt(ix + 1, iy + 1) * ax;
						v += kernel[t + radius] * (top + ay * (bot - top));
					}
					const int i = 3 * x + c;
					dest[i] = exposure.keep[c] * dest[i] + exposure.add[c] * v;
				}
			}
		}
	});
}

}  // namespace beam_response
