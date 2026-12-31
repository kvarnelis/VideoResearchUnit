#include "video_graph_renderer.hpp"
#include "color_components_math.hpp"
#include "render_pool.hpp"
#include "focus_filter.hpp"

#include <limits>

namespace {

struct TextureColumn {
	std::array<float, 3> weight;
	std::array<size_t, 3> slot {};
};

constexpr int textureRowCount = 3;

} // namespace

VideoGraphRenderer::Status VideoGraphRenderer::renderTextureOutputs(int, SignalStore& store, uint32_t mask,
		int width, int height, int) {
	using namespace texture_math;
	const auto& p = store.node.texture;
	const bool color = (mask & 1u) && p.color > 0.f;
	float* bus[3] {};
	float* a = nullptr;
	float* b = nullptr;
	if (mask & 1u) {
		auto& frame = store.out[0].frame;
		frame.begin(width, height, color ? 3 : 1);
		for (int c = 0; c < frame.channels; ++c) bus[c] = frame.plane(c);
	}
	if (mask & 2u) {
		auto& frame = store.out[1].frame;
		frame.begin(width, height, 1);
		a = frame.plane(0);
	}
	if (mask & 4u) {
		auto& frame = store.out[2].frame;
		frame.begin(width, height, 1);
		b = frame.plane(0);
	}
	const float grayMix = 1.f - p.color;
	const float colorScale = 1.f / std::sqrt(grayMix * grayMix + p.color * p.color);
	const bool needed[3] = {bus[0] || a, color || b, color};
	const auto timeWeight = weights(static_cast<double>(p.timePart) * kFixedUnit, 1.0);
	std::array<std::array<uint32_t, 3>, 3> keys {};
	for (uint32_t noise = 0; noise < keys.size(); ++noise)
		for (uint32_t t = 0; t < 3; ++t)
			keys[noise][t] = timeKey(p.seed, noise, p.timeCell + t - 1u);

	const double xStep = 1.0 / (height * grainSize(p.width));
	const double yStep = 1.0 / (height * grainSize(p.height));
	const double xDrift = static_cast<double>(p.driftXPart) * kFixedUnit;
	const double yDrift = static_cast<double>(p.driftYPart) * kFixedUnit;
	std::vector<TextureColumn> pictureColumns(width);
	std::vector<int> latticeColumns;
	latticeColumns.reserve(static_cast<size_t>(width) * 3);
	for (int x = 0; x < width; ++x) {
		const auto point = axisPoint((x + 0.5 - width * 0.5) * xStep - xDrift, p.soft);
		auto& column = pictureColumns[x];
		column.weight = point.w;
		for (int tap = 0; tap < 3; ++tap) {
			if (point.w[tap] == 0.f) continue;
			const int cell = point.centre + tap - 1;
			size_t slot = latticeColumns.size();
			while (slot > 0 && latticeColumns[slot - 1] >= cell) --slot;
			if (slot == latticeColumns.size()) latticeColumns.push_back(cell);
			column.slot[tap] = slot;
		}
	}

	const size_t columns = latticeColumns.size();
	render_pool::parallelSpan(static_cast<size_t>(height), 24, [&](size_t begin, size_t end) {
		using Noises = std::array<float, 3>;
		std::vector<Noises> rows((textureRowCount + 1) * columns);
		auto* vertical = rows.data() + textureRowCount * columns;
		std::array<int, textureRowCount> rowCell;
		rowCell.fill(std::numeric_limits<int>::min());
		for (size_t y = begin; y < end; ++y) {
			const auto point = axisPoint((static_cast<double>(y) + 0.5 - height * 0.5) * yStep - yDrift, p.soft);
			const Noises* samples[textureRowCount] {};
			for (int tap = 0; tap < textureRowCount; ++tap) {
				const int cell = point.centre + tap - 1;
				// Use the local signed index for the cache so crossing the wrapped lattice seam
				// never maps two of the three neighbouring rows to the same slot.
				const int slot = (cell % textureRowCount + textureRowCount) % textureRowCount;
				auto* values = rows.data() + slot * columns;
				samples[tap] = values;
				if (rowCell[slot] == cell) continue;
				rowCell[slot] = cell;
				const uint32_t iy = static_cast<uint32_t>(cell) - p.driftYCell;
				for (size_t col = 0; col < columns; ++col) {
					const uint32_t ix = static_cast<uint32_t>(latticeColumns[col]) - p.driftXCell;
					for (int n = 0; n < 3; ++n) {
						if (!needed[n]) continue;
						const auto& key = keys[n];
						values[col][n] = timeWeight[0] * latticeValue(ix, iy, key[0]) +
							timeWeight[1] * latticeValue(ix, iy, key[1]) + timeWeight[2] * latticeValue(ix, iy, key[2]);
					}
				}
			}
			for (size_t col = 0; col < columns; ++col) {
				for (int n = 0; n < 3; ++n) {
					vertical[col][n] = point.w[0] * samples[0][col][n] +
						point.w[1] * samples[1][col][n] + point.w[2] * samples[2][col][n];
				}
			}
			for (int x = 0; x < width; ++x) {
				const auto& col = pictureColumns[x];
				const auto& left = vertical[col.slot[0]];
				const auto& centre = vertical[col.slot[1]];
				const auto& right = vertical[col.slot[2]];
				const size_t index = y * width + x;
				auto noise = [&](int n) {
					return col.weight[0] * left[n] + col.weight[1] * centre[n] + col.weight[2] * right[n];
				};
				const float n0 = noise(0);
				const float red = storeSignal(p.offset + p.contrast * n0);
				if (a) a[index] = red;
				if (bus[0]) bus[0][index] = red;
				if (!color && !b) continue;
				const float n1 = noise(1);
				if (b) b[index] = storeSignal(p.offset + p.contrast * n1);
				if (color) {
					bus[1][index] = storeSignal(p.offset + p.contrast * ((grayMix * n0 + p.color * n1) * colorScale));
					bus[2][index] = storeSignal(p.offset + p.contrast * ((grayMix * n0 + p.color * noise(2)) * colorScale));
				}
			}
		}
	});
	return Status::Ok;
}

