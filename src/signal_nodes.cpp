#include "video_graph_renderer.hpp"
#include "shapes_field.hpp"

#include <algorithm>
#include <cassert>
#include <chrono>
#include <type_traits>

namespace {
constexpr size_t kSignalSpan = 16384;

size_t pixelCount(int width, int height) {
	return static_cast<size_t>(width) * height;
}

float rec709(float r, float g, float b) {
	return 0.2126f * r + 0.7152f * g + 0.0722f * b;
}

SignalView viewOf(const SignalFrame& frame, bool fromSignal) {
	const float* first = frame.plane(0);
	const size_t pixels = pixelCount(frame.width, frame.height);
	if (frame.channels == 1) return {{first, first, first}, 1, fromSignal, pixels};
	return {{first, frame.plane(1), frame.plane(2)}, 3, fromSignal, pixels};
}

void signalToLuma(const SignalFrame& signal, SignalFrame& out) {
	out.begin(signal.width, signal.height, 1);
	const auto source = viewOf(signal, true);
	float* dest = out.plane(0);
	render_pool::parallelSpan(out.v.size(), kSignalSpan, [=](size_t begin, size_t end) {
		for (size_t i = begin; i < end; ++i) {
			dest[i] = rec709(source.c[0][i], source.c[1][i], source.c[2][i]);
		}
	});
}

void drawCoordinates(int w, int h, const CoordinateParams& p, const std::array<SignalView, 2>& views,
	float* outX, float* outY) {
	const auto turn = coordinateTransform(p.rotate, static_cast<float>(w) / h);
	const float* inputX = views[0].c[0];
	const float* inputY = views[1].c[0];
	render_pool::parallelSpan(pixelCount(w, h), kSignalSpan, [=](size_t begin, size_t end) {
		size_t col = begin % w;
		size_t row = begin / w;
		for (size_t i = begin; i < end; ++i) {
			const float x = inputX ? inputX[i] : (static_cast<float>(col) + 0.5f) / w;
			const float y = inputY ? inputY[i] : (static_cast<float>(row) + 0.5f) / h;
			const auto point = coordinatePoint(x, y, p, turn);
			if (outX) outX[i] = storeSignal(point[0]);
			if (outY) outY[i] = storeSignal(point[1]);
			if (++col == static_cast<size_t>(w)) {
				col = 0;
				++row;
			}
		}
	});
}

template <size_t N>
void drawArithmetic(const VideoArithmeticParams& p, const std::array<SignalView, N>& views, SignalFrame& out) {
	const int channels = out.channels;
	const size_t count = pixelCount(out.width, out.height);
	const float defaultB = p.mode == VideoArithmeticMode::Multiply ? 1.f : 0.f;
	render_pool::parallelSpan(count, kSignalSpan, [&](size_t begin, size_t end) {
		for (int c = 0; c < channels; ++c) {
			const float* a = views[0].c[c];
			const float* b = views[1].c[c];
			const float* gain = views[2].c[c];
			float* dest = out.plane(c);
			for (size_t i = begin; i < end; ++i) {
				dest[i] = storeSignal(videoArithmeticPoint(a ? a[i] : 0.f, b ? b[i] : defaultB,
					gain ? gain[i] : 1.f, p));
			}
		}
	});
}
}

void signalToPicture(const SignalFrame& signal, bool asFloat, VideoFrame& out) {
	signalToPicture(viewOf(signal, true), signal.width, signal.height, asFloat, out);
}

void signalToPicture(SignalView source, int width, int height, bool asFloat, VideoFrame& out) {
	const size_t pixels = pixelCount(width, height);
	if (asFloat) out.beginF32(pixels * 4);
	else out.beginU8(pixels * 4);
	withDest<StoreRule::RoundHalfUp>(out, [&](auto dest) {
		render_pool::parallelSpan(pixels, kSignalSpan, [=](size_t begin, size_t end) {
			for (size_t i = begin; i < end; ++i) {
				const size_t rgba = i * 4;
				for (int c = 0; c < 3; ++c) {
					dest.put(rgba + c, std::clamp(source.c[c][i], 0.f, 1.f) * 255.f);
				}
				dest.put(rgba + 3, 255.f);
			}
		});
	});
}

float finitePictureSample(float value) {
	uint32_t bits;
	static_assert(sizeof(bits) == sizeof(value));
	std::memcpy(&bits, &value, sizeof(bits));
	return (bits & 0x7f800000u) == 0x7f800000u ? 0.f : value;
}

bool hasNonFiniteRgb(const float* rgba, size_t begin, size_t end) {
	constexpr uint32_t kExpMask = 0x7f800000u;
	uint32_t found = 0;
	for (size_t i = begin; i < end; ++i) {
		const size_t base = i * 4;
		uint32_t r, g, b;
		std::memcpy(&r, rgba + base, sizeof(r));
		std::memcpy(&g, rgba + base + 1, sizeof(g));
		std::memcpy(&b, rgba + base + 2, sizeof(b));
		found |= static_cast<uint32_t>((r & kExpMask) == kExpMask) |
			static_cast<uint32_t>((g & kExpMask) == kExpMask) |
			static_cast<uint32_t>((b & kExpMask) == kExpMask);
	}
	return found != 0;
}

void pictureToLuma(const VideoFrame& picture, int w, int h, SignalFrame& out) {
	out.begin(w, h, 1);
	float* dest = out.plane(0);
	withSource(picture, [&](auto source) {
		render_pool::parallelSpan(out.v.size(), kSignalSpan, [=](size_t begin, size_t end) {
			if constexpr (std::is_same_v<decltype(source), FloatSource>) {
				if (hasNonFiniteRgb(source.p, begin, end)) {
					for (size_t i = begin; i < end; ++i) {
						const size_t rgba = i * 4;
						dest[i] = rec709(finitePictureSample(source[rgba]),
							finitePictureSample(source[rgba + 1]),
							finitePictureSample(source[rgba + 2])) / 255.f;
					}
					return;
				}
			}
			for (size_t i = begin; i < end; ++i) {
				const size_t rgba = i * 4;
				dest[i] = rec709(source[rgba], source[rgba + 1], source[rgba + 2]) / 255.f;
			}
		});
	});
}

