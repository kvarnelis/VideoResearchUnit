#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

// Geometry in normalized scan space. A positive Z points at the viewer.
// Heights are in screen heights, so a turn preserves the shape on a non-square display.
namespace scan_surface {
constexpr float tau = 6.2831853071795864769f;
enum Sweep { Raster, Alternating, Rays, Rings, Spiral, XY };
enum Occlusion { Clear, Hidden, Partial };

struct Params {
	bool surface = false;
	float tilt = 0.125f, yaw = 0.f, roll = 0.f;  // turns, X then Y then Z
	float depth = 1.f, perspective = 0.55f, distance = 2.5f;
	float pivotX = 0.5f, pivotY = 0.5f, pivotZ = 0.f;
	int visibility = Clear;
	float transmission = 0.25f;
	float black = 0.f, gamma = 1.f;
	bool bipolar = false, invert = false;
	float smooth = 0.f, detail = 0.f;
	int sweep = Raster;
	float angle = 0.f;
	bool trace = false;  // sample the picture under the undeflected path
	bool patchX = false, patchY = false;

	bool hides() const {
		return visibility == Hidden || (visibility == Partial && transmission < 1.f);
	}
	bool redirected() const {
		return sweep >= Rays || angle != 0.f;
	}
	bool active() const {
		return surface || hides() || black != 0.f || gamma != 1.f || bipolar || invert
			|| smooth != 0.f || detail != 0.f || redirected() || sweep == Alternating;
	}
};

struct Profile {
	std::vector<float> values;
	std::vector<double> sum;

	static int smoothRadius(const Params& p, int n) {
		return static_cast<int>(std::round(0.06f * n * p.smooth * p.smooth));
	}
	static int fineRadius(int n) {
		return std::max(1, n / 128);
	}

	// A symmetric running sum along the sweep. TRACE rings have one copy
	// of the seam in the sum. TRACE spirals carry neighboring turns as padding.
	void shape(const Params& p, int before = 0, int after = 0) {
		const int n = static_cast<int>(values.size());
		if (!n) return;
		const float black = std::clamp(p.black, -0.5f, 0.95f);
		const float invGamma = 1.f / std::clamp(p.gamma, 0.2f, 5.f);
		for (float& x : values) {
			x = std::clamp((x - black) / (1.f - black), 0.f, 1.f);
			if (invGamma != 1.f) x = std::pow(x, invGamma);
			if (p.invert) x = 1.f - x;
			if (p.bipolar) x = 2.f * x - 1.f;
		}
		if (p.smooth <= 0.f && p.detail == 0.f) return;
		const bool circular = p.trace && p.sweep == Rings && n > 2;
		const int count = circular ? n - 1 : n;
		const int points = n - before - after;
		sum.resize(count + 1);
		sum[0] = 0.0;
		for (int i = 0; i < count; ++i) sum[i + 1] = sum[i] + values[i];
		const int radius = smoothRadius(p, points);
		const int fine = fineRadius(points);
		for (int i = before; i < count - after; ++i) {
			auto average = [&](int r) {
				const int a = std::max(0, i - r), b = std::min(count, i + r + 1);
				double total = sum[b] - sum[a];
				if (!circular) return static_cast<float>(total / (b - a));
				const int left = std::max(0, r - i);
				const int right = std::max(0, i + r + 1 - count);
				total += sum[count] - sum[count - left] + sum[right];
				return static_cast<float>(total / (2 * r + 1));
			};
			const float v = average(radius) + p.detail * (values[i] - average(fine));
			values[i] = std::clamp(v, p.bipolar ? -1.f : 0.f, 1.f);
		}
		if (circular) values.back() = values.front();
	}
};

struct Path {
	float u, v;
};

struct Projection {
	float x, y, z;
	bool visible;
};

struct View {
	const Params& p;
	const float aspect;
	float cx, sx, cy, sy, cz, sz, ca, sa;
	float lens;

	View(const Params& params, int w, int h) : p(params), aspect(static_cast<float>(w) / h) {
		cx = std::cos(tau * p.tilt); sx = std::sin(tau * p.tilt);
		cy = std::cos(tau * p.yaw); sy = std::sin(tau * p.yaw);
		cz = std::cos(tau * p.roll); sz = std::sin(tau * p.roll);
		ca = std::cos(tau * p.angle); sa = std::sin(tau * p.angle);
		lens = std::clamp(p.perspective, 0.f, 1.f) / std::max(0.4f, p.distance);
	}

	// For alternating sweeps the mesh stays in left-to-right order. The
	// caller reverses scan time on odd lines, keeping adjacent triangles aligned.
	Path path(float across, float down, int k, int lines, float dx, float dy) const {
		float u = across, v = down;
		if (p.sweep >= Rays && p.sweep <= Spiral) {
			const float turns = p.sweep == Rays ? down : across;
			const float radius = (p.sweep == Rays ? across : p.sweep == Spiral ? (k + across) / lines : down)
				* 0.5f * std::min(aspect, 1.f);
			u = 0.5f + radius * std::cos(tau * turns) / aspect;
			v = 0.5f + radius * std::sin(tau * turns);
		}
		else if (p.sweep == XY) {
			if (p.patchX) u = 0.5f + dx;
			if (p.patchY) v = 0.5f + dy;
		}
		if (p.angle != 0.f) {
			const float a = (u - 0.5f) * aspect, b = v - 0.5f;
			u = 0.5f + (a * ca - b * sa) / aspect;
			v = 0.5f + a * sa + b * ca;
		}
		return {u, v};
	}

	// Project a point about a pivot in source coordinates. z * scale is
	// affine in screen space, so the visibility pass can interpolate it.
	Projection project(Path uv, float lift, float width, float height, float offX, float offY) const {
		if (!p.surface)
			return {offX + width * uv.u, offY + height * uv.v - lift, lift, true};
		const float x = (uv.u - p.pivotX) * width * aspect, y = (uv.v - p.pivotY) * height;
		const float z = p.depth * lift - p.pivotZ;
		const float y1 = y * cx - z * sx, z1 = y * sx + z * cx;
		const float x2 = x * cy + z1 * sy, z2 = p.pivotZ + z1 * cy - x * sy;
		const float denom = 1.f - lens * z2;
		const bool visible = denom >= 1.f / 12.f;
		const float scale = 1.f / std::max(1.f / 12.f, denom);
		return {offX + p.pivotX * width + (x2 * cz - y1 * sz) * scale / aspect,
			offY + p.pivotY * height + (x2 * sz + y1 * cz) * scale, z2 * scale, visible};
	}
};

} // namespace scan_surface