namespace {

float routerSample(const SignalView& view, int channel, size_t index) {
	return view.channels ? view.c[channel][index] : 0.f;
}

float routerLuma(const SignalView& view, size_t index) {
	if (view.channels != 3) return routerSample(view, 0, index);
	return componentLuma({view.c[0][index], view.c[1][index], view.c[2][index]});
}

void drawRouterOutput(const RouterOutputParams& p, const video_router::SourceOrder& order, const float* control,
		const SignalView* views, int width, int height, SignalFrame& result) {
	int channels = 1;
	std::array<SignalView, 4> sources;
	for (int i = 0; i < order.count; ++i) {
		sources[i] = views[order.slot[i]];
		channels = std::max(channels, sources[i].channels);
	}
	result.begin(width, height, channels);
	const size_t pixels = static_cast<size_t>(width) * height;
	const double inverseSoftness = p.softness > 0.f ? 1.0 / p.softness : 0.0;
	float* destination[3] {result.plane(0), channels == 3 ? result.plane(1) : nullptr,
		channels == 3 ? result.plane(2) : nullptr};

	render_pool::parallelSpan(pixels, 16 * 1024, [&](size_t begin, size_t end) {
		if (order.count <= 1) {
			for (int c = 0; c < channels; ++c) {
				if (order.count == 0 || sources[0].channels == 0) std::fill(destination[c] + begin, destination[c] + end, 0.f);
				else {
					const float* src = sources[0].c[c];
					float* dst = destination[c];
					for (size_t i = begin; i < end; ++i) dst[i] = storeSignal(src[i]);
				}
			}
		}
		else if (p.mode == RouterMode::Switch) {
			for (size_t i = begin; i < end; ++i) {
				const auto select = video_router::select(order.count, control[i], inverseSoftness);
				const auto& first = sources[select.first];
				const auto& second = sources[select.second];
				for (int c = 0; c < channels; ++c) {
					const float a = routerSample(first, c, i);
					if (select.fade == 0.f) destination[c][i] = storeSignal(a);
					else {
						const float b = routerSample(second, c, i);
						destination[c][i] = select.fade == 1.f ? storeSignal(b) : storeSignal((1.f - select.fade) * a + select.fade * b);
					}
				}
			}
		}
		else {
			for (size_t i = begin; i < end; ++i) {
				float value[3] {};
				float clear = 1.f;
				for (int layer = 0; layer < order.count && clear > 0.f; ++layer) {
					const auto& source = sources[layer];
					const float alpha = layer + 1 == order.count ? 1.f :
						video_router::opacity(routerLuma(source, i), p.key, inverseSoftness);
					const float weight = clear * alpha;
					if (weight == 1.f) {
						for (int c = 0; c < channels; ++c) value[c] = routerSample(source, c, i);
					}
					else if (weight > 0.f) {
						for (int c = 0; c < channels; ++c) value[c] += weight * routerSample(source, c, i);
					}
					clear *= 1.f - alpha;
				}
				for (int c = 0; c < channels; ++c) destination[c][i] = storeSignal(value[c]);
			}
		}
	});
}

} // namespace