void pictureToColor(const VideoFrame& picture, int w, int h, SignalFrame& out) {
	out.begin(w, h, 3);
	float* const planes[] = {out.plane(0), out.plane(1), out.plane(2)};
	withSource(picture, [&](auto source) {
		render_pool::parallelSpan(pixelCount(w, h), kSignalSpan, [=](size_t begin, size_t end) {
			if constexpr (std::is_same_v<decltype(source), FloatSource>) {
				if (hasNonFiniteRgb(source.p, begin, end)) {
					for (size_t i = begin; i < end; ++i) {
						const size_t rgba = i * 4;
						for (int c = 0; c < 3; ++c)
							planes[c][i] = finitePictureSample(source[rgba + c]) / 255.f;
					}
					return;
				}
			}
			for (size_t i = begin; i < end; ++i) {
				const size_t rgba = i * 4;
				for (int c = 0; c < 3; ++c) planes[c][i] = source[rgba + c] / 255.f;
			}
		});
	});
}


const VideoGraphRenderer::SignalOutputs* VideoGraphRenderer::signalOutputs(VideoBusNodeType type) {
	static constexpr SignalOutputs coordinate {
		2, true, false, [](const VideoBusNode& node) { return node.coordinate.wantedOutputs; },
		&VideoGraphRenderer::renderCoordinateOutputs
	};
	static constexpr SignalOutputs arithmetic {
		1, true, false, [](const VideoBusNode& node) { return node.arithmetic.wantedOutputs; },
		&VideoGraphRenderer::renderArithmeticOutputs
	};
	static constexpr SignalOutputs colorComponents {
		7, true, false, [](const VideoBusNode& node) { return node.colorComponents.wantedOutputs; },
		&VideoGraphRenderer::renderColorComponentsOutputs
	};
	static constexpr SignalOutputs matrixMixer {
		3, true, false, [](const VideoBusNode& node) { return node.matrixMixer.wantedOutputs; },
		&VideoGraphRenderer::renderMatrixMixerOutputs
	};
	static constexpr SignalOutputs chromaKeyer {
		2, true, false, [](const VideoBusNode& node) { return node.chromaKeyer.wantedOutputs; },
		&VideoGraphRenderer::renderChromaKeyerOutputs
	};
	static constexpr SignalOutputs bandSeparator {
		3, true, false, [](const VideoBusNode& node) { return node.bandSeparator.wantedOutputs; },
		&VideoGraphRenderer::renderBandSeparatorOutputs
	};
	static constexpr SignalOutputs texture {
		3, true, false, [](const VideoBusNode& node) { return node.texture.wantedOutputs; },
		&VideoGraphRenderer::renderTextureOutputs
	};
	static constexpr SignalOutputs router {
		2, true, false, [](const VideoBusNode& node) { return node.router.wantedOutputs; },
		&VideoGraphRenderer::renderRouterOutputs
	};
	static constexpr SignalOutputs filter {
		4, true, false, [](const VideoBusNode& node) { return node.filter.wantedOutputs; },
		&VideoGraphRenderer::renderFilterOutputs
	};
	static constexpr SignalOutputs logic {
		4, true, false, [](const VideoBusNode& node) { return node.videoLogic.wantedOutputs; },
		&VideoGraphRenderer::renderVideoLogicOutputs
	};
	static constexpr SignalOutputs waveformSampler {
		2, true, false, [](const VideoBusNode& node) { return node.waveformSampler.wantedOutputs; },
		&VideoGraphRenderer::renderWaveformSamplerOutputs
	};
	static constexpr SignalOutputs ramps {
		5, false, false, [](const VideoBusNode& node) { return node.ramps.wantedOutputs & 0x1eu; },
		&VideoGraphRenderer::renderRampsOutputs
	};
	switch (type) {
		case VideoBusNodeType::CoordinateProcessor: return &coordinate;
		case VideoBusNodeType::VideoArithmetic: return &arithmetic;
		case VideoBusNodeType::ColorComponents: return &colorComponents;
		case VideoBusNodeType::MatrixMixer: return &matrixMixer;
		case VideoBusNodeType::ChromaKeyer: return &chromaKeyer;
		case VideoBusNodeType::BandSeparator: return &bandSeparator;
		case VideoBusNodeType::TextureGenerator: return &texture;
		case VideoBusNodeType::VideoRouter: return &router;
		case VideoBusNodeType::VideoFilter: return &filter;
		case VideoBusNodeType::VideoLogic: return &logic;
		case VideoBusNodeType::WaveformSampler: return &waveformSampler;
		case VideoBusNodeType::Ramps: return &ramps;
		default: return nullptr;
	}
}

bool VideoGraphRenderer::isSignalPrimary(VideoBusNodeType type) {
	const auto* outputs = signalOutputs(type);
	return outputs && outputs->primarySignal;
}

void VideoGraphRenderer::SignalBuffer::expire(uint64_t pass) {
	if (lastUse && pass - lastUse >= 120) *this = {};
}

size_t VideoGraphRenderer::SignalStore::bytes() const {
	size_t total = luma.bytes() + color.bytes() + rampsModulation.bytes() + waveform.samples.capacity() * sizeof(float);
	if (logic) total += sizeof(LogicState);
	for (const auto& buffer : out) total += buffer.bytes();
	for (const auto& buffer : outputLuma) total += buffer.bytes();
	return total;
}

void VideoGraphRenderer::SignalStore::expire(uint64_t pass) {
	for (auto& buffer : out) buffer.expire(pass);
	for (auto& buffer : outputLuma) buffer.expire(pass);
	luma.expire(pass);
	color.expire(pass);
	rampsModulation.expire(pass);
	if (waveform.lastUse && pass - waveform.lastUse >= 120) waveform = {};
	if (logic && pass - logic->lastUse >= 120) logic.reset();
}

VideoGraphRenderer::SignalStore& VideoGraphRenderer::useSignalStore(int busId, uint64_t incarnation) {
	auto& store = signalStores[busId];
	if (store && store->incarnation != incarnation) retiredSignalStores.push_back(std::move(store));
	if (!store) {
		store = std::make_unique<SignalStore>();
		store->incarnation = incarnation;
	}
	return *store;
}

