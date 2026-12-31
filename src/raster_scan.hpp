#pragma once
// The raster rule shared by Video Probe's SCAN mode (picture -> signal) and Raster (VRU-29, signal -> picture).
// See docs/architecture.md, "Raster rule". No Rack types.
//
// One audio sample is one place in the picture, taken from the video clock (src/video_clock.hpp): its line, and how
// far along the line it is. The sample stands for a cell: the whole of the line's row band, and across the line the
// stretch from halfway back to the previous sample to halfway on to the next. The first sample of a line reaches back to
// the left edge and the last reaches on to the right edge, so the cells of a line tile it with no gap and no overlap.
// Video Probe reads the picture's average over that cell; Raster paints that cell with the sample's value.
//
// Resolution is what the line rate gives: a line lasts 63.55 us, so there are 3.05 samples to a line at 48 kHz (2.80 at
// 44.1 kHz, 6.10 at 96 kHz) whatever LINES is. LINES sets how many lines a picture has, so the number of samples a
// picture gets is about (LINES + 22.5) x 3.05 at 48 kHz, 22.5 of those lines being the flyback, which carries no picture.
#include "signal_ring.hpp"
#include "video_clock.hpp"
#include "video_engine.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace raster_scan {

constexpr int kMinLines = 16;
constexpr int kMaxLines = 600;
constexpr int kDefaultLines = vclock::kDefaultLines;

inline int clampLines(float v) {
	if (!(v == v)) return kDefaultLines;
	return std::clamp(static_cast<int>(std::lround(v)), kMinLines, kMaxLines);
}

// Samples in one line at this sample rate (the line rate is fixed; LINES does not change it).
inline double samplesPerLine(double sampleRate) { return sampleRate / vclock::kLineRateHz; }
// Samples in one picture of `lines` visible lines, flyback included.
inline double samplesPerPicture(double sampleRate, int lines) { return vclock::Clock(sampleRate, lines).samplesPerField(); }

struct Cell {
	bool visible = false;   // false in the flyback, which has no picture
	int line = 0;           // 0 for the top line
	int64_t field = 0;      // the picture (of the slow clock) this sample is in
	double u = 0.0;         // the sample's own position along the line, 0 to 1
	double u0 = 0.0, u1 = 1.0;   // the cell's edges along the line
};

// `clock` is the plain clock, or the slow one (vclock::Clock(rate, lines, K)): then a cell is K times wider in time and
// a picture is K fields long, and nothing else changes.
inline Cell cellAt(const vclock::Clock& clock, int64_t frame) {
	const vclock::VideoTime t = clock.fromFrame(static_cast<double>(frame));
	const vclock::VideoTime prev = clock.fromFrame(static_cast<double>(frame - 1));
	const vclock::VideoTime next = clock.fromFrame(static_cast<double>(frame + 1));
	const double du = 1.0 / clock.samplesPerLine();
	Cell c;
	c.visible = t.visible;
	c.line = t.line;
	c.field = t.field;
	c.u = t.linePhase;
	const bool first = prev.field != t.field || prev.line != t.line;
	const bool last = next.field != t.field || next.line != t.line;
	c.u0 = first ? 0.0 : std::max(0.0, t.linePhase - du * 0.5);
	c.u1 = last ? 1.0 : std::min(1.0, t.linePhase + du * 0.5);
	return c;
}

// First pixel (of n) whose centre is at or past `edge` (0 to 1 across the picture). The pixels between two edges are
// firstPixel(a) to firstPixel(b) - 1; the same edge from both sides gives the same pixel, so cells leave no gap.
inline int firstPixel(double edge, int n) {
	return std::clamp(static_cast<int>(std::ceil(edge * n - 0.5 - 1e-9)), 0, n);
}

// A ring value (volts / 10) to a brightness 0..1: 0 V is black, 10 V is white, anything outside clips.
inline float norm(float v) {
	if (!(v == v)) return 0.f;
	return std::clamp(v, 0.f, 1.f);
}

// The renderer keeps one picture and the immediately preceding sample per Raster bus.
struct Held {
	std::vector<unsigned char> pic;
	int width = 0, height = 0;
	uint64_t captureId = 0;
	int64_t lastFrame = INT64_MIN;
	Cell previous;
	std::array<float, 3> previousRgb {};
	double previousX = 0.0, previousY = 0.0;
};

inline void clearPicture(Held& h) {
	h.pic.assign(static_cast<size_t>(h.width) * h.height * 4, 0);
	for (size_t i = 3; i < h.pic.size(); i += 4) h.pic[i] = 255;
}

inline void prepare(Held& h, int width, int height, uint64_t captureId) {
	if (h.width == width && h.height == height && h.captureId == captureId) return;
	h.width = width;
	h.height = height;
	h.captureId = captureId;
	h.lastFrame = INT64_MIN;
	clearPicture(h);
}