VideoGraphRenderer::Status VideoGraphRenderer::renderRouterOutputs(int owner, SignalStore& store, uint32_t mask,
		int width, int height, int depth) {
	const auto& p = store.node.router;
	auto outputPlan = [&](int i, const float*& control, video_router::SourceOrder& order) {
		const auto& out = p.output[i];
		control = out.mode == RouterMode::Switch && out.controlBus ? store.operands[4 + i].c[0] : nullptr;
		if (control || out.mode == RouterMode::Stack) {
			order = video_router::sourceOrder(p.sourceBus, out.from);
		}
		else {
			order.count = 1;
			order.slot[0] = out.from;
		}
	};

	video_router::SourceOrder order[2];
	const float* controls[2] {};
	if (!store.ready) {
		store.operands = {};
		// Resolve OUT 1 whether or not it is wanted, plus OUT 2 if it is wanted or requested.
		// No further operands are resolved later in the same pass.
		const uint32_t resolveMask = mask | 1u;
		uint32_t sources = 0;
		for (int i = 0; i < 2; ++i) {
			if (!(resolveMask & (1u << i))) continue;
			const auto& out = p.output[i];
			if (out.mode == RouterMode::Switch && out.controlBus) {
				const auto status = renderSignalOperand(owner, out.controlBus, SignalRead::Luma,
					width, height, depth + 1, store.operands[4 + i]);
				if (status == Status::Cycle || status == Status::Contended) return status;
			}
			outputPlan(i, controls[i], order[i]);
			for (int j = 0; j < order[i].count; ++j) sources |= 1u << order[i].slot[j];
		}
		for (int i = 0; i < 4; ++i) {
			if (!(sources & (1u << i))) continue;
			const auto status = renderSignalOperand(owner, p.sourceBus[i], SignalRead::Native,
				width, height, depth + 1, store.operands[i]);
			if (status == Status::Cycle || status == Status::Contended) return status;
		}
	}
	else {
		for (int i = 0; i < 2; ++i) {
			if (mask & (1u << i)) outputPlan(i, controls[i], order[i]);
		}
	}
	for (int i = 0; i < 2; ++i) {
		if (!(mask & (1u << i))) continue;
		drawRouterOutput(p.output[i], order[i], controls[i], store.operands.data(), width, height, store.out[i].frame);
	}
	return Status::Ok;
}