void VideoGraphRenderer::expireSignalStores() {
	for (auto& plane : filterPlanes) plane.expire(passId);
	if (filterWorkspaceUse && passId - filterWorkspaceUse >= 120) {
		std::vector<float>().swap(filterRows);
		std::vector<float>().swap(filterColumns);
		filterWorkspaceUse = 0;
	}
	retiredSignalStores.clear();
	for (size_t bus = 1; bus < signalStores.size(); ++bus) {
		auto& store = signalStores[bus];
		if (!store) continue;
		if (store->logic && store->incarnation != videoBusIncarnation(static_cast<int>(bus)))
			store->logic.reset();
		store->expire(passId);
		if (!store->bytes()) store.reset();
	}
}

bool VideoGraphRenderer::signalRouteIsCurrent(int busId) const {
	const auto& route = signalRoutes[busId];
	return passId != 0 && route.pass == passId &&
		route.busIncarnation == videoBusIncarnation(busId) &&
		route.ownerIncarnation == videoBusIncarnation(route.owner) && videoBusIsActive(route.owner);
}

bool VideoGraphRenderer::memoIsCurrent(int busId) const {
	if (!passId || memoPass[busId] != passId) return false;
	if (memoSignal[busId]) {
		return signalRouteIsCurrent(busId) && memoIncarnation[busId] == signalRoutes[busId].busIncarnation;
	}
	return memoIncarnation[busId] == videoBusIncarnation(busId);
}

VideoGraphRenderer::Status VideoGraphRenderer::resolveSignalOutput(int busId, const VideoBusNode* node,
	int width, int height, int depth, int operandOwner, ResolvedSignal& output) {
	SignalRoute route = signalRoutes[busId];
	if (node) {
		const bool isTap = node->type == VideoBusNodeType::OutputTap;
		if (isTap && node->outputTap.index < 1) return Status::Empty;
		route = {passId, node->incarnation, isTap ? node->tapOwnerIncarnation : node->incarnation,
			isTap ? node->sourceBusId : busId, isTap ? node->outputTap.index : 0};
		if (route.owner < 1 || route.owner > kVideoBusCount || route.output >= kMaxSignalOutputs ||
			videoBusIncarnation(route.owner) != route.ownerIncarnation) return Status::Empty;
		if (isTap) node = nullptr;
	}
	if (route.owner == operandOwner) return Status::Empty; // Direct self patch, including any tap.
	if (depth > kMaxDepth || onStack[route.owner]) return Status::Cycle;

	const Status status = evaluateSignalOutput(route, node, width, height, depth, output);
	if (status != Status::Ok) return status;
	if (videoBusIncarnation(busId) != route.busIncarnation ||
		videoBusIncarnation(route.owner) != route.ownerIncarnation) return Status::Empty;
	signalRoutes[busId] = route;
	return Status::Ok;
}

VideoGraphRenderer::Status VideoGraphRenderer::evaluateSignalOutput(const SignalRoute& route, const VideoBusNode* snapshot,
	int width, int height, int depth, ResolvedSignal& output) {
	const auto& cached = signalStores[route.owner];
	if (cached && cached->pass == passId && cached->incarnation == route.ownerIncarnation && videoBusIsActive(route.owner)) {
		snapshot = &cached->node;
	}
	if (!snapshot) {
		VideoBusNode ownerNode;
		bool contended = false;
		if (!videoBusReadNode(route.owner, ownerNode, &contended)) {
			return contended ? Status::Contended : Status::Empty;
		}
		if (ownerNode.incarnation != route.ownerIncarnation) return Status::Empty;
		return evaluateSignalOutput(route, &ownerNode, width, height, depth, output);
	}
	const auto* outputs = signalOutputs(snapshot->type);
	if (!outputs || route.output >= outputs->count || (route.output == 0 && !outputs->primarySignal)) {
		return Status::Empty;
	}

	SignalStore& store = useSignalStore(route.owner, route.ownerIncarnation);
	if (store.pass != passId) {
		store.pass = passId;
		store.node = *snapshot;
		if (store.node.type == VideoBusNodeType::Ramps) {
			const auto& ramps = rampsSnapshots[route.owner];
			if (ramps.pass == passId && ramps.incarnation == route.ownerIncarnation) store.node.ramps = ramps.params;
		}
		store.ready = 0;
		store.subtree = 0;
	}
	if (depth + store.subtree > kMaxDepth) return Status::Cycle;
	const uint32_t requested = uint32_t{1} << route.output;
	if (!(store.ready & requested)) {
		if (outputs->stateful && store.ready) return Status::Empty;
		const uint32_t mask = (outputs->wanted(store.node) | requested) &
			((uint32_t{1} << outputs->count) - 1) & ~store.ready;
		onStack[route.owner] = true;
		const int outerDeepest = deepest;
		deepest = depth;
		using Clock = std::chrono::steady_clock;
		const auto start = profileSink ? Clock::now() : Clock::time_point{};
		const double outerTime = profileChildren;
		profileChildren = 0.0;
		const Status status = (this->*outputs->draw)(route.owner, store, mask, width, height, depth);
		if (profileSink) {
			const double elapsed = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
			profileSink(route.owner, store.node.type, width, height, elapsed - profileChildren, store.bytes());
			profileChildren = outerTime + elapsed;
		}
		onStack[route.owner] = false;
		++renderCounts[route.owner];
		const int subtree = deepest - depth;
		deepest = outerDeepest;
		if (status != Status::Ok) {
			if (!store.ready) store.pass = 0;
			return status;
		}
		assert(!store.ready || subtree <= store.subtree);
		if (!store.ready) store.subtree = subtree;
		store.ready |= mask;
		for (int i = 0; i < outputs->count; ++i)
			if (mask & (uint32_t{1} << i)) store.out[i].lastUse = passId;
	}
	deepest = std::max(deepest, depth + store.subtree);
	output = {route, &store};
	return Status::Ok;
}

VideoGraphRenderer::Status VideoGraphRenderer::renderSignalPicture(int busId, const VideoBusNode* node,
	int width, int height, int depth, const Frame*& result) {
	ResolvedSignal resolved;
	const Status status = resolveSignalOutput(busId, node, width, height, depth, 0, resolved);
	if (status != Status::Ok) return status;
	signalToPicture(resolved.store->out[resolved.route.output].frame, passFloat, memo[busId]);
	result = tap[busId] = &memo[busId];
	memoPass[busId] = passId;
	memoHeight[busId] = resolved.store->subtree;
	memoIncarnation[busId] = resolved.route.busIncarnation;
	memoSignal[busId] = true;
	return Status::Ok;
}

