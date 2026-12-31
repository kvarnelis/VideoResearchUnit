#include "crt_beam.hpp"

#include "render_pool.hpp"
#include <algorithm>
#include <cmath>
#include <vector>

namespace crt {

namespace {
constexpr float kStepPx = 1.f;      // path sampling step: one sample per pixel of beam travel
constexpr int kMaxSteps = 4096;     // a single path never needs more samples than this
// A Round spot is wide, so its path is sampled every two sigma instead of every pixel. Gaussians that
// far apart still sum to an even line (ripple about 1.4 percent), and a wide spot costs far less.
constexpr float kRoundStepSigmas = 2.f;

void splat(EnergyField& field, const BeamSpot& spot, float px, float py, const float rgb[3], int rowLo, int rowHi) {
	const int width = field.width();
	const int height = field.height();
	const float fx = std::floor(px);
	const float fy = std::floor(py);
	const int ix = static_cast<int>(fx);
	const int iy = static_cast<int>(fy);
	const int top = std::max(rowLo, 0);
	const int bottom = std::min(rowHi, height);
	const int row0 = iy + spot.first();
	const int t0 = std::max(0, top - row0);
	const int t1 = std::min(spot.taps(), bottom - row0);
	if (t0 >= t1 || ix + 1 < 0 || ix >= width) {
		return;
	}
	const float ax = px - fx;
	const float ax0 = 1.f - ax;
	const int phase = std::clamp(static_cast<int>((py - fy) * BeamSpot::kPhases + 0.5f), 0, BeamSpot::kPhases);
	const float* __restrict__ w = spot.weights(phase);
	const float r0 = rgb[0], r1 = rgb[1], r2 = rgb[2];
	const size_t rowStride = static_cast<size_t>(width) * 3u;
	float* __restrict__ base = field.data();

	if (ix >= 0 && ix + 1 < width) {
		float* __restrict__ p = base + static_cast<size_t>(row0 + t0) * rowStride + static_cast<size_t>(ix) * 3u;
		for (int t = t0; t < t1; ++t) {
			const float wr = w[t];
			const float wc0 = ax0 * wr;
			const float wc1 = ax * wr;
			p[0] += wc0 * r0;
			p[1] += wc0 * r1;
			p[2] += wc0 * r2;
			p[3] += wc1 * r0;
			p[4] += wc1 * r1;
			p[5] += wc1 * r2;
			p += rowStride;
		}
		return;
	}
	for (int t = t0; t < t1; ++t) {
		const int row = row0 + t;
		const float wr = w[t];
		if (ix >= 0 && ix < width) {
			const float wc = ax0 * wr;
			float* p = base + static_cast<size_t>(row) * rowStride + static_cast<size_t>(ix) * 3u;
			p[0] += wc * r0;
			p[1] += wc * r1;
			p[2] += wc * r2;
		}
		if (ix + 1 >= 0 && ix + 1 < width) {
			const float wc = ax * wr;
			float* p = base + static_cast<size_t>(row) * rowStride + static_cast<size_t>(ix + 1) * 3u;
			p[0] += wc * r0;
			p[1] += wc * r1;
			p[2] += wc * r2;
		}
	}
}

// The Round spot: the row weights are also used along the columns, with the column phase.
void splatRound(EnergyField& field, const BeamSpot& spot, float px, float py, const float rgb[3], int rowLo, int rowHi) {
	const int width = field.width();
	const int height = field.height();
	const float fx = std::floor(px);
	const float fy = std::floor(py);
	const int ix = static_cast<int>(fx);
	const int iy = static_cast<int>(fy);
	const int taps = spot.taps();
	const int colStart = ix + spot.first();
	// Taps whose column is inside the field: [u0, u1).
	const int u0 = std::max(0, -colStart);
	const int u1 = std::min(taps, width - colStart);
	if (u0 >= u1) {
		return;
	}
	const int top = std::max(rowLo, 0);
	const int bottom = std::min(rowHi, height);
	const int row0 = iy + spot.first();
	const int t0 = std::max(0, top - row0);
	const int t1 = std::min(taps, bottom - row0);
	if (t0 >= t1) {
		return;
	}
	const int phaseX = std::clamp(static_cast<int>((px - fx) * BeamSpot::kPhases + 0.5f), 0, BeamSpot::kPhases);
	const int phaseY = std::clamp(static_cast<int>((py - fy) * BeamSpot::kPhases + 0.5f), 0, BeamSpot::kPhases);
	const float* __restrict__ wx = spot.weights(phaseX);
	const float* __restrict__ wy = spot.weights(phaseY);
	const float r0 = rgb[0], r1 = rgb[1], r2 = rgb[2];
	const size_t rowStride = static_cast<size_t>(width) * 3u;
	float* __restrict__ rowPtr = field.data() + static_cast<size_t>(row0 + t0) * rowStride + static_cast<size_t>(colStart + u0) * 3u;

	for (int t = t0; t < t1; ++t) {
		const float wr = wy[t];
		float* __restrict__ p = rowPtr;
		for (int u = u0; u < u1; ++u) {
			const float w = wr * wx[u];
			p[0] += w * r0;
			p[1] += w * r1;
			p[2] += w * r2;
			p += 3;
		}
		rowPtr += rowStride;
	}
}

// Rotated Row spot: precomputed sparse taps per sub-pixel phase, Gaussian across the turned
// scanline and linear/narrow along it.
void splatRotated(EnergyField& field, const RotatedBeamSpot& spot, float px, float py, const float rgb[3], int rowLo, int rowHi) {
	const int width = field.width();
	const int height = field.height();
	const float fx = std::floor(px);
	const float fy = std::floor(py);
	const int ix = static_cast<int>(fx);
	const int iy = static_cast<int>(fy);
	const int top = std::max(rowLo, 0);
	const int bottom = std::min(rowHi, height);
	if (iy + spot.maxDy() < top || iy + spot.minDy() >= bottom ||
			ix + spot.maxDx() < 0 || ix + spot.minDx() >= width) {
		return;
	}
	const int phaseX = std::clamp(static_cast<int>((px - fx) * RotatedBeamSpot::kPhases + 0.5f), 0, RotatedBeamSpot::kPhases);
	const int phaseY = std::clamp(static_cast<int>((py - fy) * RotatedBeamSpot::kPhases + 0.5f), 0, RotatedBeamSpot::kPhases);
	const RotatedBeamSpot::Tap* __restrict__ tap = spot.tapsBegin(phaseX, phaseY);
	const RotatedBeamSpot::Tap* __restrict__ end = spot.tapsEnd(phaseX, phaseY);
	const float r0 = rgb[0], r1 = rgb[1], r2 = rgb[2];
	const ptrdiff_t rowStride = static_cast<ptrdiff_t>(width) * 3;
	float* __restrict__ base = field.data();

	if (iy + spot.minDy() >= top && iy + spot.maxDy() < bottom &&
			ix + spot.minDx() >= 0 && ix + spot.maxDx() < width) {
		float* __restrict__ origin = base + static_cast<ptrdiff_t>(iy) * rowStride + static_cast<ptrdiff_t>(ix) * 3;
		for (; tap < end; ++tap) {
			const float w = tap->w;
			float* __restrict__ p = origin + static_cast<ptrdiff_t>(tap->dy) * rowStride + static_cast<ptrdiff_t>(tap->dx) * 3;
			p[0] += w * r0;
			p[1] += w * r1;
			p[2] += w * r2;
		}
		return;
	}
	for (; tap < end; ++tap) {
		const int row = iy + tap->dy;
		const int col = ix + tap->dx;
		if (row < top || row >= bottom || col < 0 || col >= width) {
			continue;
		}
		const float w = tap->w;
		float* __restrict__ p = base + static_cast<ptrdiff_t>(row) * rowStride + static_cast<ptrdiff_t>(col) * 3;
		p[0] += w * r0;
		p[1] += w * r1;
		p[2] += w * r2;
	}
}

// 1 - exp(-s) on [0, kMax], tabulated so the per-pixel tone map is a lookup.
struct ToneLut {
	static constexpr int kSteps = 4096;
	static constexpr float kMax = 16.f;
	float value[kSteps + 1];