namespace {

inline const float* blur(const float* input, float* output, float* temporary, int width, int height,
		const focus_filter::Window& window, bool across, bool down,
		std::vector<float>& rows, std::vector<float>& columns) {
	if (window.empty) return input;
	if (across) {
		const int pad = focus_filter::reach(window);
		const size_t stride = static_cast<size_t>(width + 2 * pad) * 4;
		constexpr int rowsPerJob = 32;
		const int jobs = (height + rowsPerJob - 1) / rowsPerJob;
		rows.resize(jobs * 2 * stride);
		render_pool::parallelChunks(jobs, [&](int job) {
			float* first = rows.data() + job * 2 * stride;
			float* second = first + stride;
			float* packed = first + 4 * pad;
			const int end = std::min((job + 1) * rowsPerJob, height);
			for (int y = job * rowsPerJob; y < end; y += 4) {
				const int count = std::min(4, end - y);
				std::array<const float*, 4> source;
				std::array<float*, 4> dest;
				for (int lane = 0; lane < 4; ++lane) {
					const auto base = static_cast<size_t>(y + std::min(lane, count - 1)) * width;
					source[lane] = input + base;
					dest[lane] = output + base;
				}
				for (int x = 0; x < width; ++x) {
					for (int lane = 0; lane < 4; ++lane) packed[4 * x + lane] = source[lane][x];
				}
				focus_filter::padRow4(first, width, pad);
				focus_filter::boxRow4(first, second, width, window, pad);
				focus_filter::padRow4(second, width, pad);
				focus_filter::boxRow4(second, first, width, window, pad);
				if (count == 4) {
					float* __restrict__ row0 = dest[0];
					float* __restrict__ row1 = dest[1];
					float* __restrict__ row2 = dest[2];
					float* __restrict__ row3 = dest[3];
					for (int x = 0; x < width; ++x) {
						const float* pixel = packed + 4 * x;
						row0[x] = pixel[0];
						row1[x] = pixel[1];
						row2[x] = pixel[2];
						row3[x] = pixel[3];
					}
				}
				else {
					for (int lane = 0; lane < count; ++lane)
						for (int x = 0; x < width; ++x) dest[lane][x] = packed[4 * x + lane];
				}
			}
		});
	}
	if (down) {
		constexpr int strip = 64;
		columns.resize(width);
		const float* source = across ? output : input;
		render_pool::parallelChunks((width + strip - 1) / strip, [&](int job) {
			const int begin = job * strip;
			const int end = std::min(begin + strip, width);
			focus_filter::boxColumnRange(source, temporary, width, height, window, columns.data(), begin, end);
			focus_filter::boxColumnRange(temporary, output, width, height, window, columns.data(), begin, end);
		});
	}
	return output;
}

inline void writeLayers(const float* source, const float* fine, const float* broad, float* low, float* band,
		float* high, float* edge, int width, int height, bool across, bool down, bool firstChannel) {
	render_pool::parallelSpan(static_cast<size_t>(height), 16, [&](size_t begin, size_t end) {
		const size_t from = begin * width;
		const size_t to = end * width;
		if (low) for (size_t i = from; i < to; ++i) low[i] = storeSignal(broad[i]);
		if (band) {
			if (fine == broad) std::fill(band + from, band + to, 0.f);
			else for (size_t i = from; i < to; ++i) band[i] = storeSignal(fine[i] - broad[i]);
		}
		if (high) {
			if (fine == source) std::fill(high + from, high + to, 0.f);
			else for (size_t i = from; i < to; ++i) high[i] = storeSignal(source[i] - fine[i]);
		}
		if (!edge) return;
		for (size_t y = begin; y < end; ++y) {
			const size_t row = y * width;
			const float* previous = fine + (y == 0 ? row : row - width);
			const float* next = fine + (y + 1 == static_cast<size_t>(height) ? row : row + width);
			for (int x = 0; x < width; ++x) {
				const float dx = across ? fine[row + std::min(x + 1, width - 1)] - fine[row + std::max(x - 1, 0)] : 0.f;
				const float dy = down ? next[x] - previous[x] : 0.f;
				const float square = dx * dx + dy * dy;
				edge[row + x] = firstChannel ? square : std::max(edge[row + x], square);
			}
		}
	});
}

inline void finishEdge(float* edge, size_t pixels, float scale) {
	render_pool::parallelSpan(pixels, 16 * 1024, [&](size_t begin, size_t end) {
		for (size_t i = begin; i < end; ++i) edge[i] = storeSignal(scale * std::sqrt(edge[i]));
	});
}

} // namespace