SignalView VideoGraphRenderer::readResolvedSignal(const ResolvedSignal& resolved, SignalRead read, int width, int height) {
	auto& store = *resolved.store;
	const int index = resolved.route.output;
	const auto& frame = store.out[index].frame;
	if (read != SignalRead::Luma || frame.channels != 3) return viewOf(frame, true);
	auto& luma = store.outputLuma[index];
	if (luma.lastUse != passId) {
		signalToLuma(frame, luma.frame);
		luma.lastUse = passId;
		if (profileSink) profileSink(resolved.route.owner, store.node.type, width, height, -1.0, store.bytes());
	}
	return viewOf(luma.frame, true);
}

VideoGraphRenderer::Status VideoGraphRenderer::renderSignal(int busId, SignalRead read,
	int width, int height, int depth, SignalView& view) {
	return renderSignalOperand(0, busId, read, width, height, depth, view);
}

VideoGraphRenderer::Status VideoGraphRenderer::renderSignalInPass(int busId, SignalRead read,
	int width, int height, SignalView& view) {
	deepest = 0;
	const Status status = renderSignal(busId, read, width, height, 0, view);
	if (delayJobNext < delayJobCount) drawDelaySources(width, height);
	return status;
}

VideoGraphRenderer::Status VideoGraphRenderer::renderSignalOperand(int operandOwner, int busId, SignalRead read,
	int width, int height, int depth, SignalView& view, bool signedOnly) {
	view = {};
	if (busId < 1 || busId > kVideoBusCount || busId == operandOwner ||
		width <= 0 || height <= 0 || passId == 0) return Status::Empty;
	if (onStack[busId]) return Status::Cycle;

	auto signalView = [&](const VideoBusNode* node) {
		ResolvedSignal resolved;
		const Status status = resolveSignalOutput(busId, node, width, height, depth, operandOwner, resolved);
		if (status == Status::Ok) view = readResolvedSignal(resolved, read, width, height);
		return status;
	};
	if (signalRouteIsCurrent(busId)) return signalView(nullptr);

	if (delayQueued[busId] == passId) {
		auto& job = delayJobs[delayJobIndex[busId]];
		if (job.incarnation == videoBusIncarnation(busId)) {
			if (depth > kMaxDepth) return Status::Cycle;
			view = readDelaySignal(job, read, width, height);
			if (view.channels) {
				deepest = std::max(deepest, depth);
				return Status::Ok;
			}
		}
	}
	if (!memoIsCurrent(busId)) {
		VideoBusNode node;
		bool contended = false;
		const bool readNode = videoBusReadNode(busId, node, &contended);
		if (readNode && (node.type == VideoBusNodeType::OutputTap || isSignalPrimary(node.type))) {
			return signalView(&node);
		}
		if (depth > kMaxDepth) return Status::Cycle;
		if (!readNode) return contended ? Status::Contended : Status::Empty;
		if (node.type == VideoBusNodeType::FrameDelay) {
			auto& job = readFrameDelay(busId, node);
			view = readDelaySignal(job, read, width, height);
			if (view.channels) {
				deepest = std::max(deepest, depth);
				return Status::Ok;
			}
		}
	}
	if (signedOnly) return Status::Empty;

	const Frame* picture = nullptr;
	const Status status = renderNode(busId, width, height, depth, picture);
	if (status != Status::Ok) return status;
	if (memoSignal[busId]) return signalView(nullptr);
	if (picture->count() != pixelCount(width, height) * 4) return Status::Empty;
	auto& store = useSignalStore(busId, memoIncarnation[busId]);
	auto& buffer = read == SignalRead::Luma ? store.luma : store.color;
	if (buffer.lastUse != passId) {
		if (read == SignalRead::Luma) pictureToLuma(*picture, width, height, buffer.frame);
		else pictureToColor(*picture, width, height, buffer.frame);
		buffer.lastUse = passId;
		if (profileSink) profileSink(busId, memoProfileType[busId], width, height, -1.0, store.bytes());
	}
	view = viewOf(buffer.frame, false);
	return Status::Ok;
}

VideoGraphRenderer::Status VideoGraphRenderer::renderCoordinateOutputs(int owner, SignalStore& store, uint32_t mask,
	int width, int height, int depth) {
	const auto& p = store.node.coordinate;
	std::array<SignalView, 2> views;
	if (store.ready) {
		std::copy_n(store.operands.begin(), views.size(), views.begin());
	}
	else {
		const std::array<SignalOperand, 2> operands {{{p.xBus, SignalRead::Luma}, {p.yBus, SignalRead::Luma}}};
		const Status status = renderOperands(owner, operands, width, height, depth, views);
		if (status != Status::Ok) return status;
		std::copy(views.begin(), views.end(), store.operands.begin());
	}
	float* dest[2] {};
	for (int i = 0; i < 2; ++i) {
		if (!(mask & (uint32_t{1} << i))) continue;
		auto& frame = store.out[i].frame;
		frame.begin(width, height, 1);
		dest[i] = frame.plane(0);
	}
	drawCoordinates(width, height, p, views, dest[0], dest[1]);
	return Status::Ok;
}

VideoGraphRenderer::Status VideoGraphRenderer::renderArithmeticOutputs(int owner, SignalStore& store, uint32_t,
	int width, int height, int depth) {
	const auto& p = store.node.arithmetic;
	const std::array<SignalOperand, 3> operands {{{p.aBus, SignalRead::Native}, {p.bBus, SignalRead::Native},
		{p.gainBus, SignalRead::Native}}};
	const Status status = renderOperands(owner, operands, width, height, depth, store.operands);
	if (status != Status::Ok) return status;
	auto& frame = store.out[0].frame;
	const auto& views = store.operands;
	const int channels = std::max({1, views[0].channels, views[1].channels, views[2].channels});
	frame.begin(width, height, channels);
	drawArithmetic(p, views, frame);
	return Status::Ok;
}

