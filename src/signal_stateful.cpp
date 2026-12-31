#include "video_graph_renderer.hpp"
#include "render_pool.hpp"
#include "color_components_math.hpp"

#include <cstring>

VideoGraphRenderer::Status VideoGraphRenderer::renderWaveformSamplerOutputs(int owner, SignalStore& store,
	uint32_t mask, int width, int height, int depth) {
	using namespace waveform_sampler;
	const auto& p = store.node.waveformSampler;
	auto& cache = store.waveform;
	if (!store.ready) {
		if (!p.captureId) {
			cache.owner = 0;
			cache.capture = 0;
			cache.samples.clear();
		}
		else if (cache.owner != p.ownerId || cache.capture != p.captureId || cache.samples.size() < 2) {
			cache.lastUse = passId;
			uint64_t copied = 0;
			if (readWaveform(p.storeSlotId, p.ownerId, p.captureId, cache.samples, &copied)) {
				cache.owner = p.ownerId;
				cache.capture = copied;
			}
			else if (cache.owner != p.ownerId || !cache.capture || cache.samples.size() < 2) {
				return videoBusIncarnation(owner) != store.incarnation ? Status::Empty : Status::Contended;
			}
		}
		store.operands = {};
		const std::array<SignalOperand, 2> routes{{
			{p.coordXBus, SignalRead::Luma}, {p.coordYBus, SignalRead::Luma}
		}};
		const Status status = renderOperands(owner, routes, width, height, depth, store.operands);
		if (status != Status::Ok) return status;
	}
	float* outputs[2]{};
	for (int i = 0; i < 2; ++i) {
		if (mask & (1u << i)) {
			auto& frame = store.out[i].frame;
			frame.begin(width, height, 1);
			outputs[i] = frame.plane(0);
		}
	}
	const size_t pixels = static_cast<size_t>(width) * height;
	if (!p.captureId) {
		for (float* out : outputs)
			if (out) std::fill_n(out, pixels, 0.f);
		return Status::Ok;
	}

	cache.lastUse = passId;
	const float* samples = cache.samples.data();
	const int length = static_cast<int>(cache.samples.size());
	const float scale = scaleMultiplier(p.scale);
	const float inverseMin = 1.f / std::min(width, height);
	const float edge = 1.5f * inverseMin;
	const float halfWidth = std::max(edge, 0.005f);
	const float* xMap = store.operands[0].c[0];
	const float* yMap = store.operands[1].c[0];
	const auto valueAt = [&](float u) {
		return p.offset + p.gain * lookup(samples, length, u * scale + p.phase, p.edge, p.stepInterp);
	};
	const bool across = p.axis == WaveformAxis::Across;
	const bool down = p.axis == WaveformAxis::Down;

	if (!xMap && !yMap && (across || down)) {
		const int count = across ? width : height;
		std::vector<float> profile(static_cast<size_t>(count));
		for (int i = 0; i < count; ++i) profile[i] = valueAt((i + 0.5f) / count);
		if (outputs[0] && across)
			std::transform(profile.begin(), profile.end(), outputs[0], storeSignal);
		render_pool::parallelSpan(static_cast<size_t>(height), 8u, [&](size_t first, size_t last) {
			for (size_t y = first; y < last; ++y) {
				const size_t row = y * width;
				const float acrossHeight = 1.f - (y + 0.5f) / height;
				if (outputs[0]) {
					if (!across) std::fill_n(outputs[0] + row, width, storeSignal(profile[y]));
					else if (y != 0) std::copy_n(outputs[0], width, outputs[0] + row);
				}
				if (outputs[1]) {
					for (int x = 0; x < width; ++x) {
						const float distance = across ? profile[x] - acrossHeight : profile[y] - (x + 0.5f) / width;
						outputs[1][row + x] = storeSignal(contour(p.contour, distance, edge, halfWidth));
					}
				}
			}
		});
		return Status::Ok;
	}

	render_pool::parallelSpan(static_cast<size_t>(height), 8u, [&](size_t first, size_t last) {
		for (size_t y = first; y < last; ++y) {
			for (int x = 0; x < width; ++x) {
				const size_t index = y * width + x;
				const float px = xMap ? storeSignal(xMap[index]) : (x + 0.5f) / width;
				const float py = yMap ? storeSignal(yMap[index]) : (y + 0.5f) / height;
				const auto coords = axes(p.axis, px, py, width, height, 2.f * inverseMin);
				const float value = valueAt(coords.along);
				if (outputs[0]) outputs[0][index] = storeSignal(value);
				if (outputs[1]) outputs[1][index] = storeSignal(contour(p.contour, value - coords.orthogonal, edge, halfWidth));
			}
		}
	});
	return Status::Ok;
}