	ToneLut() {
		for (int i = 0; i <= kSteps; ++i) {
			value[i] = 1.f - std::exp(-kMax * static_cast<float>(i) / static_cast<float>(kSteps));
		}
	}
	float at(float s) const {
		if (s <= 0.f) {
			return 0.f;
		}
		if (s >= kMax) {
			return 1.f;
		}
		const float f = s * (static_cast<float>(kSteps) / kMax);
		const int i = static_cast<int>(f);
		const float frac = f - static_cast<float>(i);
		return value[i] + (value[i + 1] - value[i]) * frac;
	}
};

const ToneLut& toneLut() {
	static const ToneLut lut;
	return lut;
}
}  // namespace

// ---- EnergyField ----

void EnergyField::resize(int width, int height) {
	ensureSize(width, height);
	clear();
}

void EnergyField::ensureSize(int width, int height) {
	width_ = std::max(0, width);
	height_ = std::max(0, height);
	rgb_.resize(static_cast<size_t>(width_) * static_cast<size_t>(height_) * 3u);
}

void EnergyField::clear() {
	float* data = rgb_.data();
	render_pool::parallelSpan(rgb_.size(), 3u * 32768u, [data](size_t begin, size_t end) {
		std::fill(data + begin, data + end, 0.f);
	});
}

void EnergyField::clearRows(int rowLo, int rowHi) {
	const int top = std::max(rowLo, 0);
	const int bottom = std::min(rowHi, height_);
	if (top >= bottom || width_ <= 0) {
		return;
	}
	const size_t rowFloats = static_cast<size_t>(width_) * 3u;
	std::fill(rgb_.data() + static_cast<size_t>(top) * rowFloats, rgb_.data() + static_cast<size_t>(bottom) * rowFloats, 0.f);
}

void EnergyField::decay(float retain) {
	float* data = rgb_.data();
	render_pool::parallelSpan(rgb_.size(), 3u * 32768u, [data, retain](size_t begin, size_t end) {
		for (size_t i = begin; i < end; ++i) {
			data[i] *= retain;
		}
	});
}

// ---- BeamSpot ----

BeamSpot::BeamSpot(float sigmaPx, Shape shape) : sigma_(std::max(0.f, sigmaPx)), shape_(shape) {
	if (sigma_ <= 0.f) {
		// Linear: rows iy and iy + 1, weights (1 - f) and f.
		first_ = 0;
		taps_ = 2;
		reach_ = 1;
		for (int p = 0; p <= kPhases; ++p) {
			const float f = static_cast<float>(p) / static_cast<float>(kPhases);
			weights_[p][0] = 1.f - f;
			weights_[p][1] = f;
		}
		return;
	}
	// Gaussian across the stroke. A Row spot is cut at about two sigma (at least one row either side);
	// a Round spot at two and a half, because it is wide enough for the cut to show.
	const bool round = shape == Shape::Round;
	const int radius = round ? std::clamp(static_cast<int>(std::ceil(2.5f * sigma_)), 1, kMaxRoundRadius)
	                         : std::clamp(static_cast<int>(std::ceil(2.f * sigma_)), 1, kMaxRowRadius);
	first_ = -radius;
	taps_ = 2 * radius + 1;
	reach_ = radius;
	for (int p = 0; p <= kPhases; ++p) {
		const float f = static_cast<float>(p) / static_cast<float>(kPhases);
		float sum = 0.f;
		for (int j = 0; j < taps_; ++j) {
			const float d = static_cast<float>(first_ + j) - f;  // row offset from the beam position
			const float w = std::exp(-(d * d) / (2.f * sigma_ * sigma_));
			weights_[p][j] = w;
			sum += w;
		}
		// Normalised, so a deposit adds its full energy whatever the spot size.
		for (int j = 0; j < taps_; ++j) {
			weights_[p][j] /= sum;
		}
	}
}

RotatedBeamSpot::RotatedBeamSpot(float sigmaPx, float cosAngle, float sinAngle) {
	const float sigma = std::max(0.f, sigmaPx);
	constexpr int kMaxRotRadius = 6;
	const int radiusPerp = sigma > 0.f ? std::clamp(static_cast<int>(std::ceil(2.f * sigma)), 1, kMaxRotRadius) : 1;
	const float rCut = static_cast<float>(radiusPerp) + 0.5f;
	// At cardinal angles (0, 90, 180, 270 deg), a 1-px linear tent along the scanline matches
	// Shape::Row identically and partitions unity on the pixel grid. At oblique angles (30, 45 deg),
	// smoothly blend to a narrow Gaussian (sigma 0.55 px) along the scanline to suppress diagonal
	// lattice beat while staying continuous through angle zero.
	const float oblique = std::min(1.f, 2.f * std::abs(2.f * cosAngle * sinAngle));
	constexpr float kParSigma = 0.55f;
	constexpr float kInv2ParSigmaSq = 1.f / (2.f * kParSigma * kParSigma);
	const float rPar = oblique > 0.f ? 1.5f : 1.f;
	const int rx = static_cast<int>(std::ceil(rCut * std::abs(sinAngle) + rPar * std::abs(cosAngle))) + 1;
	const int ry = static_cast<int>(std::ceil(rCut * std::abs(cosAngle) + rPar * std::abs(sinAngle))) + 1;
	reach_ = std::max(rx, ry);

	const float inv2SigmaSq = sigma > 0.f ? 1.f / (2.f * sigma * sigma) : 0.f;
	taps_.reserve(static_cast<size_t>((kPhases + 1) * (kPhases + 1)) * static_cast<size_t>(2 * radiusPerp + 2) * 3u);
	minDx_ = rx;
	maxDx_ = -rx;
	minDy_ = ry;
	maxDy_ = -ry;

	int phaseIdx = 0;
	for (int py = 0; py <= kPhases; ++py) {
		const float fy = static_cast<float>(py) / static_cast<float>(kPhases);
		for (int px = 0; px <= kPhases; ++px) {
			const float fx = static_cast<float>(px) / static_cast<float>(kPhases);
			offset_[static_cast<size_t>(phaseIdx)] = static_cast<uint16_t>(taps_.size());
			const size_t start = taps_.size();
			float sum = 0.f;
			for (int dy = -ry; dy <= ry; ++dy) {
				const float ddy = static_cast<float>(dy) - fy;
				for (int dx = -rx; dx <= rx; ++dx) {
					const float ddx = static_cast<float>(dx) - fx;
					// Unit vector along the turned scanline is (cos, -sin); across is (sin, cos).
					const float dPar = ddx * cosAngle - ddy * sinAngle;
					const float ap = std::abs(dPar);
					if (ap >= rPar) {
						continue;
					}
					const float dPerp = ddx * sinAngle + ddy * cosAngle;
					const float aq = std::abs(dPerp);
					if (aq > rCut) {
						continue;
					}
					const float wTent = std::max(0.f, 1.f - ap);
					const float wPar = oblique > 0.f
						? (1.f - oblique) * wTent + oblique * std::exp(-(dPar * dPar) * kInv2ParSigmaSq)
						: wTent;
					const float wPerp = sigma > 0.f ? std::exp(-(dPerp * dPerp) * inv2SigmaSq) : std::max(0.f, 1.f - aq);
					const float w = wPar * wPerp;
					if (w > 1e-5f) {
						taps_.push_back({static_cast<int8_t>(dx), static_cast<int8_t>(dy), w});
						sum += w;
						minDx_ = std::min(minDx_, dx);
						maxDx_ = std::max(maxDx_, dx);
						minDy_ = std::min(minDy_, dy);
						maxDy_ = std::max(maxDy_, dy);
					}
				}
			}
			if (sum > 0.f) {
				const float invSum = 1.f / sum;
				for (size_t i = start; i < taps_.size(); ++i) {
					taps_[i].w *= invSum;
				}
			}
			++phaseIdx;
		}
	}
	offset_[static_cast<size_t>(phaseIdx)] = static_cast<uint16_t>(taps_.size());
	if (taps_.empty()) {
		minDx_ = maxDx_ = minDy_ = maxDy_ = 0;
	}
}

void depositPathRotated(EnergyField& field, const RotatedBeamSpot& spot, float x0, float y0, float x1, float y1, const float rgb[3], float energy, int rowLo, int rowHi) {
	if (field.empty() || !(energy > 0.f) || !(rgb[0] > 0.f || rgb[1] > 0.f || rgb[2] > 0.f)) {
		return;
	}
	const float dx = x1 - x0;
	const float dy = y1 - y0;
	const float lenSq = dx * dx + dy * dy;
	if (lenSq <= kStepPx * kStepPx) {
		const float weighted[3] = {rgb[0] * energy, rgb[1] * energy, rgb[2] * energy};
		splatRotated(field, spot, x0 + dx * 0.5f, y0 + dy * 0.5f, weighted, rowLo, rowHi);
		return;
	}
	const float length = std::sqrt(lenSq);
	const int steps = std::clamp(static_cast<int>(std::ceil(length / kStepPx)), 1, kMaxSteps);
	const float each = energy / static_cast<float>(steps);
	const float weighted[3] = {rgb[0] * each, rgb[1] * each, rgb[2] * each};
	for (int s = 0; s < steps; ++s) {
		const float t = (static_cast<float>(s) + 0.5f) / static_cast<float>(steps);
		splatRotated(field, spot, x0 + dx * t, y0 + dy * t, weighted, rowLo, rowHi);
	}
}

// ---- Path deposit ----

void depositPath(EnergyField& field, const BeamSpot& spot, float x0, float y0, float x1, float y1, const float rgb[3], float energy, int rowLo, int rowHi) {
	if (field.empty() || !(energy > 0.f) || !(rgb[0] > 0.f || rgb[1] > 0.f || rgb[2] > 0.f)) {
		return;
	}
	const float dx = x1 - x0;
	const float dy = y1 - y0;
	const bool round = spot.shape() == BeamSpot::Shape::Round;
	const float stepPx = round ? std::max(kStepPx, kRoundStepSigmas * spot.sigma()) : kStepPx;
	const float lenSq = dx * dx + dy * dy;
	// Fast path for the common 1-step segment (length <= stepPx): avoids sqrt, ceil and two divisions while
	// producing the exact same midpoint (x0 + dx * 0.5f, y0 + dy * 0.5f) and energy.
	if (lenSq <= stepPx * stepPx) {
		const float weighted[3] = {rgb[0] * energy, rgb[1] * energy, rgb[2] * energy};
		if (round) {
			splatRound(field, spot, x0 + dx * 0.5f, y0 + dy * 0.5f, weighted, rowLo, rowHi);
		}
		else {
			splat(field, spot, x0 + dx * 0.5f, y0 + dy * 0.5f, weighted, rowLo, rowHi);
		}
		return;
	}
	const float length = std::sqrt(lenSq);
	const int steps = std::clamp(static_cast<int>(std::ceil(length / stepPx)), 1, kMaxSteps);
	const float each = energy / static_cast<float>(steps);
	const float weighted[3] = {rgb[0] * each, rgb[1] * each, rgb[2] * each};
	if (round) {
		for (int s = 0; s < steps; ++s) {
			const float t = (static_cast<float>(s) + 0.5f) / static_cast<float>(steps);
			splatRound(field, spot, x0 + dx * t, y0 + dy * t, weighted, rowLo, rowHi);
		}
	}
	else {
		for (int s = 0; s < steps; ++s) {
			const float t = (static_cast<float>(s) + 0.5f) / static_cast<float>(steps);
			splat(field, spot, x0 + dx * t, y0 + dy * t, weighted, rowLo, rowHi);
		}
	}
}

// ---- Glow ----

// The plugin is built with -funsafe-math-optimizations, which lets the compiler add a run of floats in any order.
// Inside a block that starts with this, sums are added in the order written, so a picture does not depend on how
// the loop around them happens to be compiled. (Clang only; other compilers ignore it.)
#if defined(__clang__)
#define VRU_FP_KEEP_ORDER _Pragma("clang fp reassociate(off)")
#else
#define VRU_FP_KEEP_ORDER
#endif

namespace {
constexpr int kGlowDown = 4;
constexpr int kGlowRadius = 2;
}  // namespace

Glow::CellTap Glow::tapFor(int p, int cells) {
	const float f = std::clamp((static_cast<float>(p) + 0.5f) / static_cast<float>(kGlowDown) - 0.5f, 0.f, static_cast<float>(cells - 1));
	const int lo = static_cast<int>(f);
	return CellTap {lo, std::min(lo + 1, cells - 1), f - static_cast<float>(lo)};
}

void Glow::compute(const EnergyField& energy, float amount) {
	const int width = energy.width();
	const int height = energy.height();
	fieldBuilt_ = false;
	if (amount <= 0.0001f || energy.empty()) {
		active_ = false;
		field_.clear();
		return;
	}
	constexpr int kDown = kGlowDown;
	constexpr int kRadius = kGlowRadius;
	const int sw = std::max(1, (width + kDown - 1) / kDown);
	const int sh = std::max(1, (height + kDown - 1) / kDown);
	const size_t smallCount = static_cast<size_t>(sw) * static_cast<size_t>(sh) * 3u;
	// Every float of both is written below before it is read, so neither is zeroed first.
	small_.resize(smallCount);
	temp_.resize(smallCount);
	width_ = width;
	height_ = height;
	sw_ = sw;
	sh_ = sh;
	gain_ = amount * 4.f;
	active_ = true;

	const float* src = energy.data();
	float* small = small_.data();
	float* temp = temp_.data();
	// Cell rows are independent. A cell adds its pixels in the order it always did (row by row, left to right,
	// starting from zero), in three local sums, and divides by its own count: the last row or column can cover
	// fewer than kDown pixels.
	const size_t srcRowFloats = static_cast<size_t>(width) * 3u;
	render_pool::parallelSpan(static_cast<size_t>(sh), 16u, [&](size_t cellBegin, size_t cellEnd) {
		VRU_FP_KEEP_ORDER
		for (size_t cy = cellBegin; cy < cellEnd; ++cy) {
			const int y0 = static_cast<int>(cy) * kDown;
			const int rows = std::min(kDown, height - y0);
			float* cells = small + cy * static_cast<size_t>(sw) * 3u;
			const int fullCols = width / kDown;
			if (rows == kDown) {
				const float* r0 = src + static_cast<size_t>(y0 + 0) * srcRowFloats;
				const float* r1 = src + static_cast<size_t>(y0 + 1) * srcRowFloats;
				const float* r2 = src + static_cast<size_t>(y0 + 2) * srcRowFloats;
				const float* r3 = src + static_cast<size_t>(y0 + 3) * srcRowFloats;
				constexpr float norm16 = 1.f / 16.f;
				for (int cx = 0; cx < fullCols; ++cx) {
					const size_t o = static_cast<size_t>(cx) * 12u;
					float sum0 = 0.f, sum1 = 0.f, sum2 = 0.f;
					const float* rp[4] = {r0 + o, r1 + o, r2 + o, r3 + o};
					for (int r = 0; r < 4; ++r) {
						const float* px = rp[r];
						sum0 += px[0]; sum1 += px[1]; sum2 += px[2];
						sum0 += px[3]; sum1 += px[4]; sum2 += px[5];
						sum0 += px[6]; sum1 += px[7]; sum2 += px[8];
						sum0 += px[9]; sum1 += px[10]; sum2 += px[11];
					}
					cells[0] = sum0 * norm16;
					cells[1] = sum1 * norm16;
					cells[2] = sum2 * norm16;
					cells += 3;
				}
				for (int cx = fullCols; cx < sw; ++cx) {
					const int x0 = cx * kDown;
					const int cols = std::min(kDown, width - x0);
					float sum0 = 0.f, sum1 = 0.f, sum2 = 0.f;
					for (int r = 0; r < rows; ++r) {
						const float* px = src + (static_cast<size_t>(y0 + r) * static_cast<size_t>(width) + static_cast<size_t>(x0)) * 3u;
						for (int c = 0; c < cols; ++c) {
							sum0 += px[0]; sum1 += px[1]; sum2 += px[2];
							px += 3;
						}
					}
					const float norm = 1.f / static_cast<float>(rows * cols);
					cells[0] = sum0 * norm;
					cells[1] = sum1 * norm;
					cells[2] = sum2 * norm;
					cells += 3;
				}
			}
			else {
				for (int cx = 0; cx < sw; ++cx) {
					const int x0 = cx * kDown;
					const int cols = std::min(kDown, width - x0);
					float sum0 = 0.f, sum1 = 0.f, sum2 = 0.f;
					for (int r = 0; r < rows; ++r) {
						const float* px = src + (static_cast<size_t>(y0 + r) * static_cast<size_t>(width) + static_cast<size_t>(x0)) * 3u;
						for (int c = 0; c < cols; ++c) {
							sum0 += px[0]; sum1 += px[1]; sum2 += px[2];
							px += 3;
						}
					}
					const float norm = 1.f / static_cast<float>(rows * cols);
					cells[0] = sum0 * norm;
					cells[1] = sum1 * norm;
					cells[2] = sum2 * norm;
					cells += 3;
				}
			}
		}
	});

	// Box blur, horizontal then vertical, twice over. Two passes per axis make a triangular kernel,
	// which fades out with no hard outer edge. One pass would leave a square halo around each stroke.
	// Each pass writes rows that depend only on the pass before, so its rows go to the pool.
	const float boxNorm = 1.f / static_cast<float>(2 * kRadius + 1);
	const size_t rowFloats = static_cast<size_t>(sw) * 3u;
	for (int pass = 0; pass < 2; ++pass) {
		render_pool::parallelSpan(static_cast<size_t>(sh), 32u, [&](size_t rowBegin, size_t rowEnd) {
			VRU_FP_KEEP_ORDER
			for (size_t y = rowBegin; y < rowEnd; ++y) {
				const float* __restrict__ in = small + y * rowFloats;
				float* __restrict__ out = temp + y * rowFloats;
				const int innerBegin = std::min(kRadius, sw);
				const int innerEnd = std::max(innerBegin, sw - kRadius);
				for (int x = 0; x < innerBegin; ++x) {
					for (int c = 0; c < 3; ++c) {
						float sum = 0.f;
						for (int k = -kRadius; k <= kRadius; ++k) {
							const int xx = std::clamp(x + k, 0, sw - 1);
							sum += in[static_cast<size_t>(xx) * 3u + static_cast<size_t>(c)];
						}
						out[static_cast<size_t>(x) * 3u + static_cast<size_t>(c)] = sum * boxNorm;
					}
				}
				for (int x = innerBegin; x < innerEnd; ++x) {
					const float* p = in + static_cast<size_t>(x - 2) * 3u;
					float* d = out + static_cast<size_t>(x) * 3u;
					for (int c = 0; c < 3; ++c) {
						d[c] = (p[c] + p[3 + c] + p[6 + c] + p[9 + c] + p[12 + c]) * boxNorm;
					}
				}
				for (int x = innerEnd; x < sw; ++x) {
					for (int c = 0; c < 3; ++c) {
						float sum = 0.f;
						for (int k = -kRadius; k <= kRadius; ++k) {
							const int xx = std::clamp(x + k, 0, sw - 1);
							sum += in[static_cast<size_t>(xx) * 3u + static_cast<size_t>(c)];
						}
						out[static_cast<size_t>(x) * 3u + static_cast<size_t>(c)] = sum * boxNorm;
					}
				}
			}
		});
		render_pool::parallelSpan(static_cast<size_t>(sh), 32u, [&](size_t rowBegin, size_t rowEnd) {
			VRU_FP_KEEP_ORDER
			for (size_t y = rowBegin; y < rowEnd; ++y) {
				const int iy = static_cast<int>(y);
				const float* __restrict__ r0 = temp + static_cast<size_t>(std::clamp(iy - 2, 0, sh - 1)) * rowFloats;
				const float* __restrict__ r1 = temp + static_cast<size_t>(std::clamp(iy - 1, 0, sh - 1)) * rowFloats;
				const float* __restrict__ r2 = temp + static_cast<size_t>(iy) * rowFloats;
				const float* __restrict__ r3 = temp + static_cast<size_t>(std::clamp(iy + 1, 0, sh - 1)) * rowFloats;
				const float* __restrict__ r4 = temp + static_cast<size_t>(std::clamp(iy + 2, 0, sh - 1)) * rowFloats;
				float* __restrict__ out = small + y * rowFloats;
				for (size_t i = 0; i < rowFloats; ++i) {
					out[i] = (r0[i] + r1[i] + r2[i] + r3[i] + r4[i]) * boxNorm;
				}
			}
		});
	}

	// Where each column reads the cells: bilinear between cell centres, so the glow has no 4-pixel steps. Pixels
	// past the outermost cell centres hold the edge value.
	columns_.resize(static_cast<size_t>(width));
	for (int x = 0; x < width; ++x) {
		columns_[static_cast<size_t>(x)] = tapFor(x, sw);
	}
}

void Glow::row(int y, float* out, float* cellRow) const {
	// A row interpolated between two rows of cells, then each pixel between two of its cells.
	const size_t rowFloats = static_cast<size_t>(sw_) * 3u;
	const CellTap row = tapFor(y, sh_);
	const float* lo = small_.data() + static_cast<size_t>(row.lo) * rowFloats;
	const float* hi = small_.data() + static_cast<size_t>(row.hi) * rowFloats;
	for (size_t i = 0; i < rowFloats; ++i) {
		cellRow[i] = lo[i] + (hi[i] - lo[i]) * row.t;
	}
	const CellTap* cols = columns_.data();
	const float gain = gain_;
	for (int x = 0; x < width_; ++x) {
		const CellTap& col = cols[x];
		const float* a = cellRow + static_cast<size_t>(col.lo) * 3u;
		const float* b = cellRow + static_cast<size_t>(col.hi) * 3u;
		for (int c = 0; c < 3; ++c) {
			*out++ = (a[c] + (b[c] - a[c]) * col.t) * gain;
		}
	}
}

const float* Glow::data() const {
	if (!active_) {
		return nullptr;
	}
	if (!fieldBuilt_) {
		field_.resize(static_cast<size_t>(width_) * static_cast<size_t>(height_) * 3u);
		std::vector<float> cellRow(cellRowFloats());
		for (int y = 0; y < height_; ++y) {
			row(y, field_.data() + static_cast<size_t>(y) * rowFloats(), cellRow.data());
		}
		fieldBuilt_ = true;
	}
	return field_.data();
}

// ---- Tone map ----

namespace {
// Rows [rowBegin, rowEnd) of the picture: energy plus glow through the curve, handed to `store` a channel at a time.
// The glow row is worked out into a buffer of this thread's own and added from there.
template <bool kWithGlow, class StorePixel>
void toneMapRowsImpl(const EnergyField& energy, const Glow* glow, float k, size_t rowBegin, size_t rowEnd, const StorePixel& storePixel) {
	const ToneLut& lut = toneLut();
	const size_t width = static_cast<size_t>(energy.width());
	const float* __restrict__ e = energy.data();
	thread_local std::vector<float> glowRow;
	thread_local std::vector<float> cellRow;
	if constexpr (kWithGlow) {
		glowRow.resize(glow->rowFloats());
		cellRow.resize(glow->cellRowFloats());
	}
	for (size_t y = rowBegin; y < rowEnd; ++y) {
		if constexpr (kWithGlow) {
			glow->row(static_cast<int>(y), glowRow.data(), cellRow.data());
		}
		const float* __restrict__ g = kWithGlow ? glowRow.data() : nullptr;
		const size_t first = y * width;
		const float* __restrict__ er = e + first * 3u;
		for (size_t x = 0; x < width; ++x) {
			float v0 = er[x * 3u + 0u];
			float v1 = er[x * 3u + 1u];
			float v2 = er[x * 3u + 2u];
			if constexpr (kWithGlow) {
				v0 += g[x * 3u + 0u];
				v1 += g[x * 3u + 1u];
				v2 += g[x * 3u + 2u];
			}
			storePixel((first + x) * 4u, lut.at(k * v0), lut.at(k * v1), lut.at(k * v2));
		}
	}
}

template <class StorePixel>
void toneMapRows(const EnergyField& energy, const Glow* glow, float k, size_t rowBegin, size_t rowEnd, const StorePixel& storePixel) {
	if (glow != nullptr && glow->active()) {
		toneMapRowsImpl<true>(energy, glow, k, rowBegin, rowEnd, storePixel);
	}
	else {
		toneMapRowsImpl<false>(energy, glow, k, rowBegin, rowEnd, storePixel);
	}
}
}  // namespace

void toneMap(const EnergyField& energy, const Glow* glow, float k, unsigned char* rgba) {
	render_pool::parallelSpan(static_cast<size_t>(energy.height()), 16u, [&](size_t rowBegin, size_t rowEnd) {
		toneMapRows(energy, glow, k, rowBegin, rowEnd, [rgba](size_t p, float r, float g, float b) {
			rgba[p + 0u] = static_cast<unsigned char>(std::clamp(r * 255.f + 0.5f, 0.f, 255.f));
			rgba[p + 1u] = static_cast<unsigned char>(std::clamp(g * 255.f + 0.5f, 0.f, 255.f));
			rgba[p + 2u] = static_cast<unsigned char>(std::clamp(b * 255.f + 0.5f, 0.f, 255.f));
			rgba[p + 3u] = 255;
		});
	});
}

// The same curve into a float picture (0..255 units, alpha 255): no rounding, so a faint trail keeps its fraction of a level.
void toneMapF(const EnergyField& energy, const Glow* glow, float k, float* rgba) {
	render_pool::parallelSpan(static_cast<size_t>(energy.height()), 16u, [&](size_t rowBegin, size_t rowEnd) {
		toneMapRows(energy, glow, k, rowBegin, rowEnd, [rgba](size_t p, float r, float g, float b) {
			rgba[p + 0u] = std::clamp(r * 255.f, 0.f, 255.f);
			rgba[p + 1u] = std::clamp(g * 255.f, 0.f, 255.f);
			rgba[p + 2u] = std::clamp(b * 255.f, 0.f, 255.f);
			rgba[p + 3u] = 255.f;
		});
	});
}

// ---- CoilFilter ----

void CoilFilter::setCutoff(float hz, float sampleRate) {
	if (hz == cutoff_ && sampleRate == rate_) {
		return;
	}
	cutoff_ = hz;
	rate_ = sampleRate;
	if (!(hz > 0.f) || !(sampleRate > 0.f)) {
		coefficient_ = 1.f;
		return;
	}
	const float a = 1.f - std::exp(-2.f * 3.14159265358979323846f * hz / sampleRate);
	coefficient_ = std::clamp(a, 0.f, 1.f);
}

}  // namespace crt