namespace {
float clamp01(float value) {
	return std::clamp(value, 0.f, 1.f);
}

bool isFiniteSignal(float value) {
	uint32_t bits;
	static_assert(sizeof(bits) == sizeof(value));
	std::memcpy(&bits, &value, sizeof(bits));
	return (bits & 0x7f800000u) != 0x7f800000u;
}

// The original Ramps loop keeps its own arithmetic and linear fast paths. These
// point functions are for the pixel-centred coordinate path and the signal taps.
struct RampLayer {
	int axis;
	float frequency;
	float phase;
	int segment;
	float blend;
};

RampLayer rampLayer(int axis, float frequency, float phase, float wave) {
	const float safeWave = isFiniteSignal(wave) ? clamp01(wave) : 0.f;
	const float morph = safeWave * 3.f;
	const int segment = std::min(2, static_cast<int>(morph));
	return {axis, storeSignal(frequency), storeSignal(phase), segment, morph - segment};
}

float rampFract(float u) {
	return u - std::floor(u);
}

float rampPoint(const RampLayer& l, float x, float y, int w, int h, float phase) {
	constexpr float tau = 6.2831853071795864769f;
	const float sx = storeSignal(x);
	const float sy = storeSignal(y);
	float u = sx;
	if (l.axis == 1) u = sy;
	if (l.axis == 2 || l.axis == 3) {
		const float dx = (sx - 0.5f) * w;
		const float dy = (sy - 0.5f) * h;
		u = l.axis == 2 ? std::sqrt(dx * dx + dy * dy) / (std::min(w, h) * 0.5f)
			: rampFract(std::atan2(dy, dx) / tau);
	}
	const float raw = u * l.frequency + storeSignal(phase);
	const float pos = isFiniteSignal(raw) ? rampFract(raw) : 0.f;
	const float tri = 1.f - std::abs(2.f * pos - 1.f);
	if (l.segment == 0) return pos + (tri - pos) * l.blend;
	const float sine = 0.5f - 0.5f * std::cos(tau * pos);
	if (l.segment == 1) return tri + (sine - tri) * l.blend;
	const float square = clamp01((tri - 0.5f) * 4.f + 0.5f);
	return sine + (square - sine) * l.blend;
}

float mixRamps(int mix, float a, float b) {
	switch (mix) {
		case 1: return 0.5f * (a + b);
		case 2: return 0.5f + 0.5f * (a - b);
		case 3: return a * b;
		default: return a;
	}
}

template <class Pixel>
void coordinateRaster(int w, int h, const std::array<SignalView, 2>& views, Pixel pixel) {
	const float* inputX = views[0].c[0];
	const float* inputY = views[1].c[0];
	render_pool::parallelSpan(static_cast<size_t>(h), 8u, [=](size_t begin, size_t end) {
		for (size_t row = begin; row < end; ++row) {
			const float y = (static_cast<float>(row) + 0.5f) / h;
			for (int col = 0; col < w; ++col) {
				const size_t i = row * w + col;
				const float x = inputX ? inputX[i] : (static_cast<float>(col) + 0.5f) / w;
				pixel(i, x, inputY ? inputY[i] : y);
			}
		}
	});
}

void beginGreyPicture(VideoFrame& frame, int w, int h, bool asFloat) {
	const size_t count = pixelCount(w, h) * 4u;
	if (asFloat) frame.beginF32(count);
	else frame.beginU8(count);
}
}

VideoGraphRenderer::Status VideoGraphRenderer::renderShapesCoordinates(int owner, const ShapesParams& p,
	int width, int height, int depth, Frame& out) {
	const std::array<SignalOperand, 2> operands {{{p.coordXBus, SignalRead::Luma}, {p.coordYBus, SignalRead::Luma}}};
	std::array<SignalView, 2> views;
	const Status status = renderOperands(owner, operands, width, height, depth, views);
	if (status != Status::Ok) return status;
	const auto scene = shapes_field::makeScene(p, width, height, false);
	const float aspect = static_cast<float>(width) / height;
	beginGreyPicture(out, width, height, passFloat);
	withDest<StoreRule::Lround>(out, [&](auto dest) {
		coordinateRaster(width, height, views, [&](size_t i, float x, float y) {
			const float wx = (x - 0.5f) * 2.f * aspect;
			const float wy = (0.5f - y) * 2.f;
			dest.putGrey(i * 4u, 255.f * shapes_field::shade(scene, wx, wy));
		});
	});
	return Status::Ok;
}

int VideoGraphRenderer::resolveRampsInput(int owner, int busId) const {
	if (busId <= 0 || busId == owner) return 0;
	if (signalRouteIsCurrent(busId)) return signalRoutes[busId].owner == owner ? 0 : busId;
	VideoBusNode node;
	if (videoBusReadNode(busId, node) && node.type == VideoBusNodeType::OutputTap && node.sourceBusId == owner)
		return 0;
	return busId;
}

VideoGraphRenderer::Status VideoGraphRenderer::renderRampsOperands(int owner, uint64_t incarnation, const RampsParams& p,
	int width, int height, int depth, SignalStore* store, std::array<SignalView, 2>& views, const float*& modulation) {
	auto& snapshot = rampsSnapshots[owner];
	if (snapshot.operandsPass == passId && snapshot.incarnation == incarnation) {
		if (depth + snapshot.operandsDepth > kMaxDepth) return Status::Cycle;
		deepest = std::max(deepest, depth + snapshot.operandsDepth);
		views = snapshot.views;
		modulation = nullptr;
		if (snapshot.hasModulation) {
			if (store && store->rampsModulation.lastUse == passId) {
				modulation = store->rampsModulation.frame.plane(0);
			}
			else if (snapshot.modBus && videoBusIncarnation(snapshot.modBus) == snapshot.modIncarnation) {
				const Status modStatus = renderModulation(owner, snapshot.modBus, p.modAmount, width, height, depth, modulation);
				if (modStatus != Status::Ok) return modStatus;
				if (modulation && store) {
					auto& buffer = store->rampsModulation;
					buffer.frame.begin(width, height, 1);
					std::copy_n(modulation, pixelCount(width, height), buffer.frame.plane(0));
					buffer.lastUse = passId;
					modulation = buffer.frame.plane(0);
				}
			}
		}
		return Status::Ok;
	}

	const int outerDeepest = deepest;
	deepest = depth;
	const int coordX = resolveRampsInput(owner, p.coordXBus);
	const int coordY = resolveRampsInput(owner, p.coordYBus);
	views = {};
	if (coordX || coordY) {
		const std::array<SignalOperand, 2> operands {{{coordX, SignalRead::Luma}, {coordY, SignalRead::Luma}}};
		const Status status = renderOperands(owner, operands, width, height, depth, views);
		if (status != Status::Ok) {
			deepest = std::max(outerDeepest, deepest);
			return status;
		}
	}

	// MOD IN keeps its ordinary, clipped luma rule. Treat this owner's taps as open, just like its BUS output.
	const bool modActive = isFiniteSignal(p.modAmount) && std::abs(p.modAmount) > 1e-6f;
	const int modBus = modActive ? resolveRampsInput(owner, p.modBusId) : 0;
	const Status modStatus = renderModulation(owner, modBus, p.modAmount, width, height, depth, modulation);
	const int subDepth = deepest - depth;
	deepest = std::max(outerDeepest, deepest);
	if (modStatus != Status::Ok) return modStatus;

	snapshot.pass = passId;
	snapshot.incarnation = incarnation;
	snapshot.params = p;
	snapshot.operandsPass = passId;
	snapshot.operandsDepth = subDepth;
	snapshot.views = views;
	snapshot.hasModulation = modulation != nullptr;
	snapshot.modBus = modulation ? modBus : 0;
	snapshot.modIncarnation = modulation ? videoBusIncarnation(modBus) : 0;

	if (modulation && store) {
		auto& buffer = store->rampsModulation;
		buffer.frame.begin(width, height, 1);
		std::copy_n(modulation, pixelCount(width, height), buffer.frame.plane(0));
		buffer.lastUse = passId;
		modulation = buffer.frame.plane(0);
	}
	return Status::Ok;
}