namespace {
struct LogicSample {
	int lo;
	int hi;
	float blend;
};

template <size_t Count>
std::array<LogicSample, Count> logicSamples(int size) {
	std::array<LogicSample, Count> samples;
	for (size_t i = 0; i < Count; ++i) {
		const float pos = std::clamp((i + 0.5f) * size / Count - 0.5f, 0.f, static_cast<float>(size - 1));
		const int lo = static_cast<int>(pos);
		samples[i] = {lo, std::min(lo + 1, size - 1), pos - lo};
	}
	return samples;
}

void sampleLogicRowBits(const SignalView& view, const std::array<LogicSample, video_logic::gridWidth>& xs,
	const LogicSample& y, int width, float threshold, uint8_t* out) {
	if (!view.channels) {
		std::fill_n(out, video_logic::gridWidth, uint8_t{0});
		return;
	}
	const size_t top = static_cast<size_t>(y.lo) * width;
	const size_t bottom = static_cast<size_t>(y.hi) * width;
	if (view.channels == 1) {
		const float* t = view.c[0] + top;
		const float* b = view.c[0] + bottom;
		for (int x = 0; x < video_logic::gridWidth; ++x) {
			const auto& sx = xs[x];
			const float first = t[sx.lo] + sx.blend * (t[sx.hi] - t[sx.lo]);
			const float second = b[sx.lo] + sx.blend * (b[sx.hi] - b[sx.lo]);
			out[x] = (first + y.blend * (second - first)) >= threshold ? 1u : 0u;
		}
		return;
	}
	const float* tr = view.c[0] + top;
	const float* tg = view.c[1] + top;
	const float* tb = view.c[2] + top;
	const float* br = view.c[0] + bottom;
	const float* bg = view.c[1] + bottom;
	const float* bb = view.c[2] + bottom;
	for (int x = 0; x < video_logic::gridWidth; ++x) {
		const auto& sx = xs[x];
		const float tl = componentLuma({tr[sx.lo], tg[sx.lo], tb[sx.lo]});
		const float trv = componentLuma({tr[sx.hi], tg[sx.hi], tb[sx.hi]});
		const float first = tl + sx.blend * (trv - tl);
		const float bl = componentLuma({br[sx.lo], bg[sx.lo], bb[sx.lo]});
		const float brv = componentLuma({br[sx.hi], bg[sx.hi], bb[sx.hi]});
		const float second = bl + sx.blend * (brv - bl);
		out[x] = (first + y.blend * (second - first)) >= threshold ? 1u : 0u;
	}
}

void fillRowLuma(const SignalView& view, size_t rowOffset, int width, float* out) {
	const float* r = view.c[0] + rowOffset;
	const float* g = view.c[1] + rowOffset;
	const float* b = view.c[2] + rowOffset;
	for (int x = 0; x < width; ++x) out[x] = componentLuma({r[x], g[x], b[x]});
}

void writeThresholdMask(const SignalView& view, size_t rowOffset, int width, float thresh, uint8_t high, uint8_t* codes) {
	if (view.channels == 0) {
		std::fill_n(codes, width, uint8_t{0});
		return;
	}
	if (view.channels == 1) {
		const float* p = view.c[0] + rowOffset;
		for (int x = 0; x < width; ++x) codes[x] = p[x] >= thresh ? high : 0;
		return;
	}
	const float* r = view.c[0] + rowOffset;
	const float* g = view.c[1] + rowOffset;
	const float* b = view.c[2] + rowOffset;
	for (int x = 0; x < width; ++x) codes[x] = componentLuma({r[x], g[x], b[x]}) >= thresh ? high : 0;
}

void orThresholdMask(const SignalView& view, size_t rowOffset, int width, float thresh, uint8_t high, uint8_t* codes) {
	if (view.channels == 0) return;
	if (view.channels == 1) {
		const float* p = view.c[0] + rowOffset;
		for (int x = 0; x < width; ++x) if (p[x] >= thresh) codes[x] |= high;
		return;
	}
	const float* r = view.c[0] + rowOffset;
	const float* g = view.c[1] + rowOffset;
	const float* b = view.c[2] + rowOffset;
	for (int x = 0; x < width; ++x) if (componentLuma({r[x], g[x], b[x]}) >= thresh) codes[x] |= high;
}

void andThresholdMask(const SignalView& view, size_t rowOffset, int width, float thresh, uint8_t* codes) {
	if (view.channels == 1) {
		const float* p = view.c[0] + rowOffset;
		for (int x = 0; x < width; ++x) if (!(p[x] >= thresh)) codes[x] = 0;
		return;
	}
	const float* r = view.c[0] + rowOffset;
	const float* g = view.c[1] + rowOffset;
	const float* b = view.c[2] + rowOffset;
	for (int x = 0; x < width; ++x) if (!(componentLuma({r[x], g[x], b[x]}) >= thresh)) codes[x] = 0;
}

void xorThresholdMask(const SignalView& view, size_t rowOffset, int width, float thresh, uint8_t high, uint8_t* codes) {
	if (view.channels == 0) return;
	if (view.channels == 1) {
		const float* p = view.c[0] + rowOffset;
		for (int x = 0; x < width; ++x) if (p[x] >= thresh) codes[x] ^= high;
		return;
	}
	const float* r = view.c[0] + rowOffset;
	const float* g = view.c[1] + rowOffset;
	const float* b = view.c[2] + rowOffset;
	for (int x = 0; x < width; ++x) if (componentLuma({r[x], g[x], b[x]}) >= thresh) codes[x] ^= high;
}

void fillStatelessRow(const VideoLogicParams& p, const SignalView& a, const SignalView& b, const SignalView& c,
	size_t rowOffset, int width, uint8_t* codes, float* lumaA, float* lumaB) {
	const float thresh = p.threshold;
	switch (p.op) {
		case LogicOp::Quant: {
			const float bias = 0.5f - thresh;
			auto quantize = [bias](float av) -> uint8_t {
				const float v = av + bias;
				if (v <= 0.f) return 0;
				if (v >= 1.f) return 7;
				return v > 0.f ? static_cast<uint8_t>(std::min(7, static_cast<int>(8.f * v))) : 0;
			};
			if (a.channels == 0) {
				std::fill_n(codes, width, quantize(0.f));
			}
			else if (a.channels == 1) {
				const float* ap = a.c[0] + rowOffset;
				for (int x = 0; x < width; ++x) codes[x] = quantize(ap[x]);
			}
			else {
				const float* r = a.c[0] + rowOffset;
				const float* g = a.c[1] + rowOffset;
				const float* bl = a.c[2] + rowOffset;
				for (int x = 0; x < width; ++x) codes[x] = quantize(componentLuma({r[x], g[x], bl[x]}));
			}
			return;
		}
		case LogicOp::Bits:
			writeThresholdMask(a, rowOffset, width, thresh, 4, codes);
			orThresholdMask(b, rowOffset, width, thresh, 2, codes);
			orThresholdMask(c, rowOffset, width, thresh, 1, codes);
			return;
		case LogicOp::And:
			if (!a.channels || !b.channels) {
				std::fill_n(codes, width, uint8_t{0});
				return;
			}
			writeThresholdMask(a, rowOffset, width, thresh, 7, codes);
			andThresholdMask(b, rowOffset, width, thresh, codes);
			return;
		case LogicOp::Or:
			writeThresholdMask(a, rowOffset, width, thresh, 7, codes);
			orThresholdMask(b, rowOffset, width, thresh, 7, codes);
			return;
		case LogicOp::Xor:
			writeThresholdMask(a, rowOffset, width, thresh, 7, codes);
			xorThresholdMask(b, rowOffset, width, thresh, 7, codes);
			return;
		case LogicOp::Not:
			if (a.channels == 0) {
				std::fill_n(codes, width, uint8_t{7});
			}
			else if (a.channels == 1) {
				const float* ap = a.c[0] + rowOffset;
				for (int x = 0; x < width; ++x) codes[x] = ap[x] >= thresh ? 0 : 7;
			}
			else {
				const float* r = a.c[0] + rowOffset;
				const float* g = a.c[1] + rowOffset;
				const float* bl = a.c[2] + rowOffset;
				for (int x = 0; x < width; ++x) codes[x] = componentLuma({r[x], g[x], bl[x]}) >= thresh ? 0 : 7;
			}
			return;
		case LogicOp::Compare: {
			const float bias = thresh - 0.5f;
			const float* ap = nullptr;
			const float* bp = nullptr;
			if (a.channels == 1) ap = a.c[0] + rowOffset;
			else if (a.channels == 3) {
				fillRowLuma(a, rowOffset, width, lumaA);
				ap = lumaA;
			}
			if (b.channels == 1) bp = b.c[0] + rowOffset;
			else if (b.channels == 3) {
				fillRowLuma(b, rowOffset, width, lumaB);
				bp = lumaB;
			}
			if (!ap && !bp) {
				std::fill_n(codes, width, static_cast<uint8_t>(0.f > bias ? 7 : 0));
			}
			else if (ap && !bp) {
				for (int x = 0; x < width; ++x) codes[x] = ap[x] - 0.f > bias ? 7 : 0;
			}
			else if (!ap && bp) {
				for (int x = 0; x < width; ++x) codes[x] = 0.f - bp[x] > bias ? 7 : 0;
			}
			else {
				for (int x = 0; x < width; ++x) codes[x] = ap[x] - bp[x] > bias ? 7 : 0;
			}
			return;
		}
		default:
			std::fill_n(codes, width, uint8_t{0});
			return;
	}
}

std::vector<int> logicCellMap(int size, int cells) {
	std::vector<int> map(static_cast<size_t>(size));
	for (int i = 0; i < size; ++i)
		map[i] = static_cast<int>(((2ll * i + 1) * cells) / (2ll * size));
	return map;
}

struct RowGroup {
	int gridRow;
	int yFirst;
	int yLast;
};

std::vector<RowGroup> logicRowGroups(const std::vector<int>& rows) {
	std::vector<RowGroup> groups;
	groups.reserve(std::min<size_t>(rows.size(), video_logic::gridHeight));
	const int height = static_cast<int>(rows.size());
	for (int y = 0; y < height;) {
		const int gy = rows[y];
		int end = y + 1;
		while (end < height && rows[end] == gy) ++end;
		groups.push_back({gy, y, end});
		y = end;
	}
	return groups;
}
}