inline void paintSince(Held& h, int width, int height, const SignalWindow& window, const RasterParams& p) {
	prepare(h, width, height, p.captureId);
	if (!window.valid() || window.channels < 3 || width < 1 || height < 1) return;
	const int lines = std::max(p.lines, 1);
	const vclock::Clock clock(window.sampleRate, lines, std::max(p.slow, 1));
	const bool placed = p.xPlaced || p.yPlaced;
	const int dotW = std::max(1, static_cast<int>(std::lround(width / 160.0)));
	const int dotH = std::max(1, static_cast<int>(std::lround(height / 120.0)));

	auto put = [&](int x, int y, const std::array<float, 3>& rgb) {
		if (x < 0 || y < 0 || x >= width || y >= height) return;
		unsigned char* pixel = &h.pic[(static_cast<size_t>(y) * width + x) * 4];
		for (int ch = 0; ch < 3; ++ch) pixel[ch] = static_cast<unsigned char>(std::lround(rgb[ch] * 255.f));
	};
	auto stamp = [&](double cx, double cy, int xa, int xb, int ya, int yb, float grey) {
		if (xa == xb) {
			xa = std::clamp(static_cast<int>(std::floor(cx - dotW * 0.5 + 0.5)), 1 - dotW, width - 1);
			xb = xa + dotW;
		}
		if (ya == yb) {
			ya = std::clamp(static_cast<int>(std::floor(cy - dotH * 0.5 + 0.5)), 1 - dotH, height - 1);
			yb = ya + dotH;
		}
		for (int y = ya; y < yb; ++y)
			for (int x = xa; x < xb; ++x) put(x, y, {grey, grey, grey});
	};

	for (int i = 0; i < window.length; ++i) {
		const int64_t frame = window.firstFrame + i;
		const Cell c = cellAt(clock, frame);
		if (window.fieldWindow && window.field != c.field) continue;
		const bool adjacent = h.lastFrame != INT64_MIN && frame == h.lastFrame + 1;
		const bool sameField = adjacent && c.field == h.previous.field;
		const bool sameLine = sameField && c.line == h.previous.line && c.visible == h.previous.visible;
		if (!adjacent || (placed && !sameField)) clearPicture(h);
		h.lastFrame = frame;

		std::array<float, 3> rgb {};
		for (int ch = 0; ch < 3; ++ch) rgb[ch] = norm(window.data[static_cast<size_t>(ch) * window.length + i]);
		const int ya = firstPixel(static_cast<double>(c.line) / lines, height);
		const int yb = firstPixel(static_cast<double>(c.line + 1) / lines, height);
		if (!placed && c.visible) {
			const bool join = p.join && sameLine && c.u > h.previous.u;
			// Initially extend each sample to the cell's right edge. When its next
			// neighbour arrives, repaint that half along with the next cell's left
			// half. The result is independent of where a render pass split the line.
			const double left = join ? h.previous.u : c.u0;
			for (int x = firstPixel(left, width); x < firstPixel(c.u1, width); ++x) {
				std::array<float, 3> colour = rgb;
				const double u = (x + 0.5) / width;
				if (join && u < c.u) {
					const float f = static_cast<float>((u - h.previous.u) / (c.u - h.previous.u));
					for (int ch = 0; ch < 3; ++ch) colour[ch] = h.previousRgb[ch] + (rgb[ch] - h.previousRgb[ch]) * f;
				}
				for (int y = ya; y < yb; ++y) put(x, y, colour);
			}
		}
		else if (placed && (p.yPlaced || c.visible)) {
			const auto position = [&](int ch) {
				const float value = window.data[static_cast<size_t>(ch) * window.length + i];
				return value == value ? std::clamp(value, -.5f, .5f) : 0.f;
			};
			const double cx = (p.xPlaced ? position(0) + 0.5 : c.u) * width;
			const double cy = (p.yPlaced ? 0.5 - position(1) : (c.line + 0.5) / lines) * height;
			const int xa = p.xPlaced || p.join ? 0 : firstPixel(c.u0, width);
			const int xb = p.xPlaced || p.join ? 0 : firstPixel(c.u1, width);
			const int top = p.yPlaced ? 0 : ya;
			const int bottom = p.yPlaced ? 0 : yb;
			if (p.join && sameField && ((p.xPlaced && p.yPlaced) || sameLine)) {
				const double dx = cx - h.previousX, dy = cy - h.previousY;
				const int steps = static_cast<int>(std::ceil(std::max(std::fabs(dx), std::fabs(dy))));
				for (int k = 1; k < steps; ++k) {
					const double f = static_cast<double>(k) / steps;
					stamp(h.previousX + dx * f, h.previousY + dy * f, xa, xb, top, bottom, rgb[2]);
				}
			}
			stamp(cx, cy, xa, xb, top, bottom, rgb[2]);
			h.previousX = cx;
			h.previousY = cy;
		}
		h.previous = c;
		h.previousRgb = rgb;
	}
}

}  // namespace raster_scan