VideoGraphRenderer::Status VideoGraphRenderer::renderRampsPicture(int owner, const VideoBusNode& node,
	int width, int height, int depth, Frame& out) {
	auto& snapshot = rampsSnapshots[owner];
	const bool pinned = snapshot.pass == passId && snapshot.incarnation == node.incarnation;
	const RampsParams& p = pinned ? snapshot.params : node.ramps;
	SignalStore* store = signalStores[owner].get();
	if (store && store->incarnation != node.incarnation) store = nullptr;
	const float* modulation = nullptr;
	std::array<SignalView, 2> views {};
	const Status status = renderRampsOperands(owner, node.incarnation, p, width, height, depth, store, views, modulation);
	if (status != Status::Ok) return status;
	if (!views[0].channels && !views[1].channels) {
		renderRamps(out, width, height, p, passFloat, modulation, &rampsGeometry);
		return Status::Ok;
	}

	const auto layerA = rampLayer(p.axisA, p.freqA, p.phaseA, p.waveA);
	const auto layerB = rampLayer(p.axisB, p.freqB, p.phaseB, p.waveB);
	const float modAmount = storeSignal(p.modAmount);
	beginGreyPicture(out, width, height, passFloat);
	withDest<StoreRule::Lround>(out, [&](auto dest) {
		coordinateRaster(width, height, views, [&](size_t i, float x, float y) {
			const float phaseA = modulation ? layerA.phase + modAmount * 2.f * (modulation[i] - 0.5f) : layerA.phase;
			const float a = rampPoint(layerA, x, y, width, height, phaseA);
			const float b = p.mix ? rampPoint(layerB, x, y, width, height, layerB.phase) : 0.f;
			dest.putGrey(i * 4u, 255.f * clamp01(mixRamps(p.mix, a, b)));
		});
	});
	return Status::Ok;
}

VideoGraphRenderer::Status VideoGraphRenderer::renderRampsOutputs(int owner, SignalStore& store, uint32_t mask,
	int width, int height, int depth) {
	const auto& p = store.node.ramps;
	const float* modulation = nullptr;
	std::array<SignalView, 2> views {};
	const Status status = renderRampsOperands(owner, store.incarnation, p, width, height, depth, &store, views, modulation);
	if (status != Status::Ok) return status;

	const auto layerA = rampLayer(p.axisA, p.freqA, p.phaseA, p.waveA);
	const auto layerB = rampLayer(p.axisB, p.freqB, p.phaseB, p.waveB);
	const float modAmount = storeSignal(p.modAmount);
	float* dest[4] {};
	for (int i = 1; i <= 4; ++i) {
		if (!(mask & (1u << i))) continue;
		auto& frame = store.out[i].frame;
		frame.begin(width, height, 1);
		dest[i - 1] = frame.plane(0);
	}
	const bool needA = dest[0] || dest[2] || dest[3];
	const bool needB = dest[1] || dest[2] || dest[3];
	coordinateRaster(width, height, views, [&](size_t i, float x, float y) {
		const float phaseA = modulation ? layerA.phase + modAmount * 2.f * (modulation[i] - 0.5f) : layerA.phase;
		const float a = needA ? storeSignal(clamp01(rampPoint(layerA, x, y, width, height, phaseA))) : 0.f;
		const float b = needB ? storeSignal(clamp01(rampPoint(layerB, x, y, width, height, layerB.phase))) : 0.f;
		if (dest[0]) dest[0][i] = a;
		if (dest[1]) dest[1][i] = b;
		if (dest[2]) dest[2][i] = storeSignal(a + b);
		if (dest[3]) dest[3][i] = storeSignal(a - b);
	});
	return Status::Ok;
}

bool VideoGraphRenderer::isSignalDelaySource(int busId) const {
	for (int hop = 0; hop < kVideoBusCount; ++hop) {
		VideoBusNode node;
		if (!videoBusReadNode(busId, node)) return false;
		if (node.type == VideoBusNodeType::FrameDelay) {
			busId = node.sourceBusId;
			continue;
		}
		if (node.type == VideoBusNodeType::OutputTap) {
			VideoBusNode owner;
			if (!videoBusReadNode(node.sourceBusId, owner) || owner.incarnation != node.tapOwnerIncarnation) return false;
			const auto* outputs = signalOutputs(owner.type);
			return outputs && node.outputTap.index > 0 && node.outputTap.index < outputs->count;
		}
		return isSignalPrimary(node.type);
	}
	return false;
}