VideoGraphRenderer::Status VideoGraphRenderer::renderFilterOutputs(int owner, SignalStore& store, uint32_t mask,
		int width, int height, int depth) {
	const auto& p = store.node.filter;
	if (!store.ready) {
		const std::array<SignalOperand, 1> input {{{p.inputBus, SignalRead::Native}}};
		const auto status = renderOperands(owner, input, width, height, depth, store.operands);
		if (status != Status::Ok) return status;
	}
	const auto& source = store.operands[0];
	const int channels = std::max(1, source.channels);
	SignalFrame* dest[4] {};
	for (int i = 0; i < 4; ++i) {
		if (!(mask & (1u << i))) continue;
		dest[i] = &store.out[i].frame;
		dest[i]->begin(width, height, i == 3 ? 1 : channels);
	}
	if (!source.channels) {
		for (auto* frame : dest)
			if (frame) std::fill(frame->v.begin(), frame->v.end(), 0.f);
		return Status::Ok;
	}

	const auto reaches = std::minmax(p.fine, p.broad);
	const float fineRadius = video_filter::radius(reaches.first, width);
	const float broadRadius = video_filter::radius(reaches.second, width);
	const auto fine = focus_filter::makeWindow(0.5f * fineRadius, 0.5f * fineRadius);
	const auto broad = focus_filter::makeWindow(0.5f * broadRadius, 0.5f * broadRadius);
	const bool across = p.direction != FilterDirection::Down;
	const bool down = p.direction != FilterDirection::Across;
	const bool needFine = mask & 0xEu;
	const bool needBroad = mask & 0x3u;
	const bool sharedBlur = needFine && needBroad && fineRadius == broadRadius;

	// Resolve the operand first. A nested Filter may have used these same
	// buffers while drawing it, but its borrowed result lives in its store.
	auto plane = [&](int index, bool used) -> float* {
		if (!used) return nullptr;
		auto& scratch = filterPlanes[index];
		scratch.frame.begin(width, height, 1);
		scratch.lastUse = passId;
		return scratch.frame.plane(0);
	};
	float* finePlane = plane(0, needFine && !fine.empty);
	float* broadPlane = plane(1, needBroad && !broad.empty && !sharedBlur);
	float* temporary = plane(2, down && (finePlane || broadPlane));
	if (finePlane || broadPlane) filterWorkspaceUse = passId;
	float* edge = dest[3] ? dest[3]->plane(0) : nullptr;
	for (int c = 0; c < channels; ++c) {
		const float* input = source.c[c];
		const float* l1 = finePlane ? blur(input, finePlane, temporary, width, height, fine, across, down, filterRows, filterColumns) : input;
		const float* l2 = broadPlane ? blur(input, broadPlane, temporary, width, height, broad, across, down, filterRows, filterColumns) : input;
		if (sharedBlur) l2 = l1;
		writeLayers(input, l1, l2, dest[0] ? dest[0]->plane(c) : nullptr, dest[1] ? dest[1]->plane(c) : nullptr,
			dest[2] ? dest[2]->plane(c) : nullptr, edge, width, height, across, down, c == 0);
	}
	if (edge) finishEdge(edge, static_cast<size_t>(width) * height, p.edgeGain / video_filter::edgeNormalization(fineRadius));
	return Status::Ok;
}