void VideoGraphRenderer::stepVideoLogic(LogicState& state, const VideoLogicParams& p,
	const SignalView& a, const SignalView& b, int width, int height) {
	using namespace video_logic;
	const bool count = p.op == LogicOp::Count;
	const bool hasA = a.channels != 0;
	const uint8_t seed = !count && !hasA ? 1 : 0;
	const bool cold = !state.lastUse || state.clear != p.clearCounter;
	if (cold) {
		state.grid.fill(0);
		state.lanes.fill({seed, 0});
		state.framePhase = 0;
		state.field = p.clearField;
		state.clear = p.clearCounter;
	}
	const uint32_t elapsed = p.fieldCounter - state.field;
	if (!cold && !elapsed) return;
	state.field = p.fieldCounter;
	const int divide = std::clamp(p.divide, 1, 64);
	uint64_t steps = 0;
	if (p.clock == LogicClock::Frame) {
		steps = advancePhase(state.framePhase, elapsed, divide);
		if (!steps) return;
	}

	const auto xs = logicSamples<gridWidth>(width);
	const auto ys = logicSamples<gridHeight>(height);
	const bool hasB = b.channels != 0;

	if (p.clock == LogicClock::Frame) {
		render_pool::parallelSpan(static_cast<size_t>(gridHeight), 16u, [&](size_t first, size_t last) {
			uint8_t aRow[gridWidth]{};
			uint8_t bRow[gridWidth]{};
			for (size_t y = first; y < last; ++y) {
				if (hasA) sampleLogicRowBits(a, xs, ys[y], width, p.threshold, aRow);
				if (hasB) sampleLogicRowBits(b, xs, ys[y], width, p.threshold, bRow);
				uint8_t* gridRow = state.grid.data() + y * gridWidth;
				for (int x = 0; x < gridWidth; ++x)
					gridRow[x] = frameCell(gridRow[x], count, hasA, aRow[x] != 0, bRow[x] != 0, steps);
			}
		});
		return;
	}

	if (p.clock == LogicClock::Pixel && !p.carry) {
		render_pool::parallelSpan(static_cast<size_t>(gridHeight), 16u, [&](size_t first, size_t last) {
			uint8_t aRow[gridWidth]{};
			uint8_t bRow[gridWidth]{};
			for (size_t y = first; y < last; ++y) {
				if (hasA) sampleLogicRowBits(a, xs, ys[y], width, p.threshold, aRow);
				if (hasB) sampleLogicRowBits(b, xs, ys[y], width, p.threshold, bRow);
				Lane horizontal{seed, 0};
				uint8_t* gridRow = state.grid.data() + y * gridWidth;
				for (int x = 0; x < gridWidth; ++x)
					gridRow[x] = scanCell(horizontal, count, hasA, aRow[x] != 0, bRow[x] != 0, divide);
			}
		});
		return;
	}

	uint8_t aRow[gridWidth]{};
	uint8_t bRow[gridWidth]{};
	if (p.clock == LogicClock::Pixel) {
		Lane horizontal = state.lanes[0];
		for (int y = 0; y < gridHeight; ++y) {
			if (hasA) sampleLogicRowBits(a, xs, ys[y], width, p.threshold, aRow);
			if (hasB) sampleLogicRowBits(b, xs, ys[y], width, p.threshold, bRow);
			uint8_t* gridRow = state.grid.data() + y * gridWidth;
			for (int x = 0; x < gridWidth; ++x)
				gridRow[x] = scanCell(horizontal, count, hasA, aRow[x] != 0, bRow[x] != 0, divide);
		}
		state.lanes[0] = horizontal;
		return;
	}

	if (!p.carry) state.lanes.fill({seed, 0});
	for (int y = 0; y < gridHeight; ++y) {
		if (hasA) sampleLogicRowBits(a, xs, ys[y], width, p.threshold, aRow);
		if (hasB) sampleLogicRowBits(b, xs, ys[y], width, p.threshold, bRow);
		uint8_t* gridRow = state.grid.data() + y * gridWidth;
		for (int x = 0; x < gridWidth; ++x)
			gridRow[x] = scanCell(state.lanes[x], count, hasA, aRow[x] != 0, bRow[x] != 0, divide);
	}
}