namespace {
void resampleDelaySignal(const SignalFrame& source, SignalFrame& out) {
	const int w = out.width, h = out.height;
	const int sw = source.width, sh = source.height;
	render_pool::parallelSpan(static_cast<size_t>(h), 8u, [&](size_t first, size_t end) {
		for (size_t y = first; y < end; ++y) {
			const float sy = h > 1 ? (static_cast<float>(y) / (h - 1)) * (sh - 1) : 0.f;
			const int y0 = std::min(sh - 1, static_cast<int>(sy));
			const int y1 = std::min(sh - 1, y0 + 1);
			const float fy = sy - y0;
			for (int x = 0; x < w; ++x) {
				const float sx = w > 1 ? (static_cast<float>(x) / (w - 1)) * (sw - 1) : 0.f;
				const int x0 = std::min(sw - 1, static_cast<int>(sx));
				const int x1 = std::min(sw - 1, x0 + 1);
				const float fx = sx - x0;
				for (int c = 0; c < out.channels; ++c) {
					const float* src = source.plane(c);
					const float a = src[static_cast<size_t>(y0) * sw + x0];
					const float b = src[static_cast<size_t>(y0) * sw + x1];
					const float d = src[static_cast<size_t>(y1) * sw + x0];
					const float e = src[static_cast<size_t>(y1) * sw + x1];
					const float top = a + fx * (b - a);
					const float bottom = d + fx * (e - d);
					out.plane(c)[y * w + x] = storeSignal(top + fy * (bottom - top));
				}
			}
		}
	});
}
}

const SignalFrame& VideoGraphRenderer::delaySignalFrame(const DelayJob& job, int width, int height) {
	const SignalFrame* stored = job.past ? &job.past->signal : nullptr;
	if (stored && stored->width == width && stored->height == height) return *stored;

	auto& buffer = useSignalStore(job.busId, job.incarnation).out[0];
	if (buffer.lastUse != passId) {
		buffer.frame.begin(width, height, stored ? stored->channels : 1);
		if (stored) resampleDelaySignal(*stored, buffer.frame);
		else std::fill(buffer.frame.v.begin(), buffer.frame.v.end(), 0.f);
		buffer.lastUse = passId;
	}
	return buffer.frame;
}

SignalView VideoGraphRenderer::readDelaySignal(DelayJob& job, SignalRead read, int width, int height) {
	if (job.past ? !job.past->signal.channels : !isSignalDelaySource(job.sourceBusId)) return {};
	const auto& frame = delaySignalFrame(job, width, height);
	if (read == SignalRead::Luma && frame.channels == 3) {
		auto& buffer = useSignalStore(job.busId, job.incarnation).outputLuma[0];
		if (buffer.lastUse != passId) {
			signalToLuma(frame, buffer.frame);
			buffer.lastUse = passId;
		}
		return viewOf(buffer.frame, true);
	}
	return viewOf(frame, true);
}

namespace {
float signalSample(const float* plane, size_t pixel, float absent = 0.f) {
	return plane ? plane[pixel] : absent;
}
}

VideoGraphRenderer::Status VideoGraphRenderer::renderColorComponentsOutputs(int owner, SignalStore& store,
	uint32_t mask, int width, int height, int depth) {
	const auto& p = store.node.colorComponents;
	const bool picture = p.source == ComponentSource::Picture;
	const bool luma = p.source == ComponentSource::Luma;
	if (!store.ready) {
		if (picture) {
			const std::array<SignalOperand, 1> operands {{{p.pictureBus, SignalRead::Native}}};
			std::array<SignalView, 1> views;
			const auto status = renderOperands(owner, operands, width, height, depth, views);
			if (status != Status::Ok) return status;
			store.operands[0] = views[0];
		}
		else {
			const auto& buses = luma ? p.componentBus : p.rgbBus;
			const std::array<SignalOperand, 3> operands {{{buses[0], SignalRead::Luma},
				{buses[1], SignalRead::Luma}, {buses[2], SignalRead::Luma}}};
			const auto status = renderOperands(owner, operands, width, height, depth, store.operands);
			if (status != Status::Ok) return status;
		}
	}

	const auto& views = store.operands;
	const float* a = views[0].c[0];
	const float* b = picture ? views[0].c[1] : views[1].c[0];
	const float* c = picture ? views[0].c[2] : views[2].c[0];
	const bool axes = p.chroma == ChromaFormat::Axes;
	const float neutral = axes ? 0.5f : 0.f;
	const ChromaAxes encoding(static_cast<float>(width) / height);
	float* bus[3] {};
	float* components[6] {};
	if (mask & 1u) {
		auto& frame = store.out[0].frame;
		frame.begin(width, height, 3);
		for (int i = 0; i < 3; ++i) bus[i] = frame.plane(i);
	}
	for (int i = 0; i < 6; ++i) {
		if (!(mask & (2u << i))) continue;
		auto& frame = store.out[i + 1].frame;
		frame.begin(width, height, 1);
		components[i] = frame.plane(0);
	}

	const bool needLuma = (mask & 0x70u) != 0;
	const bool needDifferences = (mask & 0x60u) != 0;
	render_pool::parallelSpan(pixelCount(width, height), kSignalSpan, [=](size_t begin, size_t end) {
		for (size_t i = begin; i < end; ++i) {
			ColorDifferences differences {};
			std::array<float, 3> rgb;
			if (luma) {
				differences = {signalSample(a, i), signalSample(b, i, neutral), signalSample(c, i, neutral)};
				rgb = colorFromDifferences(axes ? encoding.decode(differences) : differences);
			}
			else {
				rgb = {signalSample(a, i), signalSample(b, i), signalSample(c, i)};
			}

			bool rail = false;
			for (int channel = 0; channel < 3; ++channel) {
				const float raw = rgb[channel];
				const float stored = storeSignal(raw);
				rgb[channel] = stored;
				if (luma && needLuma) rail |= !isFiniteSignal(raw) || stored != raw;
				if (bus[channel]) bus[channel][i] = stored;
				if (components[channel]) components[channel][i] = stored;
			}
			if (needLuma) {
				if (!luma || rail) {
					if (needDifferences) {
						differences = colorDifferences(rgb);
						if (axes) differences = encoding.encode(differences);
					}
					else {
						differences.luma = componentLuma(rgb);
					}
				}
				if (components[3]) components[3][i] = storeSignal(differences.luma);
				if (components[4]) components[4][i] = storeSignal(differences.blue);
				if (components[5]) components[5][i] = storeSignal(differences.red);
			}
		}
	});
	return Status::Ok;
}

VideoGraphRenderer::Status VideoGraphRenderer::renderMatrixMixerOutputs(int owner, SignalStore& store,
	uint32_t mask, int width, int height, int depth) {
	const auto& p = store.node.matrixMixer;
	auto& views = store.operands;
	if (!store.ready) {
		const std::array<SignalOperand, 3> operands {{{p.inputBus[0], SignalRead::Native},
			{p.inputBus[1], SignalRead::Native}, {p.inputBus[2], SignalRead::Native}}};
		const auto status = renderOperands(owner, operands, width, height, depth, views);
		if (status != Status::Ok) return status;
	}

	const int channels = std::max({1, views[0].channels, views[1].channels, views[2].channels});
	float* dest[3][3] {};
	for (int row = 0; row < 3; ++row) {
		if (!(mask & (1u << row))) continue;
		auto& frame = store.out[row].frame;
		frame.begin(width, height, channels);
		for (int c = 0; c < channels; ++c) dest[c][row] = frame.plane(c);
	}

	render_pool::parallelSpan(pixelCount(width, height), kSignalSpan, [&](size_t begin, size_t end) {
		for (int channel = 0; channel < channels; ++channel) {
			const auto* a = views[0].c[channel];
			const auto* b = views[1].c[channel];
			const auto* c = views[2].c[channel];
			for (size_t i = begin; i < end; ++i) {
				const float av = signalSample(a, i);
				const float bv = signalSample(b, i);
				const float cv = signalSample(c, i);
				for (int row = 0; row < 3; ++row) {
					if (dest[channel][row])
						dest[channel][row][i] = storeSignal(matrixMixerPoint(p.weight[row], p.offset[row], av, bv, cv));
				}
			}
		}
	});
	return Status::Ok;
}

VideoGraphRenderer::Status VideoGraphRenderer::renderBandSeparatorOutputs(int owner, SignalStore& store,
	uint32_t mask, int width, int height, int depth) {
	const auto& p = store.node.bandSeparator;
	if (!store.ready) {
		const std::array<SignalOperand, 1> operands {{{p.inputBus, SignalRead::Native}}};
		std::array<SignalView, 1> views;
		const auto status = renderOperands(owner, operands, width, height, depth, views);
		if (status != Status::Ok) return status;
		store.operands[0] = views[0];
	}

	const auto view = store.operands[0];
	const bool maskMode = p.output == BandOutput::Mask;
	const int channels = maskMode ? 1 : std::max(1, view.channels);
	const BandThresholds thresholds(p);
	float* dest[3][3] {};
	for (int band = 0; band < 3; ++band) {
		if (!(mask & (1u << band))) continue;
		auto& frame = store.out[band].frame;
		frame.begin(width, height, channels);
		for (int c = 0; c < channels; ++c) dest[band][c] = frame.plane(c);
	}

	render_pool::parallelSpan(pixelCount(width, height), kSignalSpan, [=](size_t begin, size_t end) {
		for (size_t i = begin; i < end; ++i) {
			BandWeights weights {};
			if (view.channels) {
				const float luma = view.channels == 1 ? view.c[0][i]
					: componentLuma({view.c[0][i], view.c[1][i], view.c[2][i]});
				weights = bandWeights(luma, thresholds);
			}
			const float byOutput[] {weights.middle, weights.dark, weights.light};
			for (int c = 0; c < channels; ++c) {
				const float level = maskMode ? 1.f : signalSample(view.c[c], i);
				for (int band = 0; band < 3; ++band)
					if (dest[band][c]) dest[band][c][i] = storeSignal(level * byOutput[band]);
			}
		}
	});
	return Status::Ok;
}

VideoGraphRenderer::Status VideoGraphRenderer::renderChromaKeyerOutputs(int owner, SignalStore& store,
	uint32_t mask, int width, int height, int depth) {
	const auto& p = store.node.chromaKeyer;
	auto& views = store.operands;
	if (!store.ready) {
		const std::array<SignalOperand, 2> operands {{{p.frontBus, SignalRead::Native}, {p.backBus, SignalRead::Native}}};
		std::array<SignalView, 2> resolved;
		const auto status = renderOperands(owner, operands, width, height, depth, resolved);
		if (status != Status::Ok) return status;
		std::copy(resolved.begin(), resolved.end(), views.begin());
	}
	const auto front = views[0];
	const auto back = views[1];
	float* composite[3] {};
	float* matte = nullptr;
	if (mask & 1u) {
		auto& frame = store.out[0].frame;
		frame.begin(width, height, 3);
		for (int c = 0; c < 3; ++c) composite[c] = frame.plane(c);
	}
	if (mask & 2u) {
		auto& frame = store.out[1].frame;
		frame.begin(width, height, 1);
		matte = frame.plane(0);
	}
	auto replacement = [&](const std::array<float, 3>& source) {
		auto keyChannel = [](float v) { return isFiniteSignal(v) ? clamp01(v) : 0.f; };
		const std::array<float, 3> rgb {keyChannel(source[0]), keyChannel(source[1]), keyChannel(source[2])};
		const float peak = std::max({rgb[0], rgb[1], rgb[2]});
		const float delta = peak - std::min({rgb[0], rgb[1], rgb[2]});
		if (delta <= 1e-6f) return 0.f;
		if (p.mode == ChromaKeyMode::Hue) {
			float hue, saturation, value;
			rgbToHsv(rgb[0], rgb[1], rgb[2], hue, saturation, value);
			if (saturation < p.minSaturation) return 0.f;
			return chromaSelection(chromaHueDistance(hue, p.hue), p);
		}
		if (delta / peak < p.minSaturation) return 0.f;
		const float distance = chromaDominance(rgb, peak, static_cast<int>(p.mode));
		return distance <= 1.f ? chromaSelection(distance, p) : 0.f;
	};

	render_pool::parallelSpan(pixelCount(width, height), kSignalSpan, [&](size_t begin, size_t end) {
		for (size_t i = begin; i < end; ++i) {
			const std::array<float, 3> rgb {signalSample(front.c[0], i), signalSample(front.c[1], i),
				signalSample(front.c[2], i)};
			float weight = back.channels ? 1.f : 0.f;
			if (front.channels) {
				weight = replacement(rgb);
				if (!isFiniteSignal(weight)) weight = 0.f;
				if (p.invert) weight = 1.f - weight;
			}
			if (matte) matte[i] = storeSignal(weight);
			if (composite[0]) {
				for (int c = 0; c < 3; ++c)
					composite[c][i] = storeSignal(chromaComposite(rgb[c], signalSample(back.c[c], i), weight));
			}
		}
	});
	return Status::Ok;
}