VideoGraphRenderer::Status VideoGraphRenderer::renderVideoLogicOutputs(int owner, SignalStore& store,
	uint32_t mask, int width, int height, int depth) {
	using namespace video_logic;
	const auto& p = store.node.videoLogic;
	const bool stateful = p.op == LogicOp::Count || p.op == LogicOp::Shift;
	if (!store.ready) {
		const bool useB = p.op != LogicOp::Quant && p.op != LogicOp::Not;
		const std::array<SignalOperand, 3> routes{{
			{p.inputBus[0], SignalRead::Native},
			{useB ? p.inputBus[1] : 0, SignalRead::Native},
			{p.op == LogicOp::Bits ? p.inputBus[2] : 0, SignalRead::Native}
		}};
		const Status status = renderOperands(owner, routes, width, height, depth, store.operands);
		if (status != Status::Ok) return status;
		const bool hasInput = store.operands[0].channels != 0 || store.operands[1].channels != 0;
		if (stateful && hasInput) {
			if (!store.logic) store.logic = std::make_unique<LogicState>();
			stepVideoLogic(*store.logic, p, store.operands[0], store.operands[1], width, height);
			store.logic->lastUse = passId;
		}
		else {
			store.logic.reset();
		}
	}

	const int channels = p.palette == LogicPalette::Grey ? 1 : 3;
	std::array<std::array<float, 3>, 8> lut{};
	float* picture[3]{};
	float* bits[3]{};
	for (int i = 0; i < 4; ++i) {
		if (!(mask & (1u << i))) continue;
		auto& frame = store.out[i].frame;
		frame.begin(width, height, i == 0 ? channels : 1);
		if (i == 0) {
			for (int c = 0; c < channels; ++c) picture[c] = frame.plane(c);
		}
		else bits[i - 1] = frame.plane(0);
	}

	std::array<float, 8> lutR{}, lutG{}, lutB{};
	if (picture[0]) {
		for (int k = 0; k < 8; ++k) {
			auto& rgb = lut[k];
			switch (p.palette) {
				case LogicPalette::Grey: rgb[0] = k / 7.f; break;
				case LogicPalette::Rgb: rgb = {float((k >> 2) & 1), float((k >> 1) & 1), float(k & 1)}; break;
				case LogicPalette::Spectrum:
					if (k == 7) rgb = {1.f, 1.f, 1.f};
					else if (k) {
						hsvToRgb255((k - 1) / 6.f, 1.f, 1.f, rgb[0], rgb[1], rgb[2]);
						for (float& value : rgb) value /= 255.f;
					}
					break;
				case LogicPalette::Custom:
					for (int c = 0; c < 3; ++c) rgb[c] = p.customRgb[k][c] / 255.f;
					break;
			}
			if (channels == 3 && (p.hue != 0.f || p.saturation != 1.f)) {
				float h, s, v;
				rgbToHsv(rgb[0], rgb[1], rgb[2], h, s, v);
				if (s > 0.f) {
					hsvToRgb255(h + p.hue, s * p.saturation, v, rgb[0], rgb[1], rgb[2]);
					for (float& value : rgb) value /= 255.f;
				}
			}
		}
		const int cycle = p.cycle & 7;
		for (int code = 0; code < 8; ++code) {
			const auto& rgb = lut[(code + cycle) & 7];
			lutR[code] = storeSignal(rgb[0]);
			lutG[code] = storeSignal(rgb[1]);
			lutB[code] = storeSignal(rgb[2]);
		}
	}

	const bool rgbPic = picture[0] && channels == 3;
	const bool monoPic = picture[0] && channels == 1;
	const auto expandRow = [&](size_t rowOffset, const uint8_t* codes) {
		if (monoPic) {
			float* dst = picture[0] + rowOffset;
			for (int x = 0; x < width; ++x) dst[x] = lutR[codes[x]];
		}
		else if (rgbPic) {
			float* dstR = picture[0] + rowOffset;
			float* dstG = picture[1] + rowOffset;
			float* dstB = picture[2] + rowOffset;
			for (int x = 0; x < width; ++x) dstR[x] = lutR[codes[x]];
			for (int x = 0; x < width; ++x) dstG[x] = lutG[codes[x]];
			for (int x = 0; x < width; ++x) dstB[x] = lutB[codes[x]];
		}
		if (bits[0]) {
			float* dst = bits[0] + rowOffset;
			for (int x = 0; x < width; ++x) dst[x] = static_cast<float>((codes[x] >> 2) & 1u);
		}
		if (bits[1]) {
			float* dst = bits[1] + rowOffset;
			for (int x = 0; x < width; ++x) dst[x] = static_cast<float>((codes[x] >> 1) & 1u);
		}
		if (bits[2]) {
			float* dst = bits[2] + rowOffset;
			for (int x = 0; x < width; ++x) dst[x] = static_cast<float>(codes[x] & 1u);
		}
	};
	const auto copyRow = [&](size_t dstOffset, size_t srcOffset) {
		const size_t bytes = static_cast<size_t>(width) * sizeof(float);
		if (monoPic) std::memcpy(picture[0] + dstOffset, picture[0] + srcOffset, bytes);
		else if (rgbPic) {
			std::memcpy(picture[0] + dstOffset, picture[0] + srcOffset, bytes);
			std::memcpy(picture[1] + dstOffset, picture[1] + srcOffset, bytes);
			std::memcpy(picture[2] + dstOffset, picture[2] + srcOffset, bytes);
		}
		for (int b = 0; b < 3; ++b)
			if (bits[b]) std::memcpy(bits[b] + dstOffset, bits[b] + srcOffset, bytes);
	};
	const auto fillSpan = [&](size_t offset, size_t count, uint8_t code) {
		if (monoPic) std::fill_n(picture[0] + offset, count, lutR[code]);
		else if (rgbPic) {
			std::fill_n(picture[0] + offset, count, lutR[code]);
			std::fill_n(picture[1] + offset, count, lutG[code]);
			std::fill_n(picture[2] + offset, count, lutB[code]);
		}
		if (bits[0]) std::fill_n(bits[0] + offset, count, static_cast<float>((code >> 2) & 1u));
		if (bits[1]) std::fill_n(bits[1] + offset, count, static_cast<float>((code >> 1) & 1u));
		if (bits[2]) std::fill_n(bits[2] + offset, count, static_cast<float>(code & 1u));
	};

	if (!stateful) {
		const bool needLumaA = p.op == LogicOp::Compare && store.operands[0].channels == 3;
		const bool needLumaB = p.op == LogicOp::Compare && store.operands[1].channels == 3;
		render_pool::parallelSpan(static_cast<size_t>(height), 8u, [&](size_t first, size_t last) {
			uint8_t stackCodes[2048];
			std::vector<uint8_t> heapCodes;
			uint8_t* codes = stackCodes;
			if (width > 2048) {
				heapCodes.resize(static_cast<size_t>(width));
				codes = heapCodes.data();
			}
			float stackA[2048], stackB[2048];
			std::vector<float> heapA, heapB;
			float* lumaA = nullptr;
			float* lumaB = nullptr;
			if (needLumaA) {
				if (width <= 2048) lumaA = stackA;
				else {
					heapA.resize(static_cast<size_t>(width));
					lumaA = heapA.data();
				}
			}
			if (needLumaB) {
				if (width <= 2048) lumaB = stackB;
				else {
					heapB.resize(static_cast<size_t>(width));
					lumaB = heapB.data();
				}
			}
			for (size_t y = first; y < last; ++y) {
				const size_t row = y * width;
				fillStatelessRow(p, store.operands[0], store.operands[1], store.operands[2],
					row, width, codes, lumaA, lumaB);
				expandRow(row, codes);
			}
		});
		return Status::Ok;
	}

	const bool hasInput = store.operands[0].channels != 0 || store.operands[1].channels != 0;
	const int divide = std::clamp(p.divide, 1, 64);
	if (!hasInput) {
		const bool count = p.op == LogicOp::Count;
		const uint8_t seed = freeSeed(p.op, p.clock);
		if (p.clock == LogicClock::Frame) {
			const uint8_t code = p.freeCode & 7u;
			render_pool::parallelSpan(static_cast<size_t>(height), 8u, [&](size_t first, size_t last) {
				fillSpan(first * width, (last - first) * width, code);
			});
			return Status::Ok;
		}
		if (p.clock == LogicClock::Line) {
			std::array<uint8_t, gridHeight> lineCodes{};
			Lane lane = p.carry ? Lane{static_cast<uint8_t>(p.freeCode & 7u), p.freePhase} : Lane{seed, 0};
			for (int gy = 0; gy < gridHeight; ++gy)
				lineCodes[gy] = scanCell(lane, count, false, false, false, divide);
			const auto rows = logicCellMap(height, gridHeight);
			const auto groups = logicRowGroups(rows);
			render_pool::parallelSpan(groups.size(), 4u, [&](size_t first, size_t last) {
				for (size_t g = first; g < last; ++g) {
					const auto& group = groups[g];
					const size_t rowsCount = static_cast<size_t>(group.yLast - group.yFirst);
					fillSpan(static_cast<size_t>(group.yFirst) * width, rowsCount * width, lineCodes[group.gridRow]);
				}
			});
			return Status::Ok;
		}
		const auto columns = logicCellMap(width, gridWidth);
		if (!p.carry) {
			std::array<uint8_t, gridWidth> baseGrid{};
			Lane lane{seed, 0};
			for (int gx = 0; gx < gridWidth; ++gx)
				baseGrid[gx] = scanCell(lane, count, false, false, false, divide);
			std::vector<uint8_t> rowCodes(static_cast<size_t>(width));
			for (int x = 0; x < width; ++x) rowCodes[x] = baseGrid[columns[x]];
			expandRow(0, rowCodes.data());
			if (height > 1) {
				render_pool::parallelSpan(static_cast<size_t>(height - 1), 8u, [&](size_t first, size_t last) {
					for (size_t y = first + 1; y < last + 1; ++y) copyRow(y * width, 0);
				});
			}
			return Status::Ok;
		}
		const auto rows = logicCellMap(height, gridHeight);
		const auto groups = logicRowGroups(rows);
		render_pool::parallelSpan(groups.size(), 4u, [&](size_t first, size_t last) {
			std::array<uint8_t, gridWidth> gridRow{};
			uint8_t stackCodes[2048];
			std::vector<uint8_t> heapCodes;
			uint8_t* rowCodes = stackCodes;
			if (width > 2048) {
				heapCodes.resize(static_cast<size_t>(width));
				rowCodes = heapCodes.data();
			}
			for (size_t g = first; g < last; ++g) {
				const auto& group = groups[g];
				Lane lane{static_cast<uint8_t>(p.freeCode & 7u), p.freePhase};
				const uint64_t steps = advancePhase(lane.phase,
					static_cast<uint64_t>(group.gridRow) * gridWidth, divide);
				lane.code = advanceOpenCode(lane.code, count, steps);
				for (int gx = 0; gx < gridWidth; ++gx)
					gridRow[gx] = scanCell(lane, count, false, false, false, divide);
				for (int x = 0; x < width; ++x) rowCodes[x] = gridRow[columns[x]];
				const size_t base = static_cast<size_t>(group.yFirst) * width;
				expandRow(base, rowCodes);
				for (int y = group.yFirst + 1; y < group.yLast; ++y)
					copyRow(static_cast<size_t>(y) * width, base);
			}
		});
		return Status::Ok;
	}

	const auto columns = logicCellMap(width, gridWidth);
	const auto rows = logicCellMap(height, gridHeight);
	const auto groups = logicRowGroups(rows);
	render_pool::parallelSpan(groups.size(), 4u, [&](size_t first, size_t last) {
		uint8_t stackCodes[2048];
		std::vector<uint8_t> heapCodes;
		uint8_t* rowCodes = stackCodes;
		if (width > 2048) {
			heapCodes.resize(static_cast<size_t>(width));
			rowCodes = heapCodes.data();
		}
		for (size_t g = first; g < last; ++g) {
			const auto& group = groups[g];
			const uint8_t* gridRow = store.logic->grid.data() + static_cast<size_t>(group.gridRow) * gridWidth;
			for (int x = 0; x < width; ++x) rowCodes[x] = gridRow[columns[x]];
			const size_t base = static_cast<size_t>(group.yFirst) * width;
			expandRow(base, rowCodes);
			for (int y = group.yFirst + 1; y < group.yLast; ++y)
				copyRow(static_cast<size_t>(y) * width, base);
		}
	});
	return Status::Ok;
}
