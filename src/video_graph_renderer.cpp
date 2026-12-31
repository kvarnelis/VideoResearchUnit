#include "video_graph_renderer.hpp"
#include "scope_capture.hpp"
#include "video_clock.hpp"
#include "video_bus.hpp"
#include "video_external_frame.hpp"
#include "freeze_frame_store.hpp"
#include "signal_ring.hpp"
#include "inverse_map.hpp"
#include "cv_param.hpp"
#include "deflection_yoke_math.hpp"
#include "focus_filter.hpp"
#include "raster_scan.hpp"
#include "raster_capture.hpp"
#include "render_pool.hpp"
#include "shared_frame_pool.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <limits>
#include <mutex>
#include <thread>
#include <type_traits>

namespace {
constexpr float kPi = 3.14159265358979323846f;
// Slope of the tone curve for Scope Trace.
constexpr float kScopeToneK = 1.6f;
// Energy gain of the Scope Trace beam. BEAM sets the width of the spot and nothing else, so the gain
// is one fixed number. It was chosen so that a horizontal or vertical line at the default BEAM (0.4,
// sigma 1.5 px) has about the brightest pixel the old gain (0.6 + 0.8 x BEAM = 0.92, two-tap linear
// spot) gave it, and that is all it holds. tests/bus_test.cpp draws both and compares the mean over
// 16 sub-pixel positions of the brightest pixel: at BEAM 0.4 the new line is 1.013 (horizontal) and
// 1.003 (vertical) times the old one, and a diagonal is 0.81. Per pixel of path the new line carries
// 2.6 / (0.6 + 0.8 x BEAM) times the old light: 2.8 times at the default.
constexpr float kScopeBeamGain = 2.6f;
}

thread_local VideoGraphRenderer::ProfileSink VideoGraphRenderer::profileSink = nullptr;

void VideoGraphRenderer::setProfileSink(ProfileSink sink) {
	profileSink = sink;
}

const VideoGraphRenderer::Frame& VideoGraphRenderer::floatInput(const Frame& src) {
	if (src.isFloat()) return src;
	widened.beginF32(src.size());
	bytesToFloat(src.data(), widened.f.data(), src.size());
	return widened;
}

const VideoGraphRenderer::Frame& VideoGraphRenderer::renderBus(int busId, int width, int height) {
	signal = false;
	cycle = false;
	readContended = false;
	if (width <= 0 || height <= 0) {
		return none;
	}

	beginPass();
	deepest = 0;
	const Frame* root = nullptr;
	const Status status = renderNode(busId, width, height, 0, root);
	readContended = status == Status::Contended;
	if (delayJobCount > 0) drawDelaySources(width, height);
	if (status == Status::Ok) {
		// A private render ends its pass here. Keep a copy for cycle/contended reads.
		lastGood.beginU8(root->count());
		root->copyBytesTo(lastGood);
		lastGoodBus = busId;
		lastGoodWidth = width;
		lastGoodHeight = height;
		signal = true;
		return lastGood;
	}

	// A read the writer kept interrupting says nothing about the bus: hold the last picture for this frame.
	if (status == Status::Cycle || status == Status::Contended) {
		cycle = status == Status::Cycle;
		if (busId == lastGoodBus && width == lastGoodWidth && height == lastGoodHeight && !lastGood.empty()) {
			signal = true;
			return lastGood;
		}
	}
	return none;
}

void VideoGraphRenderer::beginPass() {
	++passId;
	expireSignalStores();
	profileChildren = 0.0;
	passFloat = fullPrecision.load(std::memory_order_relaxed);
	renderCounts.fill(0);
	for (int i = 0; i < delayJobCount; ++i) delayJobs[i].past.reset();
	retiredDelayFrames.clear();
	delayJobCount = 0;
	delayJobNext = 0;
}

VideoGraphRenderer::Status VideoGraphRenderer::renderBusInPass(int busId, int width, int height, Frame& out, bool keepFloatPlane) {
	signal = false;
	cycle = false;
	readContended = false;
	if (width <= 0 || height <= 0) {
		return Status::Empty;
	}
	deepest = 0;
	const Frame* root = nullptr;
	const Status status = renderNode(busId, width, height, 0, root);
	readContended = status == Status::Contended;
	if (delayJobNext < delayJobCount) {
		drawDelaySources(width, height);
	}
	if (status == Status::Ok) {
		// The service owns an independent picture that may outlive this pass and renderer.
		if (root->isFloat()) {
			out.beginU8(root->f.size());
			floatToBytes(root->f.data(), out.data(), root->f.size());
		}
		else {
			out.copyFrom(*root);
		}
		if (keepFloatPlane && root->isFloat()) out.precise = root->f;
		else out.precise.clear();
		signal = true;
	}
	else if (status == Status::Cycle) {
		cycle = true;
	}
	return status;
}

VideoGraphRenderer::Status VideoGraphRenderer::renderNode(int busId, int width, int height, int depth, const Frame*& result) {
	result = nullptr;
	if (depth > kMaxDepth) {
		return Status::Cycle;
	}

	// Shared taps: borrow the completed picture for this pass. Its stateful nodes
	// (Feedback, Freeze Frame, Scope Trace and the CRT beam nodes) therefore advance once per pass.
	const bool inRange = busId >= 0 && busId <= kVideoBusCount;
	if (inRange && memoIsCurrent(busId) && !onStack[static_cast<size_t>(busId)]) {
		const size_t index = static_cast<size_t>(busId);
		if (memoSignal[index] && onStack[signalRoutes[index].owner]) return Status::Cycle;
		// A fresh render would have walked memoHeight levels further down from here.
		if (depth + memoHeight[index] > kMaxDepth) {
			return Status::Cycle;
		}
		deepest = std::max(deepest, depth + memoHeight[index]);
		result = tap[index];
		return Status::Ok;
	}

	if (inRange && signalRouteIsCurrent(busId)) {
		return renderSignalPicture(busId, nullptr, width, height, depth, result);
	}

	VideoBusNode node;
	bool contended = false;
	if (!videoBusReadNode(busId, node, &contended)) {
		return contended ? Status::Contended : Status::Empty;
	}

	if (onStack[static_cast<size_t>(busId)]) {
		return Status::Cycle;
	}
	if (node.type == VideoBusNodeType::OutputTap || isSignalPrimary(node.type)) {
		return renderSignalPicture(busId, &node, width, height, depth, result);
	}

	onStack[static_cast<size_t>(busId)] = true;
	const int outerDeepest = deepest;
	deepest = depth;
	const size_t index = static_cast<size_t>(busId);
	using Clock = std::chrono::steady_clock;
	const auto start = profileSink ? Clock::now() : Clock::time_point{};
	const double outerTime = profileChildren;
	profileChildren = 0.0;
	const Status status = renderNodeBody(busId, node, width, height, depth, memo[index]);
	if (profileSink) {
		const double elapsed = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
		memoProfileType[index] = node.type;
		profileSink(busId, node.type, width, height, elapsed - profileChildren, 0);
		profileChildren = outerTime + elapsed;
	}
	const int height2 = deepest - depth;
	deepest = std::max(outerDeepest, deepest);
	onStack[static_cast<size_t>(busId)] = false;
	++renderCounts[static_cast<size_t>(busId)];
	if (status == Status::Ok) {
		// A generator keeps its own output for feedback, so borrow that plane directly.
		result = node.type == VideoBusNodeType::Generator ? &generatorEngines[index]->frame() : &memo[index];
		tap[index] = result;
		memoPass[index] = passId;
		memoHeight[index] = height2;
		memoIncarnation[index] = node.incarnation;
		memoSignal[index] = false;
	}
	return status;
}

// Picture as modulation (docs/architecture.md, "Picture as modulation"). Draws `modBusId` through the ordinary walk, at
// this node's size and one level below it, so it is counted in the depth limit, caught by the cycle check and drawn
// once per pass when something else reads it too. Then it keeps the brightness of every pixel in modLuma, 0..1
// (Rec. 709 weights as the Keyer's, read from a byte or a float picture; a float picture is not rounded).
//
// `luma` is left null, and the caller runs its own code unchanged, when there is no modulation: no bus, the node's
// own bus, an amount of zero, a bus that has no picture, or a picture of the wrong size. Cycles and contended reads propagate to the root. The buffer is shared by every node: it is filled after the nested draw is
// finished and used before the caller returns, so no other node writes it in between.
VideoGraphRenderer::Status VideoGraphRenderer::renderModulation(int ownBusId, int modBusId, float amount, int width, int height, int depth, const float*& luma) {
	luma = nullptr;
	if (modBusId <= 0 || modBusId == ownBusId || !(std::fabs(amount) > 1e-6f)) {
		return Status::Ok;
	}
	const Frame* picture = nullptr;
	const Status status = renderNode(modBusId, width, height, depth + 1, picture);
	if (status == Status::Cycle || status == Status::Contended) {
		return status;
	}
	const size_t pixels = static_cast<size_t>(width) * static_cast<size_t>(height);
	if (status != Status::Ok || picture->count() != pixels * 4u) {
		return Status::Ok;
	}
	modLuma.resize(pixels);
	float* outLuma = modLuma.data();
	withSource(*picture, [&](auto src) {
		render_pool::parallelSpan(pixels, 16384u, [src, outLuma](size_t begin, size_t end) {
			for (size_t p = begin; p < end; ++p) {
				const size_t i = p * 4u;
				outLuma[p] = clamp01((src[i + 0] * 0.2126f + src[i + 1] * 0.7152f + src[i + 2] * 0.0722f) / 255.f);
			}
		});
	});
	luma = modLuma.data();
	return Status::Ok;
}

VideoGraphRenderer::Status VideoGraphRenderer::renderNodeBody(int busId, const VideoBusNode& node, int width, int height, int depth, Frame& out) {
	switch (node.type) {
	case VideoBusNodeType::Generator: {
		const size_t index = static_cast<size_t>(busId);
		if (!generatorEngines[index]) {
			generatorEngines[index] = std::make_unique<PreviewVideoEngine>();
		}
		PreviewVideoEngine& engine = *generatorEngines[index];
		const float* fmLuma = nullptr;
		const Status modulation = renderModulation(busId, node.generator.fmBusId, node.generator.fmAmount, width, height, depth, fmLuma);
		if (modulation != Status::Ok) return modulation;
		engine.render(width, height, node.generator, passFloat, fmLuma);
		return engine.frame().hasPixels() ? Status::Ok : Status::Empty;
	}

	case VideoBusNodeType::Ramps:
		return renderRampsPicture(busId, node, width, height, depth, out);

	case VideoBusNodeType::Shapes:
		if ((node.shapes.coordXBus && node.shapes.coordXBus != busId)
			|| (node.shapes.coordYBus && node.shapes.coordYBus != busId)) {
			return renderShapesCoordinates(busId, node.shapes, width, height, depth, out);
		}
		renderShapes(out, width, height, node.shapes, passFloat);
		return Status::Ok;

	case VideoBusNodeType::Raster: {
		const auto& params = node.raster;
		auto& held = rasterPictures[static_cast<size_t>(busId)];
		raster_scan::prepare(held, width, height, params.captureId);
		if (params.slow > 1) {
			if (rasterCaptureReadSince(params.slotId, params.captureId, held.lastFrame, scopeWindow)) {
				raster_scan::paintSince(held, width, height, scopeWindow, params);
			}
		}
		else if (rasterCaptureReadField(params.slotId, params.captureId, std::max(params.lines, 1), scopeWindow)) {
			// Paint all and only the samples in the newest complete field.
			held.lastFrame = INT64_MIN;
			raster_scan::paintSince(held, width, height, scopeWindow, params);
		}
		out.assign(held.pic.begin(), held.pic.end());
		return Status::Ok;
	}

	case VideoBusNodeType::ExternalFrame: {
		externalFrame = videoExternalFrameReadShared(node.externalFrameId);
		if (!externalFrame) {
			return Status::Empty;
		}
		const auto sourceWidth = externalFrame->width;
		const auto sourceHeight = externalFrame->height;
		const float pixelAspect = std::isfinite(externalFrame->pixelAspect) && externalFrame->pixelAspect > 0.f ?
			externalFrame->pixelAspect : 1.f;
		const bool squarePixels = pixelAspect == 1.f;
		if (externalFrame->preserveAspect &&
			(!squarePixels || static_cast<int64_t>(sourceWidth) * height != static_cast<int64_t>(sourceHeight) * width)) {
			int fitWidth = width;
			int fitHeight = height;
			if (squarePixels) {
				const double scale = std::min(static_cast<double>(width) / sourceWidth,
											  static_cast<double>(height) / sourceHeight);
				fitWidth = std::clamp(static_cast<int>(std::lround(scale * sourceWidth)), 1, width);
				fitHeight = std::clamp(static_cast<int>(std::lround(scale * sourceHeight)), 1, height);
			}
			else {
				const double displayWidth = static_cast<double>(sourceWidth) * pixelAspect;
				const double displayHeight = static_cast<double>(sourceHeight);
				const double scale = std::min(static_cast<double>(width) / displayWidth,
											  static_cast<double>(height) / displayHeight);
				fitWidth = std::clamp(static_cast<int>(std::lround(scale * displayWidth)), 1, width);
				fitHeight = std::clamp(static_cast<int>(std::lround(scale * displayHeight)), 1, height);
			}
			if (fitWidth == width && fitHeight == height) {
				resampleInto(externalFrame->rgba, sourceWidth, sourceHeight, out, width, height);
				return Status::Ok;
			}
			resampleInto(externalFrame->rgba, sourceWidth, sourceHeight, externalFitted, fitWidth, fitHeight);
			out.beginU8(static_cast<size_t>(width) * height * 4);
			std::fill(out.begin(), out.end(), 0);
			for (size_t i = 3; i < out.size(); i += 4) out[i] = 255;
			const size_t left = (width - fitWidth) / 2;
			const size_t top = (height - fitHeight) / 2;
			for (int y = 0; y < fitHeight; ++y) {
				std::copy_n(externalFitted.data() + static_cast<size_t>(y) * fitWidth * 4, fitWidth * 4,
						    out.data() + ((top + y) * width + left) * 4);
			}
			return Status::Ok;
		}
		if (externalFrame->width == width && externalFrame->height == height) {
			out.beginU8(externalFrame->rgba.size());
			shared_frame_pool::copyVector(externalFrame->rgba, static_cast<std::vector<unsigned char>&>(out));
		}
		else {
			resampleInto(externalFrame->rgba, externalFrame->width, externalFrame->height, out, width, height);
		}
		return out.empty() ? Status::Empty : Status::Ok;
	}

	case VideoBusNodeType::ScopeTrace:
		return renderScopeTraceFrame(busId, width, height, node.scopeTraceSlotId, node.scopeTrace, out) ? Status::Ok : Status::Empty;

	case VideoBusNodeType::LayeredColorizer: {
		const Frame* pictures[4] {};
		bool hasPicture = false;
		for (int i = 0; i < 4; ++i) {
			const int source = node.layeredColorizer.layers[i].sourceBusId;
			if (source <= 0) continue;
			const Status child = renderNode(source, width, height, depth + 1, pictures[i]);
			if (child == Status::Cycle || child == Status::Contended) return child;
			hasPicture |= child == Status::Ok;
		}
		if (!hasPicture) return Status::Empty;
		renderLayeredColorizerFrame(pictures, out, width, height, node.layeredColorizer);
		return Status::Ok;
	}

	case VideoBusNodeType::DeflectionYoke:
	case VideoBusNodeType::LineField:
	case VideoBusNodeType::ColorLab:
	case VideoBusNodeType::Colorizer:
	case VideoBusNodeType::Keyer:
	case VideoBusNodeType::WaveShaper:
	case VideoBusNodeType::Feedback:
	case VideoBusNodeType::Rotator:
	case VideoBusNodeType::Focus:
	case VideoBusNodeType::FreezeFrame: {
		const Frame* input = nullptr;
		const Status child = renderNode(node.sourceBusId, width, height, depth + 1, input);
		if (child != Status::Ok) return child;
		const Frame& src = *input;
		// MOD IN (Color Lab, Keyer): a second picture whose brightness, at each pixel, offsets one control.
		const float* modLuma = nullptr;
		if (node.type == VideoBusNodeType::ColorLab || node.type == VideoBusNodeType::Keyer) {
			const bool lab = node.type == VideoBusNodeType::ColorLab;
			const Status modulation = renderModulation(busId, lab ? node.colorLab.modBusId : node.keyer.modBusId, lab ? node.colorLab.modAmount : node.keyer.modAmount, width, height, depth, modLuma);
			if (modulation != Status::Ok) {
				return modulation;
			}
		}
		switch (node.type) {
		case VideoBusNodeType::DeflectionYoke: {
			// Resolve both before touching the shared map buffers. Either input
			// can itself contain another Yoke, the main source or a delay.
			const auto& y = node.deflectionYoke;
			const Frame* maps[2] {};
			for (int a = 0; a < 2; ++a) {
				if (y.modBus[a] <= 0 || y.modBus[a] == busId || y.modAmount[a] == 0.f) continue;
				const Status st = renderNode(y.modBus[a], width, height, depth + 1, maps[a]);
				if (st == Status::Cycle || st == Status::Contended) return st;
				if (st != Status::Ok) maps[a] = nullptr;
			}
			renderDeflectionYokeFrame(busId, src, out, width, height, y, maps);
			break;
		}
		case VideoBusNodeType::LineField: renderLineFieldFrame(src, out, width, height, node.lineField); break;
		case VideoBusNodeType::ColorLab: renderColorLabFrame(src, out, width, height, node.colorLab, modLuma); break;
		case VideoBusNodeType::Colorizer: renderColorizerFrame(src, out, width, height, node.colorizer); break;
		case VideoBusNodeType::Keyer: renderKeyerFrame(src, out, width, height, node.keyer, modLuma); break;
		case VideoBusNodeType::WaveShaper: renderWaveShaperFrame(src, out, width, height, node.waveShaper); break;
		case VideoBusNodeType::Feedback: renderFeedbackFrame(src, out, width, height, node.feedback); break;
		case VideoBusNodeType::Rotator: renderRotatorFrame(src, out, width, height, node.rotator); break;
		case VideoBusNodeType::Focus: renderFocusFrame(src, out, width, height, node.focus); break;
		case VideoBusNodeType::FreezeFrame: renderFreezeFrame(src, out, width, height, node.freezeFrame); break;
		default: return Status::Empty;
		}
		return Status::Ok;
	}

	case VideoBusNodeType::ScanProcessor: {
		const Frame* src = nullptr;
		const Status child = renderNode(node.sourceBusId, width, height, depth + 1, src);
		if (child != Status::Ok) return child;
		// No LIFT IN picture means the main picture lifts itself.
		const Frame* lift = nullptr;
		if (node.scanProcessor.liftBusId > 0) {
			const Status status = renderNode(node.scanProcessor.liftBusId, width, height, depth + 1, lift);
			if (status == Status::Cycle || status == Status::Contended) return status;
		}
		renderScanProcessorFrame(busId, *src, lift, out, width, height, node.scanProcessor);
		return Status::Ok;
	}

	case VideoBusNodeType::BusMixer: {
		const BusMixerParams& mixer = node.busMixer;
		const Frame* a = nullptr;
		const Status aStatus = renderNode(node.sourceBusId, width, height, depth + 1, a);
		if (aStatus != Status::Ok) {
			return aStatus;
		}

		// B absent (unpatched, empty or 0): the output is A alone.
		const Frame* b = nullptr;
		const Status bStatus = mixer.busB > 0 ? renderNode(mixer.busB, width, height, depth + 1, b) : Status::Empty;
		if (bStatus == Status::Cycle || bStatus == Status::Contended) {
			return bStatus;
		}
		if (bStatus != Status::Ok) {
			out.copyFrom(*a);
			return Status::Ok;
		}

		const bool needMatte = mixer.matteBus > 0 && (mixer.mode == 6 || mixer.matteAmount > 0.0001f);
		const Frame* matte = nullptr;
		if (needMatte) {
			const Frame* m = nullptr;
			const Status mStatus = renderNode(mixer.matteBus, width, height, depth + 1, m);
			if (mStatus == Status::Cycle || mStatus == Status::Contended) {
				return mStatus;
			}
			if (mStatus == Status::Ok) {
				matte = m;
			}
		}

		renderBusMixerFrame(*a, *b, matte, out, width, height, mixer);
		return Status::Ok;
	}

	case VideoBusNodeType::VideoMixer:
		return renderVideoMixerNode(node.videoMixer, width, height, depth, out);

	case VideoBusNodeType::FrameDelay: {
		const auto& job = readFrameDelay(busId, node);
		if (job.past && job.past->signal.channels) {
			signalToPicture(delaySignalFrame(job, width, height), passFloat, out);
		}
		else {
			renderFrameDelayLeaf(job.past.get(), out, width, height);
		}
		return Status::Ok;
	}

	default:
		return Status::Empty;
	}
}

VideoGraphRenderer::DelayJob& VideoGraphRenderer::readFrameDelay(int busId, const VideoBusNode& node) {
	if (delayQueued[busId] == passId) {
		auto& existing = delayJobs[delayJobIndex[busId]];
		if (existing.incarnation == node.incarnation && existing.readPass == passId) return existing;
		if (static_cast<int>(delayJobIndex[busId]) < delayJobNext && delayJobCount < kMaxDelayJobs) {
			delayJobIndex[busId] = static_cast<unsigned>(delayJobCount++);
		}
		else if (existing.past) {
			retiredDelayFrames.push_back(std::move(existing.past));
		}
	}
	else {
		delayQueued[busId] = passId;
		if (delayJobCount < kMaxDelayJobs) {
			delayJobIndex[busId] = static_cast<unsigned>(delayJobCount++);
		}
		else {
			delayJobIndex[busId] = static_cast<unsigned>(kMaxDelayJobs - 1);
			if (delayJobs[delayJobIndex[busId]].past) {
				retiredDelayFrames.push_back(std::move(delayJobs[delayJobIndex[busId]].past));
			}
		}
	}
	auto& job = delayJobs[delayJobIndex[busId]];
	const auto& p = node.frameDelay;
	const int frames = std::clamp(p.frames, 1, kFrameDelayMaxFrames);
	job = {busId, node.sourceBusId, p, node.incarnation,
		frameRingReadDelayTick(p.ringSlotId, p.clearCounter, p.frameCounter, frames), passId};
	return job;
}

void VideoGraphRenderer::renderFrameDelayLeaf(const FrameRingFrame* delayPrev, Frame& out, int width, int height) {
	if (delayPrev) {
		const bool stored32 = !delayPrev->rgbaF.empty() && delayPrev->rgba.empty();
		if (stored32 && passFloat) {
			// A picture stored as floats comes back as floats: the delay passes it on with nothing rounded.
			out.beginF32(static_cast<size_t>(width) * static_cast<size_t>(height) * 4u);
			if (delayPrev->width == width && delayPrev->height == height) shared_frame_pool::copyVector(delayPrev->rgbaF, out.f);
			else resampleIntoF(delayPrev->rgbaF, delayPrev->width, delayPrev->height, out.f, width, height);
			return;
		}
		if (stored32) {
			if (delayPrev->width == width && delayPrev->height == height) {
				out.beginU8(delayPrev->rgbaF.size());
				floatToBytes(delayPrev->rgbaF.data(), out.data(), delayPrev->rgbaF.size());
			}
			else {
				delayBytes.resize(delayPrev->rgbaF.size());
				floatToBytes(delayPrev->rgbaF.data(), delayBytes.data(), delayPrev->rgbaF.size());
				resampleInto(delayBytes, delayPrev->width, delayPrev->height, out, width, height);
			}
			return;
		}
		if (delayPrev->width == width && delayPrev->height == height) {
			out.beginU8(delayPrev->rgba.size());
			shared_frame_pool::copyVector(delayPrev->rgba, static_cast<std::vector<unsigned char>&>(out));
		}
		else {
			resampleInto(delayPrev->rgba, delayPrev->width, delayPrev->height, out, width, height);
		}
		return;
	}
	// Nothing is stored that has ever been old enough (start, a clear, or a source that has only just appeared): black.
	out.assign(static_cast<size_t>(width) * static_cast<size_t>(height) * 4u, 0);
	for (size_t i = 3; i < out.size(); i += 4u) {
		out[i] = 255;
	}
}

void VideoGraphRenderer::drawDelaySources(int width, int height) {
	const int outerDeepest = deepest;
	// The list may grow while it is worked through: a source can hold other delays.
	while (delayJobNext < delayJobCount) {
		const DelayJob job = delayJobs[static_cast<size_t>(delayJobNext++)];
		const FrameDelayParams& p = job.params;
		if (!frameRingDelayNeedsPicture(p.ringSlotId, p.clearCounter, p.frameCounter, width, height)) continue;
		deepest = 0;
		// Draw the signed root at depth zero. This loop already drains the queue
		// that a public signal root would drain, including jobs added by this read.
		SignalView source;
		const Status signedStatus = renderSignalOperand(0, job.sourceBusId, SignalRead::Native, width, height, 0, source, true);
		if (signedStatus == Status::Ok) {
			const int frames = std::clamp(p.frames, 1, kFrameDelayMaxFrames);
			if (frameRingPushDelaySignal(p.ringSlotId, p.clearCounter, p.frameCounter, frames, source, width, height)) {
				signalToPicture(source, width, height, false, delayFallbackPicture);
				frameRingPushDelayClippedSignal(p.ringSlotId, p.clearCounter, p.frameCounter, delayFallbackPicture, width, height);
			}
			if (profileSink) profileSink(job.busId, VideoBusNodeType::FrameDelay, width, height, -1.0, frameRingSignalBytes(p.ringSlotId));
			continue;
		}
		if (signedStatus != Status::Empty) continue;
		const Frame* done = nullptr;
		if (renderNode(job.sourceBusId, width, height, 0, done) != Status::Ok) continue;
		if (done->isFloat()) {
			const int frames = std::clamp(p.frames, 1, kFrameDelayMaxFrames);
			if (!frameRingDelayNeedsBytes(p.ringSlotId, p.clearCounter, p.frameCounter, frames, done->f, width, height)) continue;
			done->copyBytesTo(delayBytes);
			frameRingPushDelayBytes(p.ringSlotId, p.clearCounter, p.frameCounter, delayBytes, width, height, true);
		}
		else {
			frameRingPushDelayBytes(p.ringSlotId, p.clearCounter, p.frameCounter, *done, width, height, false);
		}
	}
	deepest = outerDeepest;
}

void VideoGraphRenderer::resampleInto(const std::vector<unsigned char>& src, int srcWidth, int srcHeight, Frame& out, int width, int height) {
	prepare(out, width, height);
	render_pool::parallelSpan(static_cast<size_t>(height), 8u, [&](size_t first, size_t last) {
		// By-value sizes let the compiler hoist the coordinate divisions as it did in the serial loop.
		// Read through the capture they round differently under the release maths flags.
		const int outWidth = width, outHeight = height, inWidth = srcWidth, inHeight = srcHeight;
		for (int y = static_cast<int>(first); y < static_cast<int>(last); ++y) {
			const float sourceY = outHeight > 1 ? (static_cast<float>(y) / static_cast<float>(outHeight - 1)) * static_cast<float>(inHeight - 1) : 0.f;
			for (int x = 0; x < outWidth; ++x) {
				const float sourceX = outWidth > 1 ? (static_cast<float>(x) / static_cast<float>(outWidth - 1)) * static_cast<float>(inWidth - 1) : 0.f;
				const size_t index = (static_cast<size_t>(y) * static_cast<size_t>(outWidth) + static_cast<size_t>(x)) * 4u;
				sampleBilinear(src, inWidth, inHeight, sourceX, sourceY, &out[index]);
			}
		}
	});
}

void VideoGraphRenderer::resampleIntoF(const std::vector<float>& src, int srcWidth, int srcHeight, std::vector<float>& out, int width, int height) {
	out.resize(static_cast<size_t>(width) * static_cast<size_t>(height) * 4u);
	render_pool::parallelSpan(static_cast<size_t>(height), 8u, [&](size_t first, size_t last) {
		// By-value sizes, as in resampleInto.
		const int outWidth = width, outHeight = height, inWidth = srcWidth, inHeight = srcHeight;
		for (int y = static_cast<int>(first); y < static_cast<int>(last); ++y) {
			const float sourceY = outHeight > 1 ? (static_cast<float>(y) / static_cast<float>(outHeight - 1)) * static_cast<float>(inHeight - 1) : 0.f;
			for (int x = 0; x < outWidth; ++x) {
				const float sourceX = outWidth > 1 ? (static_cast<float>(x) / static_cast<float>(outWidth - 1)) * static_cast<float>(inWidth - 1) : 0.f;
				const size_t index = (static_cast<size_t>(y) * static_cast<size_t>(outWidth) + static_cast<size_t>(x)) * 4u;
				sampleBilinearF(src, inWidth, inHeight, sourceX, sourceY, &out[index]);
			}
		}
	});
}

// The beam layer's output: the tone-mapped energy plus glow (in `glow`) as bytes, or as floats in full precision.
void VideoGraphRenderer::toneMapOutput(const crt::EnergyField& energy, float k, Frame& out, int width, int height) {
	if (passFloat) {
		out.beginF32(static_cast<size_t>(width) * static_cast<size_t>(height) * 4u);
		crt::toneMapF(energy, &glow, k, out.f.data());
		return;
	}
	prepare(out, width, height);
	crt::toneMap(energy, &glow, k, out.data());
}

// Starts the picture a converted node produces: a float frame while the pass is in full precision, else bytes.
void VideoGraphRenderer::beginOutput(Frame& out, size_t count) const {
	if (passFloat) out.beginF32(count);
	else out.beginU8(count);
}

void VideoGraphRenderer::prepare(Frame& frame, int width, int height) {
	const size_t byteCount = static_cast<size_t>(width) * static_cast<size_t>(height) * 4u;
	if (frame.size() != byteCount) {
		frame.assign(byteCount, 0);
	}
}

void VideoGraphRenderer::renderColorLabFrame(const Frame& source, Frame& out, int width, int height, const ColorLabParams& params, const float* modLuma) {
	const size_t byteCount = static_cast<size_t>(width) * static_cast<size_t>(height) * 4u;
	beginOutput(out, byteCount);
	const float mix = clamp01(params.mix);
	const float hueShift = params.hue;
	const float sat = std::clamp(params.saturation, 0.f, 2.f);
	const float bright = std::clamp(params.brightness, 0.f, 2.f);
	const float contrast = std::clamp(params.contrast, 0.f, 2.f);
	const float posterize = clamp01(params.posterize);
	const float solarize = clamp01(params.solarize);
	const bool neutralAdjustments = fract(hueShift) == 0.f && sat == 1.f && bright == 1.f
		&& contrast == 1.f && posterize <= 0.0001f && solarize <= 0.0001f && !params.invert;
	const int channelOrder[4][3] = {{0, 1, 2}, {1, 0, 2}, {1, 2, 0}, {2, 0, 1}};
	const int* order = channelOrder[params.channelMode >= 1 && params.channelMode <= 3 ? params.channelMode : 0];
	const int steps = std::clamp(static_cast<int>(2.f + posterize * 30.f), 2, 32);
	withSource(source, [&](auto src) {
		withDest<StoreRule::Truncate>(out, [&](auto dst) {
			// In a float picture the colour is not cut to a byte between the HSV step and the contrast step.
			constexpr bool toFloat = std::is_same<decltype(dst), FloatDest>::value;
			render_pool::parallelSpan(byteCount, 4u * 8192u, [&](size_t spanBegin, size_t spanEnd) {
			for (size_t i = spanBegin; i < spanEnd; i += 4u) {
				if (mix == 0.f || (neutralAdjustments &&
					(modLuma == nullptr || params.modAmount == 0.f || modLuma[i / 4u] == 0.5f))) {
					for (size_t channel = 0; channel < 3; ++channel) {
						const float dry = src[i + channel];
						const float wet = src[i + order[channel]];
						dst.put(i + channel, mix == 1.f ? wet : dry + (wet - dry) * mix);
					}
					dst.put(i + 3, 255.f);
					continue;
				}
				float r = src[i + 0] / 255.f;
				float g = src[i + 1] / 255.f;
				float b = src[i + 2] / 255.f;
				if (params.channelMode == 1) std::swap(r, g);
				else if (params.channelMode == 2) { float t = r; r = g; g = b; b = t; }
				else if (params.channelMode == 3) { float t = r; r = b; b = g; g = t; }
				float h = 0.f, sv = 0.f, v = 0.f;
				rgbToHsv(r, g, b, h, sv, v);
				// MOD IN: the picture shifts the hue, half a turn either way at full amount.
				h = modLuma != nullptr ? fract(h + hueShift + params.modAmount * (modLuma[i / 4u] - 0.5f)) : fract(h + hueShift);
				sv = clamp01(sv * sat);
				v = clamp01(v * bright);
				if (toFloat) {
					float rr = 0.f, gg = 0.f, bb = 0.f;
					hsvToRgb255(h, sv, v, rr, gg, bb);
					r = rr / 255.f; g = gg / 255.f; b = bb / 255.f;
				}
				else {
					unsigned char rr = 0, gg = 0, bb = 0;
					hsvToRgb(h, sv, v, rr, gg, bb);
					r = rr / 255.f; g = gg / 255.f; b = bb / 255.f;
				}
				r = clamp01((r - 0.5f) * contrast + 0.5f);
				g = clamp01((g - 0.5f) * contrast + 0.5f);
				b = clamp01((b - 0.5f) * contrast + 0.5f);
				if (posterize > 0.0001f) {
					r = std::round(r * static_cast<float>(steps - 1)) / static_cast<float>(steps - 1);
					g = std::round(g * static_cast<float>(steps - 1)) / static_cast<float>(steps - 1);
					b = std::round(b * static_cast<float>(steps - 1)) / static_cast<float>(steps - 1);
				}
				if (solarize > 0.0001f) {
					auto solar = [&](float c) { return c * (1.f - solarize) + (c > 0.5f ? 1.f - c : c) * solarize; };
					r = clamp01(solar(r)); g = clamp01(solar(g)); b = clamp01(solar(b));
				}
				if (params.invert) { r = 1.f - r; g = 1.f - g; b = 1.f - b; }
				dst.put(i + 0, src[i + 0] * (1.f - mix) + r * 255.f * mix);
				dst.put(i + 1, src[i + 1] * (1.f - mix) + g * 255.f * mix);
				dst.put(i + 2, src[i + 2] * (1.f - mix) + b * 255.f * mix);
				dst.put(i + 3, 255.f);
			}
			});
		});
	});
}

// The Keyer's pixels from byte offset spanBegin up to spanEnd of an output that is already allocated.
//
// This is the serial loop the Keyer always had, kept in a function of its own and never inlined. The plugin is built
// with -funsafe-math-optimizations, which lets the compiler rearrange the mix sum and the division by `softness`; how
// it does so depends on the code around the loop. With the loop written straight into the worker lambda a float
// picture differs from the serial one in its last bits (vru-render-bench --precision --hash).
#if defined(__GNUC__) || defined(__clang__)
__attribute__((noinline))
#endif
void VideoGraphRenderer::renderKeyerSpan(const Frame& source, Frame& out, size_t spanBegin, size_t spanEnd, const KeyerParams& params, const float* modLuma) {
	const float threshold = clamp01(params.threshold);
	const float softness = std::clamp(params.softness, 0.001f, 1.f);
	const float gain = std::clamp(params.gain, 0.f, 2.f);
	const float mix = clamp01(params.mix);
	float kr = 0.f, kg = 0.f, kb = 0.f;
	if (out.isFloat()) {
		hsvToRgb255(params.hue, 0.9f, 1.f, kr, kg, kb);
	}
	else {
		unsigned char r = 0, g = 0, b = 0;
		hsvToRgb(params.hue, 0.9f, 1.f, r, g, b);
		kr = r;
		kg = g;
		kb = b;
	}
	withSource(source, [&](auto src) {
		withDest<StoreRule::Truncate>(out, [&](auto dst) {
			for (size_t i = spanBegin; i < spanEnd; i += 4u) {
				const float l = clamp01((src[i + 0] * 0.2126f + src[i + 1] * 0.7152f + src[i + 2] * 0.0722f) / 255.f);
				// MOD IN: the picture moves the threshold, so the key opens at a different brightness in different places.
				const float thresholdHere = modLuma != nullptr ? clamp01(threshold + params.modAmount * 2.f * (modLuma[i / 4u] - 0.5f)) : threshold;
				float matte = clamp01((l - thresholdHere + softness * 0.5f) / softness) * gain;
				matte = clamp01(matte);
				if (params.invert) matte = 1.f - matte;
				float r = matte, g = matte, b = matte;
				if (params.mode == 1) { r = kr / 255.f * matte; g = kg / 255.f * matte; b = kb / 255.f * matte; }
				else if (params.mode == 2) { r = src[i + 0] / 255.f * matte; g = src[i + 1] / 255.f * matte; b = src[i + 2] / 255.f * matte; }
				dst.put(i + 0, src[i + 0] * (1.f - mix) + r * 255.f * mix);
				dst.put(i + 1, src[i + 1] * (1.f - mix) + g * 255.f * mix);
				dst.put(i + 2, src[i + 2] * (1.f - mix) + b * 255.f * mix);
				dst.put(i + 3, matte * 255.f);
			}
		});
	});
}

void VideoGraphRenderer::renderKeyerFrame(const Frame& source, Frame& out, int width, int height, const KeyerParams& params, const float* modLuma) {
	const size_t byteCount = static_cast<size_t>(width) * static_cast<size_t>(height) * 4u;
	beginOutput(out, byteCount);
	// Every pixel is worked out from its own source pixel (and its own MOD IN value), so the picture is shared out
	// over the pool, as Color Lab's is.
	render_pool::parallelSpan(byteCount, 4u * 8192u, [&](size_t spanBegin, size_t spanEnd) {
		renderKeyerSpan(source, out, spanBegin, spanEnd, params, modLuma);
	});
}

namespace {
// Bus Mixer and Wave Shaper look a byte picture up in a table when every output byte depends only on its input
// bytes. The table is used from this size up; below it, working the table out would cost more than the picture.
constexpr size_t kBusMixerTableMinBytes = 4u * 65536u;  // 65536 pixels
constexpr size_t kWaveShaperTableMinBytes = 4u * 1024u;  // 1024 pixels

// Two small byte pictures that between them hold every pair of byte values once: value n = pixel x 3 + channel has
// a = n / 256 in the first picture and b = n % 256 in the second (the last pixel's spare channels are 0, alpha is 255).
struct BytePairPictures {
	std::vector<unsigned char> a;
	std::vector<unsigned char> b;
};
const BytePairPictures& bytePairPictures() {
	static const BytePairPictures pictures = [] {
		BytePairPictures p;
		const size_t pixels = (65536u + 2u) / 3u;
		p.a.assign(pixels * 4u, 0);
		p.b.assign(pixels * 4u, 0);
		for (size_t n = 0; n < 65536u; ++n) {
			p.a[(n / 3u) * 4u + n % 3u] = static_cast<unsigned char>(n >> 8);
			p.b[(n / 3u) * 4u + n % 3u] = static_cast<unsigned char>(n & 255u);
		}
		for (size_t px = 0; px < pixels; ++px) {
			p.a[px * 4u + 3u] = 255;
			p.b[px * 4u + 3u] = 255;
		}
		return p;
	}();
	return pictures;
}

// One small byte picture that holds every byte value once: value n is channel n % 3 of pixel n / 3.
constexpr size_t kByteRampBytes = ((256u + 2u) / 3u) * 4u;
const std::array<unsigned char, kByteRampBytes>& byteRampPicture() {
	static const std::array<unsigned char, kByteRampBytes> picture = [] {
		std::array<unsigned char, kByteRampBytes> p{};
		for (size_t n = 0; n < 256u; ++n) {
			p[(n / 3u) * 4u + n % 3u] = static_cast<unsigned char>(n);
		}
		for (size_t px = 0; px < kByteRampBytes / 4u; ++px) {
			p[px * 4u + 3u] = 255;
		}
		return p;
	}();
	return picture;
}
}  // namespace

void VideoGraphRenderer::renderBusMixerFrame(const Frame& a, const Frame& b, const Frame* matte, Frame& out, int width, int height, const BusMixerParams& params) {
	const size_t byteCount = static_cast<size_t>(width) * static_cast<size_t>(height) * 4u;
	beginOutput(out, byteCount);
	const float baseMix = clamp01(params.mix);
	const float matteAmount = clamp01(params.matteAmount);
	const int mode = std::clamp(params.mode, 0, 6);
	const bool hasMatte = matte != nullptr && matte->count() == byteCount;
	// The pixel loop, over the bytes [spanBegin, spanEnd) of whatever pictures it is given.
	auto mixSpan = [&](auto srcA, auto srcB, auto srcM, auto dst, size_t spanBegin, size_t spanEnd) {
		for (size_t i = spanBegin; i < spanEnd; i += 4u) {
			// Factor is how much of B shows through. Matte mode (6) keys on the MAT BUS luma.
			// Without a MAT BUS, Matte mode falls back to the MIX knob.
			float factor = baseMix;
			if (hasMatte) {
				const float mr = srcM[i + 0], mg = srcM[i + 1], mb = srcM[i + 2];
				float m = mr == 255.f && mg == 255.f && mb == 255.f
					? 1.f : (mr * 0.2126f + mg * 0.7152f + mb * 0.0722f) / 255.f;
				if (params.invertMatte) m = 1.f - m;
				if (mode == 6) {
					factor = clamp01(m);
				}
				else if (matteAmount > 0.0001f) {
					factor = clamp01(baseMix * (1.f - matteAmount) + m * matteAmount);
				}
			}
			for (int c = 0; c < 3; ++c) {
				const float aValue = srcA[i + c];
				const float bValue = srcB[i + c];
				// Pass exact identities through in channel units. Normalizing to 0..1 and back can
				// put a byte just below its starting value, which adds up in chains and feedback.
				const bool dissolve = mode == 0 || mode == 6;
				const bool neutralB = mode == 2 ? bValue == 255.f : bValue == 0.f;
				if (factor == 0.f || (dissolve && aValue == bValue)
					|| (mode >= 1 && mode <= 4 && neutralB) || (mode == 5 && aValue >= bValue)) {
					dst.put(i + c, aValue);
					continue;
				}
				const bool neutralA = mode == 2 ? aValue == 255.f : aValue == 0.f;
				if (factor == 1.f && (dissolve || neutralA || mode == 5)) {
					dst.put(i + c, bValue);
					continue;
				}
				const float av = aValue / 255.f;
				const float bv = bValue / 255.f;
				float v = bv;
				if (mode == 1) v = clamp01(av + bv);
				else if (mode == 2) v = av * bv;
				else if (mode == 3) v = 1.f - (1.f - av) * (1.f - bv);
				else if (mode == 4) v = std::abs(av - bv);
				else if (mode == 5) v = std::max(av, bv);
				dst.put(i + c, (av * (1.f - factor) + v * factor) * 255.f);
			}
			dst.put(i + 3, 255.f);
		}
	};
	auto run = [&](auto srcA, auto srcB, auto srcM) {
		withDest<StoreRule::Truncate>(out, [&](auto dst) {
			render_pool::parallelSpan(byteCount, 4u * 16384u, [&](size_t spanBegin, size_t spanEnd) {
				mixSpan(srcA, srcB, srcM, dst, spanBegin, spanEnd);
			});
		});
	};
	const bool allBytes = !a.isFloat() && !b.isFloat() && (!hasMatte || !matte->isFloat());
	if (allBytes && !hasMatte && !out.isFloat() && byteCount >= kBusMixerTableMinBytes) {
		// Byte pictures and no matte: the factor is the same everywhere, so an output byte depends on its two input
		// bytes and nothing else. The answers for all 65536 pairs are made by the pixel loop itself, run over two small
		// pictures that hold every pair once (a table worked out by other code could differ in the last bit), and the
		// picture is then looked up. A small LRU cache keeps tables across multiple BusMixers in one patch.
		BusMixerTableEntry* entry = nullptr;
		BusMixerTableEntry* lru = &busMixerTables[0];
		for (BusMixerTableEntry& slot : busMixerTables) {
			if (slot.valid && slot.mode == mode && slot.mix == baseMix) {
				entry = &slot;
				break;
			}
			if (!slot.valid || (lru->valid && slot.used < lru->used)) {
				lru = &slot;
			}
		}
		if (!entry) {
			entry = lru;
			const BytePairPictures& pairs = bytePairPictures();
			busMixerTableWork.resize(pairs.a.size());
			const ByteDest<StoreRule::Truncate> work{busMixerTableWork.data()};
			render_pool::parallelSpan(pairs.a.size(), 4u * 2048u, [&](size_t spanBegin, size_t spanEnd) {
				mixSpan(ByteSource{pairs.a.data()}, ByteSource{pairs.b.data()}, ByteSource{nullptr}, work, spanBegin, spanEnd);
			});
			entry->table.resize(65536u);
			unsigned char* dstTable = entry->table.data();
			const unsigned char* workData = busMixerTableWork.data();
			for (size_t n = 0; n < 65536u; ++n) {
				dstTable[n] = workData[(n / 3u) * 4u + n % 3u];
			}
			entry->mode = mode;
			entry->mix = baseMix;
			entry->valid = true;
		}
		entry->used = ++busMixerTableClock;
		const unsigned char* pa = a.data();
		const unsigned char* pb = b.data();
		unsigned char* po = out.data();
		const unsigned char* table = entry->table.data();
		render_pool::parallelSpan(byteCount, 4u * 16384u, [=](size_t spanBegin, size_t spanEnd) {
			for (size_t i = spanBegin; i < spanEnd; i += 4u) {
				po[i + 0] = table[(static_cast<size_t>(pa[i + 0]) << 8) | pb[i + 0]];
				po[i + 1] = table[(static_cast<size_t>(pa[i + 1]) << 8) | pb[i + 1]];
				po[i + 2] = table[(static_cast<size_t>(pa[i + 2]) << 8) | pb[i + 2]];
				po[i + 3] = 255;
			}
		});
	}
	else if (allBytes) {
		run(ByteSource{a.data()}, ByteSource{b.data()}, ByteSource{hasMatte ? matte->data() : nullptr});
	}
	else {
		run(mixedSourceOf(a), mixedSourceOf(b), hasMatte ? mixedSourceOf(*matte) : MixedSource{nullptr, nullptr});
	}
}

void VideoGraphRenderer::renderWaveShaperFrame(const Frame& source, Frame& out, int width, int height, const WaveShaperParams& params) {
	const size_t byteCount = static_cast<size_t>(width) * static_cast<size_t>(height) * 4u;
	beginOutput(out, byteCount);
	const float drive = std::clamp(params.drive, 0.f, 4.f);
	const float bias = std::clamp(params.bias, -1.f, 1.f);
	const float fold = clamp01(params.fold);
	const float quantize = clamp01(params.quantize);
	const float mirror = clamp01(params.mirror);
	const float contrast = std::clamp(params.contrast, 0.f, 2.f);
	const float mix = clamp01(params.mix);
	// An identity must bypass normalization and mix arithmetic before byte truncation.
	if (mix == 0.f || (params.mode != 1 && drive == 1.f && bias == 0.f
			&& fold <= 0.0001f && mirror <= 0.0001f && contrast == 1.f && quantize <= 0.0001f)) {
		withSource(source, [&](auto src) {
			withDest<StoreRule::Truncate>(out, [&](auto dst) {
				render_pool::parallelSpan(byteCount, 4u * 16384u, [&](size_t first, size_t last) {
					for (size_t i = first; i < last; i += 4u) {
						dst.put(i, src[i]);
						dst.put(i + 1, src[i + 1]);
						dst.put(i + 2, src[i + 2]);
						dst.put(i + 3, 255.f);
					}
				});
			});
		});
		return;
	}
	const int steps = std::clamp(static_cast<int>(2.f + quantize * 62.f), 2, 64);
	auto shape = [&](float c) {
		float v = (c - 0.5f) * drive + 0.5f + bias * 0.5f;
		if (fold > 0.0001f) v = v * (1.f - fold) + (1.f - std::abs(std::fmod(std::abs(v) * 2.f, 2.f) - 1.f)) * fold;
		if (mirror > 0.0001f) v = v * (1.f - mirror) + std::abs(v - 0.5f) * 2.f * mirror;
		v = clamp01((v - 0.5f) * contrast + 0.5f);
		if (quantize > 0.0001f) v = std::round(v * static_cast<float>(steps - 1)) / static_cast<float>(steps - 1);
		return clamp01(v);
	};
	// The pixel loop, over the bytes [spanBegin, spanEnd) of whatever picture it is given.
	auto shapeSpan = [&](auto src, auto dst, size_t spanBegin, size_t spanEnd) {
		for (size_t i = spanBegin; i < spanEnd; i += 4u) {
			if (params.mode == 1) {
				const float l = shape((src[i + 0] * 0.2126f + src[i + 1] * 0.7152f + src[i + 2] * 0.0722f) / 255.f);
				for (int c = 0; c < 3; ++c) dst.put(i + c, src[i + c] * (1.f - mix) + l * 255.f * mix);
			}
			else {
				for (int c = 0; c < 3; ++c) {
					const float v = shape(src[i + c] / 255.f);
					dst.put(i + c, src[i + c] * (1.f - mix) + v * 255.f * mix);
				}
			}
			dst.put(i + 3, 255.f);
		}
	};
	if (!source.isFloat() && params.mode != 1 && byteCount >= kWaveShaperTableMinBytes) {
		// RGB mode has 256 possible inputs per channel, including when the result stays float.
		// Build the table with the same pixel loop and destination type as the full picture.
		const auto& ramp = byteRampPicture();
		withDest<StoreRule::Truncate>(out, [&](auto dst) {
			using Scalar = std::remove_pointer_t<decltype(dst.p)>;
			std::array<Scalar, kByteRampBytes> shaped;
			shapeSpan(ByteSource{ramp.data()}, decltype(dst){shaped.data()}, 0u, kByteRampBytes);
			std::array<Scalar, 256> table;
			for (size_t n = 0; n < table.size(); ++n) {
				table[n] = shaped[(n / 3u) * 4u + n % 3u];
			}
			const unsigned char* pixels = source.data();
			render_pool::parallelSpan(byteCount, 4u * 16384u, [&](size_t first, size_t last) {
				for (size_t i = first; i < last; i += 4u) {
					dst.p[i] = table[pixels[i]];
					dst.p[i + 1] = table[pixels[i + 1]];
					dst.p[i + 2] = table[pixels[i + 2]];
					dst.p[i + 3] = 255;
				}
			});
		});
		return;
	}
	withSource(source, [&](auto src) {
		withDest<StoreRule::Truncate>(out, [&](auto dst) {
			render_pool::parallelSpan(byteCount, 4u * 16384u, [&](size_t spanBegin, size_t spanEnd) {
				shapeSpan(src, dst, spanBegin, spanEnd);
			});
		});
	});
}

void VideoGraphRenderer::renderFreezeFrame(const Frame& source, Frame& out, int width, int height, const FreezeFrameParams& params) {
	if (params.captureCounter != 0) {
		if (source.isFloat()) {
			// Full precision: a float picture is held as float32, not rounded (16 bytes a pixel; a byte picture is
			// already exact and is held as bytes).
			freezeFrameCaptureFloatIfNew(params.freezeSlotId, params.freezeGeneration, params.captureCounter, source.f, width, height);
		}
		else {
			freezeFrameCaptureIfNew(params.freezeSlotId, params.freezeGeneration, params.captureCounter, source, width, height);
		}
	}

	const float hold = clamp01(params.hold);
	const float blend = clamp01(params.blend);
	const float amount = clamp01(hold * blend);
	frozenData = freezeFrameReadShared(params.freezeSlotId, params.freezeGeneration);
	if (amount <= 0.0001f) frozenData.reset();
	if (!frozenData) {
		out.copyFrom(source);
		return;
	}
	// The held picture is bytes, or floats when it was captured in full precision. A byte pass that meets a float
	// one (the setting was just switched off) rounds it half up.
	bool frozenIsFloat = !frozenData->rgbaF.empty();
	const std::vector<unsigned char>* frozenFrame = &frozenData->rgba;
	const std::vector<float>* frozenFrameF = &frozenData->rgbaF;
	if (!passFloat && frozenData->rgba.empty() && frozenIsFloat) {
		frozenBytes.resize(frozenData->rgbaF.size());
		floatToBytes(frozenData->rgbaF.data(), frozenBytes.data(), frozenData->rgbaF.size());
		frozenIsFloat = false;
		frozenFrame = &frozenBytes;
	}
	if (frozenData->width != width || frozenData->height != height) {
		if (frozenIsFloat) {
			resampleIntoF(*frozenFrameF, frozenData->width, frozenData->height, frozenResampledF, width, height);
			frozenFrameF = &frozenResampledF;
		}
		else {
			resampleInto(*frozenFrame, frozenData->width, frozenData->height, frozenResampled, width, height);
			frozenFrame = &frozenResampled;
		}
	}

	const size_t byteCount = static_cast<size_t>(width) * static_cast<size_t>(height) * 4u;
	beginOutput(out, byteCount);
	auto mix = [&](auto frozen) {
		withSource(source, [&](auto src) {
			withDest<StoreRule::Truncate>(out, [&](auto dst) {
				render_pool::parallelSpan(byteCount, 4u * 16384u, [src, frozen, dst, amount](size_t spanBegin, size_t spanEnd) {
					for (size_t i = spanBegin; i < spanEnd; i += 4u) {
						dst.put(i + 0, src[i + 0] * (1.f - amount) + frozen[i + 0] * amount);
						dst.put(i + 1, src[i + 1] * (1.f - amount) + frozen[i + 1] * amount);
						dst.put(i + 2, src[i + 2] * (1.f - amount) + frozen[i + 2] * amount);
						dst.put(i + 3, 255.f);
					}
				});
			});
		});
	};
	if (frozenIsFloat) mix(FloatSource{frozenFrameF->data()});
	else mix(ByteSource{frozenFrame->data()});
}

bool VideoGraphRenderer::renderScopeTraceFrame(int busId, int width, int height, int scopeTraceSlotId, const ScopeTraceParams& params, Frame& out) {
	// Persistence: this node's phosphor decays once per render pass and takes new trace energy.
	// If the same node is reached twice in one pass (e.g. both inputs of a Bus Mixer), it reuses
	// the frame from the first visit, so the trail advances once.
	BeamState& bs = beam[static_cast<size_t>(busId)];
	if (!bs.energy.matches(width, height)) {
		bs.energy.resize(width, height);
		bs.hasBeam = false;
	}

	// A bus can be reused by a different module that has the same RESET count.
	// Keep the trail only for the same capture owner, including on a same-instance load.
	if (params.captureId != bs.scopeCaptureId || params.clearSerial != bs.scopeClearSerial) {
		bs.scopeCaptureId = params.captureId;
		bs.scopeClearSerial = params.clearSerial;
		bs.energy.clear();
	}

	const float decay = clamp01(params.decay);
	bs.energy.decay(0.5f + 0.48f * decay);

	const bool haveSamples = readScopeWindow(scopeTraceSlotId, params, scopeWindow);
	if (haveSamples && scopeWindow.length >= 2) {
		depositScopeTrace(bs.energy, width, height, params, scopeWindow);
		bs.hasBeam = true;
	}
	if (!bs.hasBeam) {
		return false;
	}

	// Compose: tone-mapped phosphor plus glow, then the graticule on top (not persistent).
	glow.compute(bs.energy, std::clamp(params.bloom, 0.f, 2.f));
	toneMapOutput(bs.energy, kScopeToneK, out, width, height);

	const int gridLines = 4;
	for (int line = 1; line < gridLines; ++line) {
		const float x = static_cast<float>(line) * static_cast<float>(width - 1) / static_cast<float>(gridLines);
		const float y = static_cast<float>(line) * static_cast<float>(height - 1) / static_cast<float>(gridLines);
		drawLine(out, width, height, x, 0.f, x, static_cast<float>(height - 1), 24, 42, 32, 0.22f, 1);
		drawLine(out, width, height, 0.f, y, static_cast<float>(width - 1), y, 24, 42, 32, 0.22f, 1);
	}
	drawLine(out, width, height, 0.f, static_cast<float>(height - 1) * 0.5f, static_cast<float>(width - 1), static_cast<float>(height - 1) * 0.5f, 42, 62, 48, 0.24f, 1);
	drawLine(out, width, height, static_cast<float>(width - 1) * 0.5f, 0.f, static_cast<float>(width - 1) * 0.5f, static_cast<float>(height - 1), 42, 62, 48, 0.24f, 1);

	return true;
}

bool VideoGraphRenderer::readScopeWindow(int scopeTraceSlotId, const ScopeTraceParams& params, SignalWindow& out) {
	// Time modes prefer a complete external window, then a rising X crossing
	// in the newest two windows, then the latest complete window. XY and Polar
	// always take the latest complete window.
	const bool ownCapture = params.captureId != 0;
	const float rate = ownCapture ? scopeCaptureRate(scopeTraceSlotId, params.captureId) : signalRingRate(scopeTraceSlotId);
	if (!(rate > 0.f)) {
		return false;
	}
	const double samples = scopeWindowSeconds(params.timebase) * static_cast<double>(rate);
	if (!std::isfinite(samples)) {
		return false;
	}
	const int limit = ownCapture ? kScopeMaxWindowSamples : kSignalRingMaxCopy;
	const int W = std::max(2, static_cast<int>(std::lround(std::min(samples, static_cast<double>(limit)))));
	auto read = [&](int count, bool triggered, SignalWindow& dest, int minimum = 0) {
		if (ownCapture) {
			return scopeCaptureRead(scopeTraceSlotId, params.captureId, rate, count, triggered, dest, minimum);
		}
		const bool ok = triggered ? signalRingReadTriggered(scopeTraceSlotId, count, dest) : signalRingReadLatest(scopeTraceSlotId, count, dest);
		return ok && dest.length >= (minimum ? minimum : count);
	};
	const int mode = std::clamp(params.mode, 0, 3);
	const bool timeBased = mode == static_cast<int>(ScopeTraceMode::Oscilloscope) || mode == static_cast<int>(ScopeTraceMode::DualTrace);
	if (!timeBased) {
		return read(W, false, out, 2);
	}

	if (params.triggerPatched && read(W, true, out)) {
		return true;
	}
	const int span = ownCapture ? 2 * W : std::min(2 * W, kSignalRingMaxCopy);
	if (span > W && read(span, false, scopeSpan, W) && scopeSpan.channels > 0) {
		const int p = scopeFindTrigger(scopeSpan.data.data(), scopeSpan.length, W, kScopeTriggerHysteresis, params.triggerLevel);
		if (p >= 0) {
			out.channels = scopeSpan.channels;
			out.length = W;
			out.data.resize(static_cast<size_t>(out.channels) * static_cast<size_t>(W));
			for (int ch = 0; ch < out.channels; ++ch) {
				const float* src = scopeSpan.data.data() + static_cast<size_t>(ch) * static_cast<size_t>(scopeSpan.length) + p;
				std::copy(src, src + W, out.data.begin() + static_cast<long>(static_cast<size_t>(ch) * static_cast<size_t>(W)));
			}
			out.framePeriodSamples = 0;
			out.sampleRate = scopeSpan.sampleRate;
			return true;
		}
	}
	return read(W, false, out);
}

// Draws the window as a polyline of at most 4096 points, one stroke per segment, before the phosphor
// decays. DWELL sets how the energy is shared along the trace. For a stroke of len pixels:
//     perPx = base x pow(meanLen / max(len, 0.25), DWELL), at most 16 x base
//     total = perPx x max(len, 0.5)
// base is 0.25 x INTENSITY x Z x gain. meanLen is the mean length of the window's drawable segments
// (at least 0.5 px), taken per trace in Dual Trace. At DWELL 0 every pixel of path gets base, so the trace has an
// even brightness. At DWELL 1 every stroke gets the same energy whatever its length, which is a CRT
// beam at constant current: a slow stretch glows and a fast one is dim. The law is relative to the
// window's own mean, so running the whole figure faster leaves its average brightness per pixel of path
// where it was, and only the spread along the trace changes. The 0.5 px floor on total makes a stopped
// beam burn a dot, which energy in proportion to length never drew. The spot is round with a sigma set
// by BEAM (see scopeBeamSigmaPx), and the gain scales with the frame height so the picture looks the
// same at every size: a spot k times wider spreads each pixel of path over k times the rows, so the
// energy per pixel of path goes up k times to keep the peak where it was.
void VideoGraphRenderer::depositScopeTrace(crt::EnergyField& energy, int width, int height, const ScopeTraceParams& params, const SignalWindow& window) {
	constexpr float kBeamEnergyPerPixel = 0.25f;
	constexpr int kMaxPoints = 4096;
	constexpr float kMinDwellLength = 0.25f;  // px: segments shorter than this count as this long for DWELL
	constexpr float kMinStrokeLength = 0.5f;  // px: a stroke shorter than this is charged as this long
	constexpr float kMinMeanLength = 0.5f;    // px: floor of the window's mean segment length
	constexpr float kMaxDwellBoost = 16.f;    // most a slow stroke can outshine the even level
	const crt::BeamSpot spot(scopeBeamSigmaPx(params.thickness, height), crt::BeamSpot::Shape::Round);

	const int mode = std::clamp(params.mode, 0, 3);
	const bool dual = mode == static_cast<int>(ScopeTraceMode::DualTrace);
	const float intensity = std::clamp(params.intensity, 0.f, 2.f);
	const float dwell = std::clamp(params.dwell, 0.f, 1.f);
	const float gain = kScopeBeamGain * scopeBeamScale(height);
	const float rotation = rasterlab_cv::wrapTurn(params.rotation) * kPi;
	const float cr = std::cos(rotation);
	const float sr = std::sin(rotation);
	const float hueA = fract(params.hue);
	const float hueB = fract(params.hue + 0.33f);
	const int count = window.length;
	const int stride = std::max(1, (count + kMaxPoints - 1) / kMaxPoints);

	float rgbA[3] = {0.f, 0.f, 0.f};
	float rgbB[3] = {0.f, 0.f, 0.f};
	{
		unsigned char r = 0, g = 0, b = 0, r2 = 0, g2 = 0, b2 = 0;
		hsvToRgb(hueA, 0.92f, 1.f, r, g, b);
		hsvToRgb(hueB, 0.86f, 1.f, r2, g2, b2);
		rgbA[0] = r / 255.f; rgbA[1] = g / 255.f; rgbA[2] = b / 255.f;
		rgbB[0] = r2 / 255.f; rgbB[1] = g2 / 255.f; rgbB[2] = b2 / 255.f;
	}

	auto toScreen = [&](float x, float y, float& screenX, float& screenY) {
		x *= std::clamp(params.scaleX, 0.f, 2.f);
		y *= std::clamp(params.scaleY, 0.f, 2.f);
		const float rx = x * cr - y * sr;
		const float ry = x * sr + y * cr;
		const float px = std::clamp(rx + std::clamp(params.offsetX, -1.f, 1.f), -1.5f, 1.5f);
		const float py = std::clamp(ry + std::clamp(params.offsetY, -1.f, 1.f), -1.5f, 1.5f);
		screenX = (px * 0.5f + 0.5f) * static_cast<float>(width - 1);
		screenY = (1.f - (py * 0.5f + 0.5f)) * static_cast<float>(height - 1);
	};

	// Build one stroke record with the DWELL law, using the length already computed in Pass 1.
	scopeStrokes.clear();
	auto addStroke = [&](float x0, float y0, float x1, float y1, float len, float zMid, uint8_t trace, float meanLen) {
		if (!std::isfinite(len)) {
			return;
		}
		const float base = kBeamEnergyPerPixel * intensity * zMid * gain;
		float perPx = base;
		if (dwell > 0.f) {
			perPx = std::min(base * std::pow(meanLen / std::max(len, kMinDwellLength), dwell), kMaxDwellBoost * base);
		}
		scopeStrokes.push_back(ScopeStroke {x0, y0, x1, y1, perPx * std::max(len, kMinStrokeLength), std::min(y0, y1), std::max(y0, y1), trace});
	};

	// Pass 1: map the decimated window to screen pixels and add up how long its segments are. A segment
	// with no finite length is never drawn, so it is left out of the mean as well.
	const float* chX = window.data.data();
	const float* chY = window.data.data() + count;
	const float* chZ = window.data.data() + 2 * static_cast<size_t>(count);
	scopePoints.clear();
	scopePoints.reserve(static_cast<size_t>((count + stride - 1) / stride));
	double lengthSum[2] = {0.0, 0.0};
	int lengthCount[2] = {0, 0};
	for (int i = 0; i < count; i += stride) {
		const float age = count > 1 ? static_cast<float>(i) / static_cast<float>(count - 1) : 1.f;
		const float timeX = age * 2.f - 1.f;
		const float sx = chX[i];
		const float sy = chY[i];
		const float z = std::clamp(chZ[i], 0.f, 2.f);
		float x = 0.f, y = 0.f, x2 = 0.f, y2 = 0.f;

		if (mode == static_cast<int>(ScopeTraceMode::Oscilloscope)) {
			x = timeX;
			y = sx;
		}
		else if (dual) {
			x = timeX;
			y = sx * 0.42f + 0.38f;
			x2 = timeX;
			y2 = sy * 0.42f - 0.38f;
		}
		else if (mode == static_cast<int>(ScopeTraceMode::Polar)) {
			const float angle = sx * kPi;
			const float radius = std::clamp(sy * 0.5f + 0.5f, 0.f, 1.25f);
			x = std::cos(angle) * radius;
			y = std::sin(angle) * radius;
		}
		else {
			x = sx;
			y = sy;
		}

		ScopePoint point {};
		toScreen(x, y, point.x, point.y);
		if (dual) {
			toScreen(x2, y2, point.x2, point.y2);
		}
		point.z = z;
		if (!scopePoints.empty()) {
			const ScopePoint& last = scopePoints.back();
			const float lenA = std::hypot(point.x - last.x, point.y - last.y);
			point.lenA = lenA;
			if (std::isfinite(lenA)) {
				lengthSum[0] += lenA;
				++lengthCount[0];
			}
			if (dual) {
				const float lenB = std::hypot(point.x2 - last.x2, point.y2 - last.y2);
				point.lenB = lenB;
				if (std::isfinite(lenB)) {
					lengthSum[1] += lenB;
					++lengthCount[1];
				}
			}
		}
		scopePoints.push_back(point);
	}

	const int segments = static_cast<int>(scopePoints.size()) - 1;
	if (segments < 1) {
		return;
	}
	const float meanLenA = std::max(static_cast<float>(lengthSum[0] / std::max(lengthCount[0], 1)), kMinMeanLength);
	const float meanLenB = std::max(static_cast<float>(lengthSum[1] / std::max(lengthCount[1], 1)), kMinMeanLength);

	// Pass 2: build stroke list (exact original order), group vertical bounds by 32-stroke blocks, and deposit
	// across disjoint horizontal row bands in parallel so every pixel gets the exact same additions in the same order.
	scopeStrokes.reserve(static_cast<size_t>(segments) * (dual ? 2u : 1u));
	for (int i = 1; i <= segments; ++i) {
		const ScopePoint& a = scopePoints[static_cast<size_t>(i - 1)];
		const ScopePoint& b = scopePoints[static_cast<size_t>(i)];
		const float zMid = 0.5f * (a.z + b.z);
		addStroke(a.x, a.y, b.x, b.y, b.lenA, zMid, 0, meanLenA);
		if (dual) {
			addStroke(a.x2, a.y2, b.x2, b.y2, b.lenB, zMid, 1, meanLenB);
		}
	}
	const int strokeCount = static_cast<int>(scopeStrokes.size());
	if (strokeCount == 0) {
		return;
	}
	constexpr int kScopeBlock = 32;
	const int blocks = (strokeCount + kScopeBlock - 1) / kScopeBlock;
	scopeStrokeBounds.resize(static_cast<size_t>(blocks));
	for (int b = 0; b < blocks; ++b) {
		const int first = b * kScopeBlock;
		const int end = std::min(first + kScopeBlock, strokeCount);
		float lo = scopeStrokes[static_cast<size_t>(first)].minY;
		float hi = scopeStrokes[static_cast<size_t>(first)].maxY;
		for (int i = first + 1; i < end; ++i) {
			lo = std::min(lo, scopeStrokes[static_cast<size_t>(i)].minY);
			hi = std::max(hi, scopeStrokes[static_cast<size_t>(i)].maxY);
		}
		scopeStrokeBounds[static_cast<size_t>(b)] = {lo, hi};
	}
	const float pad = static_cast<float>(spot.reach()) + 1.f;
	const ScopeStroke* strokes = scopeStrokes.data();
	const std::array<float, 2>* bounds = scopeStrokeBounds.data();
	const int threads = render_pool::threadBudget();
	const int bands = (threads > 1 && height >= 64) ? threads * 4 : 1;
	auto depositBand = [&](int bandY0, int bandY1) {
		const float y0 = static_cast<float>(bandY0);
		const float y1 = static_cast<float>(bandY1);
		for (int b = 0; b < blocks; ++b) {
			if (bounds[b][1] + pad < y0 || bounds[b][0] - pad >= y1) {
				continue;
			}
			const int first = b * kScopeBlock;
			const int end = std::min(first + kScopeBlock, strokeCount);
			for (int i = first; i < end; ++i) {
				const ScopeStroke& st = strokes[i];
				if (st.maxY + pad < y0 || st.minY - pad >= y1) {
					continue;
				}
				crt::depositPath(energy, spot, st.x0, st.y0, st.x1, st.y1, st.trace == 0 ? rgbA : rgbB, st.energy, bandY0, bandY1);
			}
		}
	};
	if (bands <= 1) {
		depositBand(0, height);
	}
	else {
		render_pool::parallelChunks(bands, [&](int t) {
			depositBand(height * t / bands, height * (t + 1) / bands);
		});
	}
}

namespace {

// Phosphor: at PERSIST 1 each frame keeps this share of the energy.
constexpr float kWobblePersistMax = 0.9f;
// Energy per unit of scanline pitch for a full-white source. This sets the average brightness of
// the picture. The spot size only spreads that light across the line.
constexpr float kWobbleGain = 0.8f;
// Slope of the tone curve for the DeflectionYoke.
constexpr float kWobbleToneK = 1.6f;
// Zoom limits: near 0 collapses the raster toward a point, 4 overscans it.
constexpr float kZoomMin = 0.02f;
constexpr float kZoomMax = 4.f;
// Smallest spot, in pixels, so a dense raster still has a visible beam.
constexpr float kMinSpotPx = 0.3f;
// Largest signal magnitude the renderer believes (normalized units). Anything beyond is far off screen
// anyway; a non-finite value counts as 0. Values inside the limit pass through unchanged.
constexpr float kWobbleSignalLimit = 8.f;
// S coil signal below this (times kSCoilRadians) is under a thousandth of a pixel of movement: the
// frame is drawn as if the coil were off.
constexpr float kSCoilMinSignal = 1e-5f;
// Collapse brightness (see the coverage block in renderDeflectionYokeFrame): the occupancy grid cell size in
// pixels, the most samples taken along one cell's path, and a trim on the compensated gain.
constexpr float kCollapseCellPx = 4.f;
constexpr int kCollapseMaxSteps = 32;
constexpr float kCollapseBoost = 1.f;

float finiteOr(float value, float fallback) {
	return std::isfinite(value) ? value : fallback;
}

float sanitiseSignal(float value) {
	return std::isfinite(value) ? std::clamp(value, -kWobbleSignalLimit, kWobbleSignalLimit) : 0.f;
}

// One range per 32 adjacent segments, including both end points. These bounds
// only reject work. Surviving segments still deposit in the original order.
constexpr int kStrokeBlock = 32;
template <class Y>
void boundStrokes(std::array<float, 2>* bounds, int segments, Y y) {
	for (int begin = 0; begin < segments; begin += kStrokeBlock) {
		const int end = std::min(begin + kStrokeBlock, segments);
		float lo = y(begin), hi = lo;
		for (int i = begin + 1; i <= end; ++i) {
			lo = std::min(lo, y(i));
			hi = std::max(hi, y(i));
		}
		bounds[begin / kStrokeBlock] = {lo, hi};
	}
}

// Runs fn(begin, end) over [0, count) split into contiguous ranges, one per thread.
template <typename Fn>
void parallelRanges(int count, int threads, Fn fn) {
	if (threads <= 1 || count < 2) {
		fn(0, count);
		return;
	}
	// The same split as always, but run on the persistent helpers instead of threads started and joined every frame.
	render_pool::parallelChunks(threads, [&fn, count, threads](int t) {
		fn(count * t / threads, count * (t + 1) / threads);
	});
}

void spinTrig(float turn, float& cosSpin, float& sinSpin) {
	cosSpin = 1.f;
	sinSpin = 0.f;
	if (turn == 0.f) {
		return;
	}
	// Exact quadrants keep 90- and 180-degree turns aligned with the pixel grid.
	if (turn == 0.25f || turn == -0.25f) {
		cosSpin = 0.f;
		sinSpin = std::copysign(1.f, turn);
	}
	else if (std::abs(turn) == 0.5f) {
		cosSpin = -1.f;
	}
	else {
		const float radians = turn * (2.f * kPi);
		cosSpin = std::cos(radians);
		sinSpin = std::sin(radians);
	}
}

}  // namespace

void VideoGraphRenderer::renderDeflectionYokeFrame(int busId, const Frame& source, Frame& out, int width, int height, const DeflectionYokeParams& params, const Frame* const mod[2]) {
	// Scan model (see docs/architecture.md, "DeflectionYoke"). The beam paints `lines` scanlines per field,
	// top to bottom. Each scanline is a left-to-right sweep of `width` source cells. The field has
	// NTSC-like timing (crt::fieldSeconds), so scanline k starts at (k + x / width) * line time, and
	// the beam is off during the flyback. A cell lands where deflection and zoom put it at its scan
	// time. Its energy is brightness times the scanline pitch, spread along its path, so a fast stroke
	// is dimmer and a slow one brighter. Strokes are splatted with a Gaussian spot across the line.
	// No raster signal yet: pass the source through.
	const int lines = std::clamp(params.lines, crt::kMinLines, crt::kMaxLines);
	BeamState& bs = beam[static_cast<size_t>(busId)];
	const bool detailed = params.drive.detailed();
	const int slow = std::clamp(params.slow, 1, 128);
	const bool driveBank = detailed || params.drive.beamInput || (slow > 1 && params.hasDriveBank);
	const auto* captured = bs.capture.read(params.signalSlotId, lines, slow, driveBank, beamWindow, false);
	if (!captured || !captured->valid()) {
		const float angle = finiteOr(params.spinAngle, 0.f);
		if (angle == 0.f) {
			out.copyFrom(source);
		}
		else if (std::clamp(params.edge, 0, 2) == static_cast<int>(DeflectionYokeEdge::Wrap)) {
			// Match the running beam path's Wrap geometry: tile the turned source rectangle on
			// the screen grid (dark shoulders where no tile lands, additive overlap where tiles meet).
			const bool useFloat = passFloat || source.isFloat();
			const Frame& src = useFloat ? floatInput(source) : source;
			if (useFloat) out.beginF32(static_cast<size_t>(width) * static_cast<size_t>(height) * 4u);
			else prepare(out, width, height);
			float cosSpin = 1.f, sinSpin = 0.f;
			spinTrig(angle, cosSpin, sinSpin);
			const float fw = static_cast<float>(width), fh = static_cast<float>(height);
			const float cx = (fw - 1.f) * 0.5f, cy = (fh - 1.f) * 0.5f;
			const float halfDiag = 0.5f * std::hypot(fw, fh);
			const int maxKx = static_cast<int>(std::ceil((halfDiag + 0.5f * fw) / std::max(1.f, fw)));
			const int maxKy = static_cast<int>(std::ceil((halfDiag + 0.5f * fh) / std::max(1.f, fh)));
			float* dstF = useFloat ? out.f.data() : nullptr;
			unsigned char* dstU = useFloat ? nullptr : out.data();
			render_pool::parallelSpan(static_cast<size_t>(height), 16u, [&](size_t begin, size_t end) {
				for (int y = static_cast<int>(begin); y < static_cast<int>(end); ++y) {
					for (int x = 0; x < width; ++x) {
						float acc[3] = {0.f, 0.f, 0.f};
						for (int ky = -maxKy; ky <= maxKy; ++ky) {
							const float dy = static_cast<float>(y) - static_cast<float>(ky) * fh - cy;
							for (int kx = -maxKx; kx <= maxKx; ++kx) {
								const float dx = static_cast<float>(x) - static_cast<float>(kx) * fw - cx;
								// Inverse of counterclockwise screen rotation (dx = ox*c + oy*s, dy = oy*c - ox*s).
								const float sx = cx + (dx * cosSpin - dy * sinSpin);
								const float sy = cy + (dy * cosSpin + dx * sinSpin);
								if (sx < 0.f || sx > fw - 1.f || sy < 0.f || sy > fh - 1.f) continue;
								if (useFloat) {
									float rgba[4] = {};
									sampleBilinearF(src.f, width, height, sx, sy, rgba);
									acc[0] += rgba[0]; acc[1] += rgba[1]; acc[2] += rgba[2];
								}
								else {
									unsigned char rgba[4] = {};
									sampleBilinear(src, width, height, sx, sy, rgba);
									acc[0] += rgba[0]; acc[1] += rgba[1]; acc[2] += rgba[2];
								}
							}
						}
						const size_t idx = (static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x)) * 4u;
						if (useFloat) {
							dstF[idx] = std::min(255.f, acc[0]);
							dstF[idx + 1] = std::min(255.f, acc[1]);
							dstF[idx + 2] = std::min(255.f, acc[2]);
							dstF[idx + 3] = 255.f;
						}
						else {
							dstU[idx] = static_cast<unsigned char>(std::clamp(acc[0] + 0.5f, 0.f, 255.f));
							dstU[idx + 1] = static_cast<unsigned char>(std::clamp(acc[1] + 0.5f, 0.f, 255.f));
							dstU[idx + 2] = static_cast<unsigned char>(std::clamp(acc[2] + 0.5f, 0.f, 255.f));
							dstU[idx + 3] = 255;
						}
					}
				}
			});
		}
		else {
			// There is no scan to deflect yet. Turn the same pass-through
			// picture that would otherwise be shown.
			static constexpr int edges[] = {1, 2, 0};  // Clamp, Wrap, Black in Rotator order
			RotatorParams rotation;
			rotation.angle = angle;
			rotation.edge = edges[std::clamp(params.edge, 0, 2)];
			renderRotatorFrame(source, out, width, height, rotation);
		}
		return;
	}
	const SignalWindow& signal = *captured;
	const bool complete = captured == &beamWindow;
	const bool recover = params.recoverField && complete;
	const bool changedClock = bs.yokeSlot != params.signalSlotId ||
		bs.yokeSampleRate != signal.sampleRate || bs.yokeFieldSeconds != signal.framePeriodSeconds ||
		signal.field < bs.yokeField;
	const bool reset = bs.yokeReset != params.phaseResetFrame;
	if (!bs.energy.matches(width, height)) {
		bs.energy.resize(width, height);
		bs.hasBeam = false;
	}
	else if (recover && (changedClock || reset)) {
		bs.energy.clear();
		bs.hasBeam = false;
	}
	const int64_t lastField = bs.hasBeam && !changedClock && !reset ? bs.yokeField : -1;
	bs.yokeSlot = params.signalSlotId;
	bs.yokeSampleRate = signal.sampleRate;
	bs.yokeFieldSeconds = signal.framePeriodSeconds;
	bs.yokeReset = params.phaseResetFrame;
	bs.yokeField = complete ? signal.field : -1;
	const float retention = kWobblePersistMax * clamp01(finiteOr(params.persist, 0.f));
	if (!bs.hasBeam) bs.lastExposure = -1.0;
	const float pitch = static_cast<float>(height) / lines;
	const float spinTurn = finiteOr(params.spinAngle, 0.f);
	float cosSpin = 1.f, sinSpin = 0.f;
	if (spinTurn != 0.f) spinTrig(spinTurn, cosSpin, sinSpin);
	auto expose = [&](const SignalWindow& field, double time) {
		auto& energy = beam_response::begin(bs.energy, beamDraw, params.beam, retention, bs.lastExposure);
		drawDeflectionYokeField(source, width, height, lines, slow, params, mod, field, energy);
		if (spinTurn != 0.f) {
			beam_response::finishRotated(bs.energy, energy, params.beam, pitch, retention, time, bs.lastExposure, cosSpin, sinSpin);
		}
		else {
			beam_response::finish(bs.energy, energy, params.beam, pitch, retention, time, bs.lastExposure);
		}
		bs.hasBeam = true;
	};
	const vclock::Clock clock(signal.sampleRate, lines, slow);
	const double samplesPerField = clock.samplesPerField();
	if (recover && retention > 0.f && signal.field > 0 && signal.field - 1 > lastField &&
			std::floor((signal.field - 1) * samplesPerField + vclock::kSnap) >= params.phaseResetFrame &&
			signalRingReadField(params.signalSlotId, recoveredYokeField, lines, driveBank, signal.field - 1)) {
		// Capture uses the time of the read. Place the missed exposure one field
		// before this one, even when the two windows were read together.
		expose(recoveredYokeField, signal.audioSeconds - signal.framePeriodSeconds);
	}
	const double visibleEnd = signal.field * samplesPerField + lines * clock.samplesPerLine();
	if (!recover || std::ceil(visibleEnd - vclock::kSnap) > params.phaseResetFrame) {
		expose(signal, signal.audioSeconds);
	}
	glow.compute(bs.energy, std::clamp(finiteOr(params.glow, 0.f), 0.f, 2.f));
	toneMapOutput(bs.energy, kWobbleToneK, out, width, height);
}

void VideoGraphRenderer::drawDeflectionYokeField(const Frame& source, int width, int height, int lines, int slow,
		const DeflectionYokeParams& params, const Frame* const mod[2], const SignalWindow& wobbleSignal, crt::EnergyField& energy) {
	const bool detailed = params.drive.detailed();

	const int N = lines;
	const int W = width;
	const float fw = static_cast<float>(width);
	const float fh = static_cast<float>(height);
	const float pitch = fh / static_cast<float>(N);
	const float depth = clamp01(finiteOr(params.depth, 0.f));
	const float lineCurl = std::clamp(finiteOr(params.lineCurl, 0.f), -deflection_yoke::kShapeLimit, deflection_yoke::kShapeLimit);
	const float twist = std::clamp(finiteOr(params.twist, 0.f), -deflection_yoke::kShapeLimit, deflection_yoke::kShapeLimit);
	// SIZE scales only the normal scan. Below 1 the raster is a real smaller raster (see the coverage block).
	const float hSize = clamp01(finiteOr(params.hSize, 1.f));
	const float vSize = clamp01(finiteOr(params.vSize, 1.f));
	const bool scaled = hSize < 1.f || vSize < 1.f;
	const bool reverseH = params.reverseScan && params.flipH;
	const bool reverseV = params.reverseScan && params.flipV;
	const bool mirrorH = !params.reverseScan && params.flipH;
	const bool mirrorV = !params.reverseScan && params.flipV;
	const float sRadians = params.wideSCoil ? 2.f * deflection_yoke::kSCoilRadians : deflection_yoke::kSCoilRadians;
	const int edge = std::clamp(params.edge, 0, 2);
	const bool clampEdge = edge == static_cast<int>(DeflectionYokeEdge::Clamp);
	const bool wrap = edge == static_cast<int>(DeflectionYokeEdge::Wrap);
	const bool twisted = twist * depth != 0.f;
	const bool curled = lineCurl * depth != 0.f;
	const int threads = render_pool::threadBudget();

	// Deflection and zoom over one field window. Table entry i is window sample i; the field begins
	// `startFraction` of a sample after entry 0, on the video clock (src/video_clock.hpp), and a line is
	// the clock's fractional number of samples long, so nothing here is fitted to a whole sample.
	const vclock::Clock fieldClock(static_cast<double>(wobbleSignal.sampleRate), lines, slow);
	const double samplesPerLine = detailed ? yoke_drive::kSteps : fieldClock.samplesPerLine();
	const float fieldStart = detailed ? 0.f : static_cast<float>(wobbleSignal.startFraction);
	if (detailed) {
		const bool previous = params.drive.hysteresis > 0.f && slow == 1 &&
			wobbleSignal.sampleFields.empty() && wobbleSignal.field > 0 &&
			(!params.recoverField || std::floor((wobbleSignal.field - 1) * fieldClock.samplesPerField() + vclock::kSnap) >= params.phaseResetFrame) &&
			signalRingReadField(params.signalSlotId, previousYokeField, lines, true, wobbleSignal.field - 1);
		yoke_drive::build(coilSamples, wobbleSignal, lines, slow, params.drive, previous ? &previousYokeField : nullptr);
	}
	else for (auto& table : coilSamples) table.resize(wobbleSignal.length);
	const int tableLength = static_cast<int>(coilSamples[0].size());
	auto beamLevel = [&](double line) {
		if (!params.drive.beamInput) return 1.f;
		const double pos = wobbleSignal.startFraction + line * fieldClock.samplesPerLine();
		if (wobbleSignal.sampleAt(yoke_drive::kBlank, pos) > 0.5f) return 0.f;
		return std::clamp(1.f + wobbleSignal.sampleAt(yoke_drive::kZ, pos), 0.f, 3.f);
	};
	auto& xTable = coilSamples[0];
	auto& yTable = coilSamples[1];
	auto& zTable = coilSamples[2];
	auto& sTable = coilSamples[3];
	float maxDx = 0.f;
	float maxDy = 0.f;
	float maxS = 0.f;
	float zoomLo = 1.f;
	float zoomHi = 1.f;
	for (int i = 0; i < tableLength; ++i) {
		const size_t u = static_cast<size_t>(i);
		if (!detailed) {
			xTable[u] = sanitiseSignal(wobbleSignal.sampleAt(kDeflectionYokeDeflectX, i));
			yTable[u] = sanitiseSignal(wobbleSignal.sampleAt(kDeflectionYokeDeflectY, i));
			zTable[u] = sanitiseSignal(wobbleSignal.sampleAt(kDeflectionYokeZoom, i));
			sTable[u] = sanitiseSignal(wobbleSignal.sampleAt(kDeflectionYokeSCoil, i));
		}
		maxDx = std::max(maxDx, std::abs(xTable[u]));
		maxDy = std::max(maxDy, std::abs(yTable[u]));
		maxS = std::max(maxS, std::abs(sTable[u]));
		const float zoom = std::clamp(1.f + zTable[u], kZoomMin, kZoomMax);
		zoomLo = std::min(zoomLo, zoom);
		zoomHi = std::max(zoomHi, zoom);
	}
	// Both maps live in the unbent screen coordinates. Sample luma at
	// scanline centres, then average adjacent cells at each beam boundary.
	for (int a = 0; a < 2; ++a) {
		if (!mod[a]) continue;
		auto& map = yokeMap[a];
		map.resize(static_cast<size_t>(N) * (W + 1));
		const float amount = std::clamp(params.modAmount[a], -1.f, 1.f);
		(a == 0 ? maxDx : maxDy) += 0.5f * std::abs(amount);
		withSource(*mod[a], [&](auto src) {
			render_pool::parallelSpan(N, 4u, [&](size_t lo, size_t hi) {
				for (size_t k = lo; k < hi; ++k) {
					const float y = std::clamp((k + 0.5f) * pitch - 0.5f, 0.f, fh - 1.f);
					const int j = static_cast<int>(y);
					const auto r0 = static_cast<size_t>(j) * W * 4;
					const auto r1 = static_cast<size_t>(std::min(j + 1, height - 1)) * W * 4;
					auto luma = [&](size_t i) {
						return (src[i] * 0.2126f + src[i + 1] * 0.7152f + src[i + 2] * 0.0722f) / 255.f;
					};
					float* row = map.data() + k * (W + 1);
					float prev = 0.f;
					for (int x = 0; x < W; ++x) {
						const float b = luma(r0 + 4 * x);
						const float v = amount * (b + (y - j) * (luma(r1 + 4 * x) - b) - 0.5f);
						row[x] = x ? 0.5f * (prev + v) : v;
						prev = v;
					}
					row[W] = prev;
				}
			});
		});
	}
	// The S coil rotates the total deflection. A window with the coil silent is drawn the way it always
	// was (no rotation arithmetic at all), so a patch that never touches the S coil renders as before.
	const bool rotating = maxS > kSCoilMinSignal;
	const float turn = finiteOr(params.spinAngle, 0.f);
	const bool spinning = turn != 0.f;
	float cosSpin = 1.f, sinSpin = 0.f;
	float spinMarginX = 0.f, spinMarginY = 0.f;
	if (spinning) {
		spinTrig(turn, cosSpin, sinSpin);
		if (clampEdge) {
			const float absCos = std::abs(cosSpin), absSin = std::abs(sinSpin);
			spinMarginX = std::max(0.f, 0.5f * (absCos * fw + absSin * fh - fw));
			spinMarginY = std::max(0.f, 0.5f * (absSin * fw + absCos * fh - fh));
		}
	}
	auto tableAt = [tableLength](const std::vector<float>& table, float pos) {
		const float clamped = std::clamp(pos, 0.f, static_cast<float>(tableLength - 2));
		const int i0 = static_cast<int>(clamped);
		const float frac = clamped - static_cast<float>(i0);
		const float a = table[static_cast<size_t>(i0)];
		return a + (table[static_cast<size_t>(i0) + 1] - a) * frac;
	};

	// Clamp extends the picture past each edge with the edge's own colour, and the beam keeps going.
	// That needs cells beyond the first and last column, and scanlines beyond the first and last line,
	// enough to cover the largest excursion of the picture. Black and wrap need none.
	int extraX = 0;
	int extraY = 0;
	// A deep zoom, warped raster, or turned corner that exceeds the bounded grid can leave the
	// directly extrapolated edges inside the screen. Extend its border to the viewport with a bounded grid.
	const float spinReachX = 0.5f * (std::abs(cosSpin) * fw + std::abs(sinSpin) * fh) + 1.f;
	const float spinReachY = 0.5f * (std::abs(sinSpin) * fw + std::abs(cosSpin) * fh) + pitch;
	const bool spinExceedsGrid = spinning && (
		(hSize >= 1.f && spinReachX > zoomLo * fw * std::max(0.f, 1.5f - maxDx)) ||
		(vSize >= 1.f && spinReachY > zoomLo * fh * std::max(0.f, 1.5f - 0.5f / static_cast<float>(N) - maxDy)));
	const bool extendBorder = clampEdge && (twisted || curled || zoomLo < 0.5f || spinExceedsGrid);
	if (clampEdge) {
		const float zoomSpread = std::max(std::abs(zoomHi - 1.f), std::abs(1.f - zoomLo));
		extraX = std::min(W, static_cast<int>(std::ceil(fw * (maxDx * zoomHi + zoomSpread))) + 2);
		extraY = std::min(N, static_cast<int>(std::ceil(static_cast<float>(N) * (maxDy * zoomHi + zoomSpread))) + 2);
		if (rotating) {
			// A rotation by theta swings the corners of the picture by up to R (sin theta + 1 - cos theta)
			// pixels (R is the half diagonal), past the edges in both directions. A cell is one pixel wide
			// and a scanline `pitch` pixels tall.
			const float halfDiagonal = 0.5f * std::sqrt(fw * fw + fh * fh);
			const float theta = std::min(1.5707963f, maxS * sRadians);
			const float reach = halfDiagonal * (std::sin(theta) + 1.f - std::cos(theta)) * zoomHi;
			extraX = std::min(W, extraX + static_cast<int>(std::ceil(reach)));
			extraY = std::min(N, extraY + static_cast<int>(std::ceil(reach / pitch)));
		}
		if (extendBorder) {
			const float contraction = 0.5f * (1.f - zoomLo);
			const float warpMargin = twisted ? 0.5f : (curled ? 0.08f * std::abs(lineCurl) * depth : 0.f);
			extraX = std::min(W, std::max(extraX, 2 + static_cast<int>(std::ceil(W * (contraction + warpMargin)))));
			extraY = std::min(N, std::max(extraY, 2 + static_cast<int>(std::ceil(N * (contraction + (twisted ? warpMargin : 0.f))))));
		}
		if (spinning) {
			extraX = std::min(W, extraX + static_cast<int>(std::ceil(spinMarginX / zoomLo)));
			extraY = std::min(N, extraY + static_cast<int>(std::ceil(spinMarginY / (zoomLo * pitch))));
		}
		// A collapsed axis is a real smaller raster, not a picture to stretch past its edge.
		if (hSize < 1.f) {
			extraX = 0;
		}
		if (vSize < 1.f) {
			extraY = 0;
		}
	}

	// Colour of each scanline and cell: the average of the source rows its band covers, with the
	// flips applied. A raster with more lines than rows samples one row per line.
	wobbleColour.resize(static_cast<size_t>(N) * static_cast<size_t>(W) * 3u);  // every entry is written below
	// Even a 4096-row band of bytes sums exactly in float. Keep one line of sums
	// per job and accumulate each column in source order in both precision modes.
	const size_t stride = static_cast<size_t>(W) * 3u;
	wobbleSums.resize(stride * threads);
	withSource(source, [&](auto src) {
		render_pool::parallelChunks(threads, [&](int job) {
			float* sums = wobbleSums.data() + job * stride;
			for (int k = N * job / threads; k < N * (job + 1) / threads; ++k) {
				const int band = mirrorV ? N - 1 - k : k;
				const int y0 = std::min(height - 1, band * height / N);
				const int y1 = std::max(y0 + 1, std::min(height, (band + 1) * height / N));
				std::fill_n(sums, stride, 0.f);
				for (int y = y0; y < y1; ++y) {
					const size_t base = static_cast<size_t>(y) * W * 4u;
					for (int x = 0; x < W; ++x) {
						for (int c = 0; c < 3; ++c) sums[x * 3 + c] += src[base + x * 4 + c];
					}
				}
				const float inv = 1.f / (255.f * static_cast<float>(y1 - y0));
				float* dst = wobbleColour.data() + k * stride;
				for (int x = 0; x < W; ++x) {
					const int sx = mirrorH ? W - 1 - x : x;
					for (int c = 0; c < 3; ++c) dst[x * 3 + c] = sums[sx * 3 + c] * inv;
					if (params.drive.beamInput) {
						const float level = beamLevel(k + (x + 0.5) / W);
						for (int c = 0; c < 3; ++c) dst[x * 3 + c] *= level;
					}
				}
			}
		});
	});

	// Phase 1: where the beam lands for each cell corner. Scanline s holds corners for x = -extraX
	// to W + extraX. Scanline s - extraY is the real line k, and the edge extension uses the timing
	// of the nearest real line.
	const int Ntot = N + 2 * extraY;
	const int Wc = W + 2 * extraX + 1;
	wobbleCorners.resize(static_cast<size_t>(Ntot) * static_cast<size_t>(Wc));
	wobbleBounds.resize(static_cast<size_t>(Ntot));
	const int blocks = (Wc - 1 + kStrokeBlock - 1) / kStrokeBlock;
	strokeBounds.resize(static_cast<size_t>(Ntot) * blocks);

	// Coverage, for the brightness of a collapsed raster: a coarse grid over the screen, marked wherever a
	// stroke passes. Only kept when a size is below 1; a full-size raster never touches it.
	const int gridW = std::max(1, static_cast<int>(std::ceil(fw / kCollapseCellPx)));
	const int gridH = std::max(1, static_cast<int>(std::ceil(fh / kCollapseCellPx)));
	const size_t gridCells = static_cast<size_t>(gridW) * static_cast<size_t>(gridH);
	std::vector<unsigned char> occupancy;
	std::mutex occupancyMutex;
	if (scaled) {
		occupancy.assign(gridCells, 0);
	}
	auto markCell = [&](std::vector<unsigned char>& grid, float x, float y) {
		int cx = static_cast<int>(std::floor(x / kCollapseCellPx));
		int cy = static_cast<int>(std::floor(y / kCollapseCellPx));
		if (wrap) {
			cx = ((cx % gridW) + gridW) % gridW;
			cy = ((cy % gridH) + gridH) % gridH;
		}
		else if (cx < 0 || cx >= gridW || cy < 0 || cy >= gridH) {
			return;
		}
		grid[static_cast<size_t>(cy) * static_cast<size_t>(gridW) + static_cast<size_t>(cx)] = 1;
	};

	// Instantiate spinning corners separately. The stationary corner loops
	// preserve their float order, including the simpler path for neutral SIZE and S.
	auto landRows = [&](auto general, int sBegin, int sEnd, auto maps, auto spin) {
		constexpr bool kGeneral = decltype(general)::value;
		constexpr bool kSpin = decltype(spin)::value;
		std::vector<unsigned char> seen;
		if constexpr (kGeneral) {
			if (scaled) {
				seen.assign(gridCells, 0);
			}
		}
		for (int s = sBegin; s < sEnd; ++s) {
			const int k = s - extraY;
			const int kEdge = std::clamp(k, 0, N - 1);
			const float gy = (static_cast<float>(k) + 0.5f) / static_cast<float>(N);
			std::array<float, 2>* row = &wobbleCorners[static_cast<size_t>(s) * static_cast<size_t>(Wc)];
			float lo = std::numeric_limits<float>::max();
			float hi = -std::numeric_limits<float>::max();
			for (int c = 0; c < Wc; ++c) {
				const int x = c - extraX;
				const float gx0 = static_cast<float>(x) / fw;
				const float pos = static_cast<float>((static_cast<float>(kEdge) + gx0) * samplesPerLine) + fieldStart;
				float dx = tableAt(xTable, pos);
				float dy = tableAt(yTable, pos);
				if constexpr (decltype(maps)::value) {
					const size_t cell = static_cast<size_t>(kEdge) * (W + 1) + std::clamp(x, 0, W);
					if (mod[0]) dx += yokeMap[0][cell];
					if (mod[1]) dy += yokeMap[1][cell];
				}
				const float zoom = std::clamp(1.f + tableAt(zTable, pos), kZoomMin, kZoomMax);

				// Static geometry on the landing position: twist and line curl, as before.
				float gx = extendBorder ? std::clamp(gx0, 0.f, 1.f) : gx0;
				float gyy = extendBorder ? std::clamp(gy, 0.5f / N, (N - 0.5f) / N) : gy;
				if (reverseH) gx = 1.f - gx;
				if (reverseV) gyy = 1.f - gyy;
				if (twisted || curled) {
					const float cx0 = gx * 2.f - 1.f;
					const float cy0 = gyy * 2.f - 1.f;
					if (twisted) {
						const float angle = -twist * depth * cy0 * 1.35f;
						const float ca = std::cos(angle);
						const float sa = std::sin(angle);
						gx = (cx0 * ca - cy0 * sa) * 0.5f + 0.5f;
						gyy = (cx0 * sa + cy0 * ca) * 0.5f + 0.5f;
					}
					else {
						gx = cx0 * 0.5f + 0.5f;
						gyy = cy0 * 0.5f + 0.5f;
					}
					gx -= depth * 0.08f * lineCurl * (cy0 * std::abs(cy0));
				}

				float px;
				float py;
				if constexpr (!kGeneral) {
					// Yoke zoom about the centre, then the beam displacement.
					px = fw * (0.5f + zoom * (gx - 0.5f + dx));
					py = fh * (0.5f + zoom * (gyy - 0.5f + dy));
				}
				else {
					// Total deflection from the centre, in pixels so a circle stays round: the normal scan
					// (scaled by SIZE) plus the H and V coils. The S coil rotates it, then the yoke zoom scales it.
					float ox = fw * ((gx - 0.5f) * hSize + dx);
					float oy = fh * ((gyy - 0.5f) * vSize + dy);
					if (rotating) {
						const float angle = tableAt(sTable, pos) * sRadians;
						const float ca = std::cos(angle);
						const float sa = std::sin(angle);
						const float rx = ox * ca - oy * sa;
						oy = ox * sa + oy * ca;
						ox = rx;
					}
					px = fw * 0.5f + zoom * ox;
					py = fh * 0.5f + zoom * oy;
				}
				if (extendBorder) {
					if (x < 0 || x > W) {
						float target = (x < 0) != reverseH ? -1.f : fw + 1.f;
						if constexpr (kSpin) target += (x < 0) != reverseH ? -spinMarginX : spinMarginX;
						const float fraction = static_cast<float>(std::max(-x, x - W)) / extraX;
						px += (target - px) * fraction;
					}
					if (k != kEdge) {
						float target = (k < 0) != reverseV ? -pitch : fh + pitch;
						if constexpr (kSpin) target += (k < 0) != reverseV ? -spinMarginY : spinMarginY;
						const float fraction = static_cast<float>(std::abs(k - kEdge)) / extraY;
						py += (target - py) * fraction;
					}
				}
				if constexpr (kSpin) {
					// A positive turn is counterclockwise in screen coordinates.
					// Zoom is uniform about the same centre, so it commutes with this turn.
					const float x = px - fw * 0.5f;
					const float y = py - fh * 0.5f;
					px = fw * 0.5f + (x * cosSpin + y * sinSpin);
					py = fh * 0.5f + (y * cosSpin - x * sinSpin);
				}
				row[c] = {px, py};
				lo = std::min(lo, py);
				hi = std::max(hi, py);
			}
			wobbleBounds[static_cast<size_t>(s)] = {lo, hi};
			boundStrokes(strokeBounds.data() + static_cast<size_t>(s) * blocks, Wc - 1,
				[row](int i) { return row[i][1]; });
			if constexpr (kGeneral) {
				if (scaled) {
					// Mark the cells this scanline's strokes pass through. A long stroke is sampled along its
					// length, so a fast coil still counts the ground it covers.
					for (int c = 0; c + 1 < Wc; ++c) {
						const float ax = row[c][0];
						const float ay = row[c][1];
						const float bx = row[c + 1][0];
						const float by = row[c + 1][1];
						const float length = std::hypot(bx - ax, by - ay);
						const int steps = std::clamp(static_cast<int>(std::ceil(length / kCollapseCellPx)), 1, kCollapseMaxSteps);
						for (int i = 0; i < steps; ++i) {
							const float t = (static_cast<float>(i) + 0.5f) / static_cast<float>(steps);
							markCell(seen, ax + (bx - ax) * t, ay + (by - ay) * t);
						}
					}
				}
			}
		}
		if constexpr (kGeneral) {
			if (scaled) {
				std::lock_guard<std::mutex> lock(occupancyMutex);
				for (size_t i = 0; i < gridCells; ++i) {
					occupancy[i] |= seen[i];
				}
			}
		}
	};
	// Keep the unmapped landing arithmetic in a separate instantiation. In a
	// plugin build reassociating the displacement terms changes old pictures.
	parallelRanges(Ntot, threads, [&](int sBegin, int sEnd) {
		auto land = [&](auto general, auto spin) {
			if (mod[0] || mod[1]) landRows(general, sBegin, sEnd, std::true_type {}, spin);
			else landRows(general, sBegin, sEnd, std::false_type {}, spin);
		};
		if (spinning) land(std::true_type {}, std::true_type {});
		else if (rotating || scaled) land(std::true_type {}, std::false_type {});
		else land(std::false_type {}, std::false_type {});
	});

	// Collapse brightness. depositPath gives every cell the same energy whatever its path, so a raster
	// squeezed onto a line (or a point) stacks all its energy there and goes solid white. The share of the
	// screen the strokes actually cover gives the gain back: full compensation when a size is 0, none at 1,
	// continuous in between. A line is a few pixels wide in a 4 pixel cell, so it still reads bright.
	float coverageGain = 1.f;
	if (scaled) {
		size_t covered = 0;
		for (size_t i = 0; i < gridCells; ++i) {
			covered += occupancy[i];
		}
		const float coverage = static_cast<float>(covered) / static_cast<float>(gridCells);
		const float collapse = 1.f - std::min(hSize, vSize);
		coverageGain = (1.f + (coverage - 1.f) * collapse) * (1.f + (kCollapseBoost - 1.f) * collapse);
	}

	// Phase 2: deposit. Each thread owns a band of rows, so no two threads write one pixel. Every
	// thread visits the scanlines that reach its band and writes only those rows.
	const float spotFraction = std::clamp(finiteOr(params.spot, 0.2f), 0.05f, 2.f);
	// The synthetic strips can spread farther apart than real scanlines.
	// Scale their spot with SPOT so they fill the edge without changing the
	// focus of the actual scan.
	const float borderSpread = extendBorder && twisted ? 1.75f * std::min(1.f, std::abs(twist) * depth) : 0.f;
	float gain = kWobbleGain * pitch;  // energy per cell at rest (one pixel of path), per unit colour
	if (scaled) {
		gain *= params.compensation == 1.f ? coverageGain : 1.f + clamp01(params.compensation) * (coverageGain - 1.f);
	}
	const float* colour = wobbleColour.data();
	const std::array<float, 2>* corners = wobbleCorners.data();
	const std::array<float, 2>* bounds = wobbleBounds.data();
	if (spinning) {
		const float spotSigma = std::max(kMinSpotPx, spotFraction * pitch);
		const crt::RotatedBeamSpot rotSpot(spotSigma, cosSpin, sinSpin);
		const crt::RotatedBeamSpot rotBorderSpot = borderSpread > 0.f
			? crt::RotatedBeamSpot(std::max(kMinSpotPx, spotFraction * (pitch + borderSpread)), cosSpin, sinSpin)
			: crt::RotatedBeamSpot();
		const float pad = static_cast<float>(std::max(rotSpot.reach(), rotBorderSpot.reach())) + 1.f;
		parallelRanges(height, threads > 1 ? threads * 4 : 1, [&](int bandY0, int bandY1) {
			const float y0 = static_cast<float>(bandY0);
			const float y1 = static_cast<float>(bandY1);
			for (int s = 0; s < Ntot; ++s) {
				const int k = s - extraY;
				const float lo = bounds[s][0];
				const float hi = bounds[s][1];
				int kyLo = 0;
				int kyHi = 0;
				if (wrap) {
					kyLo = static_cast<int>(std::ceil((y0 - pad - hi) / fh));
					kyHi = static_cast<int>(std::ceil((y1 + pad - lo) / fh)) - 1;
				}
				else if (hi + pad < y0 || lo - pad >= y1) {
					continue;
				}
				for (int ky = kyLo; ky <= kyHi; ++ky) {
					const float ty = static_cast<float>(ky) * fh;
					for (int block = 0; block < blocks; ++block) {
						const auto& range = strokeBounds[static_cast<size_t>(s) * blocks + block];
						if (range[1] + ty + pad < y0 || range[0] + ty - pad >= y1) continue;
						const int first = block * kStrokeBlock;
						const int end = std::min(first + kStrokeBlock, Wc - 1);
						for (int c = first; c < end; ++c) {
							const int x = c - extraX;
							const float* rgb;
							if (clampEdge) {
								rgb = colour + (static_cast<size_t>(std::clamp(k, 0, N - 1)) * static_cast<size_t>(W) + static_cast<size_t>(std::clamp(x, 0, W - 1))) * 3u;
							}
							else {
								if (x < 0 || x >= W) continue;
								rgb = colour + (static_cast<size_t>(k) * static_cast<size_t>(W) + static_cast<size_t>(x)) * 3u;
							}
							if (rgb[0] <= 0.f && rgb[1] <= 0.f && rgb[2] <= 0.f) continue;
							const std::array<float, 2>& a = corners[static_cast<size_t>(s) * static_cast<size_t>(Wc) + static_cast<size_t>(c)];
							const std::array<float, 2>& b = corners[static_cast<size_t>(s) * static_cast<size_t>(Wc) + static_cast<size_t>(c) + 1u];
							if (!wrap) {
								if (std::max(a[1], b[1]) + pad < y0 || std::min(a[1], b[1]) - pad >= y1) continue;
								const bool synthetic = k < 0 || k >= N || x < 0 || x >= W;
								crt::depositPathRotated(energy, synthetic && borderSpread > 0.f ? rotBorderSpot : rotSpot, a[0], a[1], b[0], b[1], rgb, gain, bandY0, bandY1);
								continue;
							}
							const float minY = std::min(a[1], b[1]) + ty;
							const float maxY = std::max(a[1], b[1]) + ty;
							if (maxY + pad < y0 || minY - pad >= y1) continue;
							const float minX = std::min(a[0], b[0]);
							const float maxX = std::max(a[0], b[0]);
							const int kxLo = static_cast<int>(std::ceil((-pad - maxX) / fw));
							const int kxHi = static_cast<int>(std::ceil((fw + pad - minX) / fw)) - 1;
							for (int kx = kxLo; kx <= kxHi; ++kx) {
								const float tx = static_cast<float>(kx) * fw;
								crt::depositPathRotated(energy, rotSpot, a[0] + tx, a[1] + ty, b[0] + tx, b[1] + ty, rgb, gain, bandY0, bandY1);
							}
						}
					}
				}
			}
		});
		if (params.retrace > 0.f) {
			const float white[3] = {1.f, 1.f, 1.f};
			for (int k = 0; k < N; ++k) {
				const auto& a = corners[static_cast<size_t>(k + extraY) * Wc + extraX + W];
				const auto& b = corners[static_cast<size_t>((k + 1) % N + extraY) * Wc + extraX];
				const float level = gain * W * 0.18f * clamp01(params.retrace) * beamLevel(k + 1.0);
				const int x0 = wrap ? static_cast<int>(std::ceil((-pad - std::max(a[0], b[0])) / fw)) : 0;
				const int x1 = wrap ? static_cast<int>(std::ceil((fw + pad - std::min(a[0], b[0])) / fw)) - 1 : 0;
				const int y0 = wrap ? static_cast<int>(std::ceil((-pad - std::max(a[1], b[1])) / fh)) : 0;
				const int y1 = wrap ? static_cast<int>(std::ceil((fh + pad - std::min(a[1], b[1])) / fh)) - 1 : 0;
				for (int ky = y0; ky <= y1; ++ky) for (int kx = x0; kx <= x1; ++kx) {
					const float tx = kx * fw;
					const float ty = ky * fh;
					crt::depositPathRotated(energy, rotSpot, a[0] + tx, a[1] + ty, b[0] + tx, b[1] + ty,
						white, level, 0, height);
				}
			}
		}
		return;
	}
	const crt::BeamSpot spot(std::max(kMinSpotPx, spotFraction * pitch));
	const crt::BeamSpot borderSpot(borderSpread > 0.f ? std::max(kMinSpotPx, spotFraction * (pitch + borderSpread)) : 0.f);
	const float pad = static_cast<float>(std::max(spot.reach(), borderSpot.reach())) + 1.f;
	parallelRanges(height, threads > 1 ? threads * 4 : 1, [&](int bandY0, int bandY1) {
		const float y0 = static_cast<float>(bandY0);
		const float y1 = static_cast<float>(bandY1);
		for (int s = 0; s < Ntot; ++s) {
			const int k = s - extraY;
			const float lo = bounds[s][0];
			const float hi = bounds[s][1];
			// Wrap draws the line again at each whole-screen vertical offset that reaches this band.
			int kyLo = 0;
			int kyHi = 0;
			if (wrap) {
				kyLo = static_cast<int>(std::ceil((y0 - pad - hi) / fh));
				kyHi = static_cast<int>(std::ceil((y1 + pad - lo) / fh)) - 1;
			}
			else if (hi + pad < y0 || lo - pad >= y1) {
				continue;
			}
			for (int ky = kyLo; ky <= kyHi; ++ky) {
				const float ty = static_cast<float>(ky) * fh;
				for (int block = 0; block < blocks; ++block) {
					const auto& range = strokeBounds[static_cast<size_t>(s) * blocks + block];
					if (range[1] + ty + pad < y0 || range[0] + ty - pad >= y1) continue;
					const int first = block * kStrokeBlock;
					const int end = std::min(first + kStrokeBlock, Wc - 1);
					for (int c = first; c < end; ++c) {
						const int x = c - extraX;
						const float* rgb;
						if (clampEdge) {
							rgb = colour + (static_cast<size_t>(std::clamp(k, 0, N - 1)) * static_cast<size_t>(W) + static_cast<size_t>(std::clamp(x, 0, W - 1))) * 3u;
						}
						else {
							if (x < 0 || x >= W) {
								continue;
							}
							rgb = colour + (static_cast<size_t>(k) * static_cast<size_t>(W) + static_cast<size_t>(x)) * 3u;
						}
						if (rgb[0] <= 0.f && rgb[1] <= 0.f && rgb[2] <= 0.f) {
							continue;  // black adds no energy
						}
						const std::array<float, 2>& a = corners[static_cast<size_t>(s) * static_cast<size_t>(Wc) + static_cast<size_t>(c)];
						const std::array<float, 2>& b = corners[static_cast<size_t>(s) * static_cast<size_t>(Wc) + static_cast<size_t>(c) + 1u];
						if (!wrap) {
							// A stroke that misses this band adds nothing to it (the same test the wrap case makes below), so
							// it is not walked once per band.
							if (std::max(a[1], b[1]) + pad < y0 || std::min(a[1], b[1]) - pad >= y1) {
								continue;
							}
							const bool synthetic = k < 0 || k >= N || x < 0 || x >= W;
							crt::depositPath(energy, synthetic && borderSpread > 0.f ? borderSpot : spot, a[0], a[1], b[0], b[1], rgb, gain, bandY0, bandY1);
							continue;
						}
						// A stroke that misses this band at this repeat adds nothing to it. Skipping the call here
						// costs nothing; depositPath would walk the whole path (up to 4096 steps) to find that out,
						// once per repeat, which is what made a wildly deflected wrap frame take minutes.
						const float minY = std::min(a[1], b[1]) + ty;
						const float maxY = std::max(a[1], b[1]) + ty;
						if (maxY + pad < y0 || minY - pad >= y1) {
							continue;
						}
						const float minX = std::min(a[0], b[0]);
						const float maxX = std::max(a[0], b[0]);
						const int kxLo = static_cast<int>(std::ceil((-pad - maxX) / fw));
						const int kxHi = static_cast<int>(std::ceil((fw + pad - minX) / fw)) - 1;
						for (int kx = kxLo; kx <= kxHi; ++kx) {
							const float tx = static_cast<float>(kx) * fw;
							crt::depositPath(energy, spot, a[0] + tx, a[1] + ty, b[0] + tx, b[1] + ty, rgb, gain, bandY0, bandY1);
						}
					}
				}
			}
		}
	});

	// Retrace is a dim white return from the last visible point of a
	// sweep to the next start. The final return traverses the whole field.
	if (params.retrace > 0.f) {
		const float white[3] = {1.f, 1.f, 1.f};
		for (int k = 0; k < N; ++k) {
			const auto& a = corners[static_cast<size_t>(k + extraY) * Wc + extraX + W];
			const auto& b = corners[static_cast<size_t>((k + 1) % N + extraY) * Wc + extraX];
			const float level = gain * W * 0.18f * clamp01(params.retrace) * beamLevel(k + 1.0);
			const int x0 = wrap ? static_cast<int>(std::ceil((-pad - std::max(a[0], b[0])) / fw)) : 0;
			const int x1 = wrap ? static_cast<int>(std::ceil((fw + pad - std::min(a[0], b[0])) / fw)) - 1 : 0;
			const int y0 = wrap ? static_cast<int>(std::ceil((-pad - std::max(a[1], b[1])) / fh)) : 0;
			const int y1 = wrap ? static_cast<int>(std::ceil((fh + pad - std::min(a[1], b[1])) / fh)) - 1 : 0;
			for (int ky = y0; ky <= y1; ++ky) for (int kx = x0; kx <= x1; ++kx) {
				const float tx = kx * fw;
				const float ty = ky * fh;
				crt::depositPath(energy, spot, a[0] + tx, a[1] + ty, b[0] + tx, b[1] + ty,
					white, level, 0, height);
			}
		}
	}
}

namespace {

// Phosphor and tone, as the DeflectionYoke (see docs/architecture.md, "Scan Processor").
constexpr float kScanProcessorPersistMax = 0.9f;
// Energy per scan column per unit of line pitch for a full-level beam. Spreads over the spot, so the
// picture's brightness is the same whatever the line count.
constexpr float kScanProcessorGain = 0.8f;
constexpr float kScanProcessorToneK = 1.6f;
// Spot sigma across the line, in units of the line pitch, with a floor in pixels.
constexpr float kScanProcessorMinSpotPx = 0.3f;
// Green/white phosphor for the monochrome beam.
constexpr float kScanProcessorPhosphorR = 0.62f;
constexpr float kScanProcessorPhosphorG = 1.0f;
constexpr float kScanProcessorPhosphorB = 0.72f;

}  // namespace

void VideoGraphRenderer::renderScanProcessorFrame(int busId, const Frame& source, const Frame* liftSource, Frame& out, int width, int height, const ScanProcessorParams& params) {
	// Model (see docs/architecture.md, "Scan Processor"). Each scanline is one continuous beam stroke across the
	// source. For a point at ramp r along line k (line ramp L = (k + 0.5) / N):
	//   x = hPos + hWidth (r + DEFLECT X)
	//   y = vPos + vHeight (L + DEFLECT Y) - lumaGain x luma(r, L)
	// Luma is the source averaged over the rows of the line's band and bilinear in x, so there are no steps.
	// DEFLECT X, DEFLECT Y, BLANK and beam Z are read from the signal ring at each point's scan time, (k + r) x line time.
	// Preserve the original fallback for out-of-range bus requests below the dial.
	const int lines = params.lines < 8 ? 16 : std::min(params.lines, 2048);
	const int slow = std::clamp(params.slow, 1, 128);
	BeamState& bs = beam[static_cast<size_t>(busId)];
	const auto& dcu = params.dcu;
	const bool dcuActive = dcu.mode != scan_dcu::Off;
	if (dcuActive && !dcu.capture && !signalRingHasAux(params.signalSlotId))
		signalRingEnsureAux(params.signalSlotId);
	const SignalWindow* captured = bs.capture.read(params.signalSlotId, lines, slow, false, beamWindow,
		true, dcuActive && dcu.capture);
	const bool haveSignal = captured && captured->valid();
	const SignalWindow& scanProcessorSignal = haveSignal ? *captured : beamWindow;
	const bool rolling = haveSignal && !scanProcessorSignal.sampleOffsets.empty();
	if (!bs.energy.matches(width, height)) {
		bs.energy.resize(width, height);
		bs.hasBeam = false;
	}
	const float retention = kScanProcessorPersistMax * clamp01(params.persist);
	if (!bs.hasBeam) bs.lastExposure = -1.0;
	auto& accumulated = beam_response::begin(bs.energy, beamDraw, params.beam, retention, bs.lastExposure);

	// Scan space: lines are rows and the sweep runs along columns. ROTATE 90 swaps the output axes at
	// the end, so the beam stroke and its spot are always drawn across rows.
	const bool rotate = params.rotate;
	const bool quarterTurn = rotate && dcuActive;
	const int SW = rotate ? height : width;
	const int SH = rotate ? width : height;
	const float fsw = static_cast<float>(SW);
	const float fsh = static_cast<float>(SH);
	const float pitch = fsh / static_cast<float>(lines);
	const auto& surface = params.view;
	// The original row kernel is calibrated for the horizontal sweep. Use a
	// round spot when a sweep can turn vertical, as on Scope Trace.
	const bool round = surface.surface || surface.redirected();
	const float sigma = std::max(kScanProcessorMinSpotPx, std::clamp(params.spot, 0.025f, 1.5f) * pitch);
	const crt::BeamSpot spot(round ? std::min(3.f, sigma) : sigma,
		round ? crt::BeamSpot::Shape::Round : crt::BeamSpot::Shape::Row);
	const float gain = kScanProcessorGain * pitch * (dcuActive ? 1.f : std::max(0.f, params.intensity));
	const float zi = clamp01(params.zIntensity);
	const bool colour = params.color;
	const float lumaGain = std::clamp(params.lumaGain, -1.f, 1.f);
	const float hPos = params.hPos;
	const float hWidth = params.hWidth;
	const float vPos = params.vPos;
	const float vHeight = params.vHeight;
	const int threads = render_pool::threadBudget();

	const int S = SW;      // one segment per scan column
	const int P = S + 1;   // points per line
	scanProcessorPoints.resize(static_cast<size_t>(lines) * static_cast<size_t>(P));
	scanProcessorBounds.resize(static_cast<size_t>(lines));
	const int blocks = (S + kStrokeBlock - 1) / kStrokeBlock;
	strokeBounds.resize(static_cast<size_t>(lines) * blocks);
	const float lineSec = static_cast<float>(vclock::Clock(48000.0, lines, slow).lineSeconds());  // the clock's line time; the rate does not enter it
	const float bandH = static_cast<float>(height) / static_cast<float>(lines);
	// LIFT IN picture, or null: then the main picture supplies the lift as well as the brightness and colour.
	// Either picture may be bytes or floats (0..255 units); the pixel readers below follow its format.
	const VideoFrame& pixels = source;
	const VideoFrame* liftPixels = (liftSource && liftSource->count() == source.count()) ? liftSource : nullptr;

	// Phase 1: points for each line. Each thread keeps its own row buffer.
	const bool extended = surface.active();
	const bool testDepth = surface.hides();
	const bool joinRays = surface.sweep == scan_surface::Rays;
	const scan_surface::View view(surface, SW, SH);
	if (extended) scanDepth.resize(static_cast<size_t>(lines) * P);
	const auto picture = mixedSourceOf(source);
	const auto heightMap = mixedSourceOf(liftPixels ? *liftPixels : source);

	// In TRACE, read the image at the location visited by the sweep. In WRAP,
	// the original image rows follow the sweep like a texture.
	auto sampleAt = [width, height](MixedSource src, scan_surface::Path uv, float* rgba) {
		const float x = std::clamp(uv.u * width - 0.5f, 0.f, static_cast<float>(width - 1));
		const float y = std::clamp(uv.v * height - 0.5f, 0.f, static_cast<float>(height - 1));
		const int ix = static_cast<int>(x), iy = static_cast<int>(y);
		const size_t a = (static_cast<size_t>(iy) * width + ix) * 4;
		const size_t b = ix + 1 < width ? a + 4 : a;
		const size_t dy = iy + 1 < height ? static_cast<size_t>(width) * 4 : 0;
		for (int c = 0; c < 3; ++c) {
			const float top = src[a + c] + (x - ix) * (src[b + c] - src[a + c]);
			const float bottom = src[a + dy + c] + (x - ix) * (src[b + dy + c] - src[a + dy + c]);
			rgba[c] = (top + (y - iy) * (bottom - top)) / 255.f;
		}
		rgba[3] = 0.2126f * rgba[0] + 0.7152f * rgba[1] + 0.0722f * rgba[2];
	};
	// Choose once per band. TRACE goes straight to the source in two
	// dimensions and needs neither the WRAP scanline buffers nor their fill.
	enum Mapping { Original, Wrap, Trace };
	auto buildRows = [&](auto mode, int kBegin, int kEnd) {
		using namespace scan_dcu;
		constexpr bool mapped = decltype(mode)::value != Original;
		constexpr bool trace = decltype(mode)::value == Trace;
		scan_surface::Profile profile;
		struct Geometry {
			float width, height, x, y;
		};
		std::vector<Geometry> geometry(mapped && dcuActive ? P : 0);
		const auto wrapped = [](float u) { return u - std::floor(u); };
		const int spiralPadding = trace && surface.sweep == scan_surface::Spiral
			&& (surface.smooth > 0.f || surface.detail != 0.f)
			? std::max(scan_surface::Profile::smoothRadius(surface, P), scan_surface::Profile::fineRadius(P)) : 0;
		if constexpr (mapped) profile.values.reserve(P + 2 * spiralPadding);
		std::vector<float> row(trace ? 0u : static_cast<size_t>(width) * 4u);  // R, G, B, luma per source column
		std::vector<float> liftRow(!trace && liftPixels ? static_cast<size_t>(width) * 4u : 0u);  // the LIFT IN picture, when patched
		// Fills one row buffer (R, G, B, luma) for line k from a picture.
		const auto fillRow = [&](const VideoFrame& frame, std::vector<float>& row, int k) {
		withSource(frame, [&](auto px) {
		// Source row for this line: an area average over its band, or bilinear when lines outnumber rows.
		if (bandH >= 1.f) {
			const int y0 = std::min(height - 1, static_cast<int>(std::floor(static_cast<float>(k) * bandH)));
			const int y1 = std::clamp(static_cast<int>(std::floor(static_cast<float>(k + 1) * bandH)), y0 + 1, height);
			std::fill(row.begin(), row.end(), 0.f);
			for (int y = y0; y < y1; ++y) {
				const size_t line = static_cast<size_t>(y) * static_cast<size_t>(width) * 4u;
				for (int x = 0; x < width; ++x) {
					float* d = &row[static_cast<size_t>(x) * 4u];
					d[0] += px[line + static_cast<size_t>(x) * 4u + 0u];
					d[1] += px[line + static_cast<size_t>(x) * 4u + 1u];
					d[2] += px[line + static_cast<size_t>(x) * 4u + 2u];
				}
			}
			const float inv = 1.f / (255.f * static_cast<float>(y1 - y0));
			for (int x = 0; x < width; ++x) {
				float* d = &row[static_cast<size_t>(x) * 4u];
				d[0] *= inv;
				d[1] *= inv;
				d[2] *= inv;
			}
		}
		else {
			const float fy = std::clamp((static_cast<float>(k) + 0.5f) * bandH - 0.5f, 0.f, static_cast<float>(height - 1));
			const int ya = static_cast<int>(fy);
			const int yb = std::min(ya + 1, height - 1);
			const float fr = fy - static_cast<float>(ya);
			const size_t la = static_cast<size_t>(ya) * static_cast<size_t>(width) * 4u;
			const size_t lb = static_cast<size_t>(yb) * static_cast<size_t>(width) * 4u;
			for (int x = 0; x < width; ++x) {
				float* d = &row[static_cast<size_t>(x) * 4u];
				for (int c = 0; c < 3; ++c) {
					d[c] = ((px[la + static_cast<size_t>(x) * 4u + static_cast<size_t>(c)] * (1.f - fr) + px[lb + static_cast<size_t>(x) * 4u + static_cast<size_t>(c)] * fr)) / 255.f;
				}
			}
		}
		for (int x = 0; x < width; ++x) {
			float* d = &row[static_cast<size_t>(x) * 4u];
			d[3] = 0.2126f * d[0] + 0.7152f * d[1] + 0.0722f * d[2];
		}
		});
		};
		for (int k = kBegin; k < kEnd; ++k) {
			if constexpr (!trace) {
				fillRow(pixels, row, k);
				if (liftPixels) fillRow(*liftPixels, liftRow, k);
			}
			const float L = (static_cast<float>(k) + 0.5f) / static_cast<float>(lines);
			const int group = dcu.groupAt(k, L);
			const auto& groupA = dcu.group[group];
			const auto& groupB = dcu.end[group];
			const int before = k > 0 ? spiralPadding : 0;
			const int after = k + 1 < lines ? spiralPadding : 0;
			if constexpr (mapped) profile.values.resize(P + before + after);
			if constexpr (trace) {
				const auto sampleSpiralLift = [&](int turn, int s) {
					const float r = static_cast<float>(s) / S;
					float v[4];
					sampleAt(heightMap, view.path(r, L, turn, lines, 0.f, 0.f), v);
					return v[3];
				};
				for (int i = 0; i < before; ++i) profile.values[i] = sampleSpiralLift(k - 1, S - before + i);
				for (int i = 0; i < after; ++i) profile.values[before + P + i] = sampleSpiralLift(k + 1, 1 + i);
			}
			ScanProcessorPoint* pts = &scanProcessorPoints[static_cast<size_t>(k) * static_cast<size_t>(P)];
			float lo = std::numeric_limits<float>::max();
			float hi = -std::numeric_limits<float>::max();
			for (int s = 0; s <= S; ++s) {
				const float r = static_cast<float>(s) / static_cast<float>(S);
				float v[4];
				float lift;

				float dx = 0.f;
				float dy = 0.f;
				float blank = 0.f;
				float beamZ = 0.f;
				bool sampled = !params.requiresSignal || haveSignal;
				bool readDcu = false;
				int first = 0, next = 0;
				float fraction = 0.f;
				if (haveSignal) {
					const float sweepTime = mapped && surface.sweep == scan_surface::Alternating && (k & 1) ? 1.f - r : r;
					const float t = (static_cast<float>(k) + sweepTime) * lineSec;
					if (rolling) {
						const bool capturedPoint = scanProcessorSignal.scanSpan(t, first, next, fraction);
						sampled = capturedPoint || !params.requiresSignal;
						if (capturedPoint) {
							readDcu = dcu.capture;
							dx = scanProcessorSignal.sampleBetween(kScanProcessorDeflectX, first, next, fraction);
							dy = scanProcessorSignal.sampleBetween(kScanProcessorDeflectY, first, next, fraction);
							blank = scanProcessorSignal.sampleBetween(kScanProcessorBlank, first, next, fraction);
							beamZ = scanProcessorSignal.sampleBetween(kScanProcessorZ, first, next, fraction);
						}
					}
					else {
						dx = scanProcessorSignal.valueAtScanTime(kScanProcessorDeflectX, t);
						dy = scanProcessorSignal.valueAtScanTime(kScanProcessorDeflectY, t);
						blank = scanProcessorSignal.valueAtScanTime(kScanProcessorBlank, t);
						beamZ = scanProcessorSignal.valueAtScanTime(kScanProcessorZ, t);
						if (dcuActive && dcu.capture) {
							const double pos = std::clamp(scanProcessorSignal.startFraction
								+ static_cast<double>(t) * scanProcessorSignal.sampleRate,
								0.0, static_cast<double>(scanProcessorSignal.length - 1));
							first = static_cast<int>(pos);
							next = std::min(first + 1, scanProcessorSignal.length - 1);
							fraction = static_cast<float>(pos - first);
							readDcu = true;
						}
					}
				}

				float phase = 0.f;
				float level = 1.f;
				Geometry g {hWidth, vHeight, hPos, vPos};
				if (dcuActive) {
					auto capturedControl = [&](int channel) {
						return scanProcessorSignal.sampleBetween(kSignalRingChannels + channel, first, next, fraction);
					};
					const float cue = readDcu ? capturedControl(kCue) : dcu.cue;
					auto mix = [cue](float a, float b) { return a + cue * (b - a); };
					auto control = [&](int c) {
						return readDcu ? capturedControl(group * Controls + c) : mix(groupA.value[c], groupB.value[c]);
					};
					const float zoom = control(Zoom);
					g.width = control(Width) * zoom;
					g.height = control(Height) * zoom;
					g.x = control(Horizontal) + mix(groupA.centerX, groupB.centerX) * (1.f - g.width);
					g.y = control(Vertical) + mix(groupA.centerY, groupB.centerY) * (1.f - g.height);
					phase = mix(groupA.phase, groupB.phase);
					level = control(Intensity);
					level *= 1.f - dcu.compensation * (1.f - std::clamp(std::abs(g.width * g.height), 0.05f, 1.f));
					if constexpr (mapped) geometry[s] = g;
				}
				if constexpr (!trace) {
					// Bilinear source sample at column r x width (pixel centres at x + 0.5).
					const float fx = phase != 0.f
						? wrapped(r + phase) * static_cast<float>(width) - 0.5f
						: std::clamp(r * static_cast<float>(width) - 0.5f, 0.f, static_cast<float>(width - 1));
					const int base = fx < 0.f ? -1 : static_cast<int>(fx);
					const int i0 = base < 0 ? width - 1 : base;
					const int i1 = phase != 0.f ? (i0 + 1) % width : std::min(i0 + 1, width - 1);
					const float fr = fx - static_cast<float>(base);
					const float* a = &row[static_cast<size_t>(i0) * 4u];
					const float* b = &row[static_cast<size_t>(i1) * 4u];
					for (int c = 0; c < 4; ++c) {
						v[c] = a[c] + (b[c] - a[c]) * fr;
					}
					// The lift comes from the LIFT IN picture when there is one; brightness and colour stay with v.
					lift = v[3];
					if (liftPixels) {
						const float* la = &liftRow[static_cast<size_t>(i0) * 4u];
						const float* lb = &liftRow[static_cast<size_t>(i1) * 4u];
						lift = la[3] + (lb[3] - la[3]) * fr;
					}
				}


				ScanProcessorPoint& p = pts[s];
				p.sampled = sampled;
				if constexpr (mapped) {
					const auto uv = view.path(r, L, k, lines, dx, dy);
					if constexpr (trace) {
						const auto sourceUv = phase != 0.f ? scan_surface::Path {wrapped(uv.u + phase), uv.v} : uv;
						sampleAt(picture, sourceUv, v);
						lift = v[3];
						if (liftPixels) {
							float value[4];
							sampleAt(heightMap, sourceUv, value);
							lift = value[3];
						}
						if (uv.u < 0.f || uv.u > 1.f || uv.v < 0.f || uv.v > 1.f) blank = 1.f;
					}
					profile.values[before + s] = lift;
					p.x = uv.u + (surface.sweep == scan_surface::XY ? 0.f : dx);
					p.y = uv.v + (surface.sweep == scan_surface::XY ? 0.f : dy);
				}
				else {
					const float xn = g.x + g.width * (r + dx);
					const float yn = g.y + g.height * (L + dy) - lumaGain * lift;
					p.x = xn * fsw;
					p.y = yn * fsh;
				}
				// Z-INTENSITY: 1 + z (2 luma - 1), so a dark picture is dimmer and a bright one brighter.
				// Beam Z scales the whole beam: 0 leaves it alone, -1 turns it off, +1 doubles it.
				p.energy = blank > 0.5f ? 0.f : (1.f + zi * (2.f * v[3] - 1.f)) * std::max(0.f, 1.f + beamZ);
				if (dcuActive) {
					p.energy *= level;
					if (dcu.rescan)
						p.energy *= dcu.pedestal + (1.f - dcu.pedestal) * std::clamp(v[3], 0.f, 1.f);
				}
				if (dcuActive && dcu.rescan) {
					p.r = p.g = p.b = 1.f;
				}
				else if (colour) {
					p.r = v[0];
					p.g = v[1];
					p.b = v[2];
				}
				else {
					p.r = kScanProcessorPhosphorR;
					p.g = kScanProcessorPhosphorG;
					p.b = kScanProcessorPhosphorB;
				}
				if constexpr (!mapped) {
					lo = std::min(lo, p.y);
					hi = std::max(hi, p.y);
				}
			}
			if constexpr (mapped) {
				profile.shape(surface, before, after);
				float* z = scanDepth.data() + static_cast<size_t>(k) * P;
				for (int s = 0; s <= S; ++s) {
					auto& p = pts[s];
					const Geometry g = dcuActive ? geometry[s] : Geometry {hWidth, vHeight, hPos, vPos};
					const auto q = view.project({p.x, p.y}, profile.values[before + s] * lumaGain, g.width, g.height, g.x, g.y);
					p.x = q.x * fsw;
					p.y = q.y * fsh;
					z[s] = q.visible && p.sampled ? q.z : scan_surface::clipped;
					if (!q.visible) p.energy = 0.f;
					lo = std::min(lo, p.y);
					hi = std::max(hi, p.y);
				}
			}
			scanProcessorBounds[static_cast<size_t>(k)] = {lo, hi};
			boundStrokes(strokeBounds.data() + static_cast<size_t>(k) * blocks, S,
				[pts](int i) { return pts[i].y; });
		}
	};
	parallelRanges(lines, threads, [&](int begin, int end) {
		if (!extended) buildRows(std::integral_constant<Mapping, Original> {}, begin, end);
		else if (surface.trace && surface.redirected()) buildRows(std::integral_constant<Mapping, Trace> {}, begin, end);
		else buildRows(std::integral_constant<Mapping, Wrap> {}, begin, end);
	});

	// Phase 2: deposit. Each thread owns a band of scan rows, so no two threads write one pixel.
	// Clear each band in-place before depositing, and when !rotate accumulate into `accumulated` right
	// while the band is hot in L2 cache (exact same float additions, no single-threaded 18 MB zero-fill).
	scanField.ensureSize(SW, SH);
	const int pad = spot.reach() + 1;
	const ScanProcessorPoint* points = scanProcessorPoints.data();
	const std::array<float, 2>* bounds = scanProcessorBounds.data();
	crt::EnergyField& field = scanField;
	if (testDepth) {
		// Fill the surface between strokes for the visibility test only. Each
		// band walks only the strips and short blocks that reach its rows.
		scanVisibility.resize(SW, SH);
		parallelRanges(SH, threads > 1 ? threads * 2 : 1, [&](int top, int bottom) {
			scanVisibility.clearRows(top, bottom);
			for (int k = 0; k < lines - (joinRays ? 0 : 1); ++k) {
				const int next = (k + 1) % lines;
				if (std::max(bounds[k][1], bounds[next][1]) < top ||
					std::min(bounds[k][0], bounds[next][0]) >= bottom) continue;
				const size_t a = static_cast<size_t>(k) * P, b = static_cast<size_t>(next) * P;
				for (int j = 0; j < blocks; ++j) {
					const auto& u = strokeBounds[static_cast<size_t>(k) * blocks + j];
					const auto& v = strokeBounds[static_cast<size_t>(next) * blocks + j];
					if (std::max(u[1], v[1]) < top || std::min(u[0], v[0]) >= bottom) continue;
					const int first = j * kStrokeBlock;
					scanVisibility.strip(points + a, points + b, scanDepth.data() + a, scanDepth.data() + b,
						k, first, std::min(S, first + kStrokeBlock), top, bottom);
				}
			}
		});
	}
	float* dstAcc = accumulated.data();
	const float* scanAcc = scanField.data();
	const size_t rowFloats = static_cast<size_t>(SW) * 3u;
	auto depositBand = [&](auto extTag, auto depthTag, int bandY0, int bandY1) {
		constexpr bool kExt = decltype(extTag)::value;
		constexpr bool kDepth = decltype(depthTag)::value;
		field.clearRows(bandY0, bandY1);
		const float y0 = static_cast<float>(bandY0);
		const float y1 = static_cast<float>(bandY1);
		const float fpad = static_cast<float>(pad);
		for (int k = 0; k < lines; ++k) {
			const float lo = bounds[k][0];
			const float hi = bounds[k][1];
			if (hi + fpad < y0 || lo - fpad >= y1) {
				continue;
			}
			const ScanProcessorPoint* pts = points + static_cast<size_t>(k) * static_cast<size_t>(P);
			for (int block = 0; block < blocks; ++block) {
				const auto& range = strokeBounds[static_cast<size_t>(k) * blocks + block];
				if (range[1] + fpad < y0 || range[0] - fpad >= y1) continue;
				const int first = block * kStrokeBlock;
				const int end = std::min(first + kStrokeBlock, S);
				for (int s = first; s < end; ++s) {
					const ScanProcessorPoint& a = pts[s];
					const ScanProcessorPoint& b = pts[s + 1];
					if (!a.sampled || !b.sampled) continue;
					const float e = 0.5f * (a.energy + b.energy);
					if (e <= 0.f) {
						continue;  // blanked: no energy
					}
					// A stroke that misses this band adds nothing to it; do not walk it once per band.
					if (std::max(a.y, b.y) + fpad < y0 || std::min(a.y, b.y) - fpad >= y1) {
						continue;
					}
					const float rgb[3] = {0.5f * (a.r + b.r), 0.5f * (a.g + b.g), 0.5f * (a.b + b.b)};
					if constexpr (kExt) {
						const size_t index = static_cast<size_t>(k) * P + s;
						const float z0 = scanDepth[index], z1 = scanDepth[index + 1];
						if (z0 == scan_surface::clipped || z1 == scan_surface::clipped) continue;
						if constexpr (kDepth) {
							// Test long, steep strokes in pieces, sharing their energy.
							const float dx = b.x - a.x, dy = b.y - a.y;
							const int steps = std::clamp(static_cast<int>(std::ceil(std::max(std::abs(dx), std::abs(dy)) * 0.75f)), 1, 64);
							for (int i = 0; i < steps; ++i) {
								const float t = (i + 0.5f) / steps;
								const bool behind = scanVisibility.occluded(a.x + dx * t, a.y + dy * t,
									z0 + (z1 - z0) * t, k, lines, joinRays);
								if (behind && surface.visibility == scan_surface::Hidden) continue;
								const float amount = behind ? clamp01(surface.transmission) : 1.f;
								const float u = static_cast<float>(i) / steps;
								const float v = static_cast<float>(i + 1) / steps;
								crt::depositPath(field, spot, a.x + dx * u, a.y + dy * u, a.x + dx * v, a.y + dy * v,
									rgb, gain * e * amount / steps, bandY0, bandY1);
							}
							continue;
						}
					}
					crt::depositPath(field, spot, a.x, a.y, b.x, b.y, rgb, gain * e, bandY0, bandY1);
				}
			}
		}
		if (!rotate) {
			const size_t begin = static_cast<size_t>(bandY0) * rowFloats;
			const size_t end = static_cast<size_t>(bandY1) * rowFloats;
			for (size_t i = begin; i < end; ++i) {
				dstAcc[i] += scanAcc[i];
			}
		}
	};
	parallelRanges(SH, threads > 1 ? threads * 4 : 1, [&](int bandY0, int bandY1) {
		if (!extended) depositBand(std::false_type{}, std::false_type{}, bandY0, bandY1);
		else if (!testDepth) depositBand(std::true_type{}, std::false_type{}, bandY0, bandY1);
		else depositBand(std::true_type{}, std::true_type{}, bandY0, bandY1);
	});

	// Add the rotated scan into the node’s energy. Legacy rotate transposes, DCU rotates clockwise.
	if (rotate) {
		// Bands of output rows. Inside a band the columns are the outer loop: a scan row is then read as one short
		// run (the band's rows are neighbours in it) instead of one float triple from each of `width` scan rows.
		render_pool::parallelSpan(static_cast<size_t>(height), 16u, [&](size_t rowBegin, size_t rowEnd) {
			for (int X = 0; X < width; ++X) {
				for (size_t Y = rowBegin; Y < rowEnd; ++Y) {
					const size_t d = (Y * static_cast<size_t>(width) + static_cast<size_t>(X)) * 3u;
					const int scanRow = quarterTurn ? width - 1 - X : X;
					const size_t s = (static_cast<size_t>(scanRow) * static_cast<size_t>(SW) + Y) * 3u;
					dstAcc[d + 0] += scanAcc[s + 0];
					dstAcc[d + 1] += scanAcc[s + 1];
					dstAcc[d + 2] += scanAcc[s + 2];
				}
			}
		});
	}

	beam_response::finish(bs.energy, accumulated, params.beam, pitch, retention,
		haveSignal ? scanProcessorSignal.audioSeconds : -1.0, bs.lastExposure);
	bs.hasBeam = true;
	glow.compute(bs.energy, std::clamp(params.glow, 0.f, 2.f));
	toneMapOutput(bs.energy, kScanProcessorToneK, out, width, height);
}

void VideoGraphRenderer::renderLineFieldFrame(const Frame& source, Frame& out, int width, int height, const LineFieldParams& params) {
	const size_t byteCount = static_cast<size_t>(width) * static_cast<size_t>(height) * 4u;
	const float mix = clamp01(params.mix);
	if (mix == 0.f) {
		out.copyFrom(source);
		return;
	}
	// Full precision: a float source is read as floats and the lines are drawn into a float picture (the line colours
	// are not cut to bytes, and the blends are not rounded). A byte source with the setting on is read the same way.
	const bool useFloat = passFloat || source.isFloat();
	if (useFloat) {
		out.beginF32(byteCount);
		std::fill(out.f.begin(), out.f.end(), 0.f);
		for (size_t i = 3; i < out.f.size(); i += 4u) {
			out.f[i] = 255.f;
		}
	}
	else {
		prepare(out, width, height);

		std::fill(out.begin(), out.end(), 0);
		for (size_t i = 3; i < out.size(); i += 4u) {
			out[i] = 255;
		}
	}
	const float* sf = useFloat ? floatInput(source).f.data() : nullptr;
	// The same luma as lumaAt (clamped, Rec. 709), from either plane.
	auto lumaOf = [&](int x, int y) -> float {
		if (!sf) return lumaAt(source, width, height, x, y);
		if (x < 0 || y < 0 || x >= width || y >= height) return 0.f;
		const size_t index = (static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x)) * 4u;
		return clamp01(sf[index + 0] / 255.f * 0.2126f + sf[index + 1] / 255.f * 0.7152f + sf[index + 2] / 255.f * 0.0722f);
	};
	auto sv = [&](size_t i) -> float { return sf ? sf[i] : static_cast<float>(source[i]); };

	const float depth = clamp01(params.depth) * 1.25f;
	const float xTilt = std::clamp(params.xTilt, -1.f, 1.f) * 0.95f;
	const float yTilt = std::clamp(params.yTilt, -1.f, 1.f) * 0.95f;
	const float zSpin = std::clamp(params.zSpin, -1.f, 1.f) * 3.14159265358979323846f;
	const float perspective = clamp01(params.perspective) * 1.85f;
	const float density = clamp01(params.lineDensity);
	const float gain = std::clamp(params.gain, 0.f, 2.f);
	const int lineCount = std::clamp(static_cast<int>(8.f + density * 56.f), 4, std::max(4, height));
	const int sampleStep = std::max(1, width / 128);
	const int thickness = density > 0.65f ? 1 : 2;
	// Continuous radius in pixels. Its reference size is a 240-line raster,
	// so the stroke covers a similar fraction of the picture at larger sizes.
	const float radius = (1.65f - 0.95f * density) * static_cast<float>(height) / 240.f;
	auto stroke = [&](float x0, float y0, float x1, float y1, float r, float g, float b) {
		if (!params.scaledStrokes) {
			drawLine(out, width, height, x0, y0, x1, y1, r, g, b, 1.f, thickness);
			return;
		}

		const float dx = x1 - x0;
		const float dy = y1 - y0;
		const float lengthSquared = dx * dx + dy * dy;
		const float reach = radius + 0.5f;
		const int top = std::max(0, static_cast<int>(std::ceil(std::min(y0, y1) - reach)));
		const int bottom = std::min(height - 1, static_cast<int>(std::floor(std::max(y0, y1) + reach)));
		for (int y = top; y <= bottom; ++y) {
			const float py = static_cast<float>(y) - y0;
			// Only the portion of the segment within reach of this row can
			// contribute. Restrict the scan so steep edges do not fill a box.
			const float xa = dy != 0.f ? x0 + dx * clamp01((py - reach) / dy) : x0;
			const float xb = dy != 0.f ? x0 + dx * clamp01((py + reach) / dy) : x1;
			const int left = std::max(0, static_cast<int>(std::ceil(std::min(xa, xb) - reach)));
			const int right = std::min(width - 1, static_cast<int>(std::floor(std::max(xa, xb) + reach)));
			for (int x = left; x <= right; ++x) {
				const float px = static_cast<float>(x) - x0;
				const float t = lengthSquared > 0.f ? clamp01((px * dx + py * dy) / lengthSquared) : 0.f;
				const float nearX = px - dx * t;
				const float nearY = py - dy * t;
				const float alpha = clamp01(reach - std::sqrt(nearX * nearX + nearY * nearY));
				plotLinePixel(out, width, height, x, y, r, g, b, alpha);
			}
		}
	};

	const float sx = std::sin(xTilt);
	const float cx = std::cos(xTilt);
	const float sy = std::sin(yTilt);
	const float cy = std::cos(yTilt);
	const float sz = std::sin(zSpin);
	const float cz = std::cos(zSpin);
	const float imageScale = 0.78f;

	for (int line = 0; line < lineCount; ++line) {
		const float yNorm = lineCount > 1 ? static_cast<float>(line) / static_cast<float>(lineCount - 1) : 0.f;
		const int srcY = std::clamp(static_cast<int>(std::round(yNorm * static_cast<float>(height - 1))), 0, height - 1);
		bool hasPrevious = false;
		float previousX = 0.f;
		float previousY = 0.f;
		float previousR = 0.f;
		float previousG = 0.f;
		float previousB = 0.f;

		for (int srcX = 0; ; srcX = std::min(srcX + sampleStep, width - 1)) {
			const size_t srcIndex = (static_cast<size_t>(srcY) * static_cast<size_t>(width) + static_cast<size_t>(srcX)) * 4u;
			const float luma = lumaOf(srcX, srcY);
			const float heightLuma = params.invert ? 1.f - luma : luma;
			const float shadeLuma = params.invertHeightOnly ? luma : heightLuma;

			float px = width > 1 ? (static_cast<float>(srcX) / static_cast<float>(width - 1)) * 2.f - 1.f : 0.f;
			float py = yNorm * 2.f - 1.f;
			float pz = (heightLuma - 0.5f) * depth;

			const float y1 = py * cx - pz * sx;
			const float z1 = py * sx + pz * cx;
			const float x2 = px * cy + z1 * sy;
			const float z2 = -px * sy + z1 * cy;
			float x3;
			float y3;
			if (params.rigidZRotation) {
				const float pixelX = x2 * static_cast<float>(width - 1);
				const float pixelY = y1 * static_cast<float>(height - 1);
				x3 = pixelX * cz - pixelY * sz;
				y3 = pixelX * sz + pixelY * cz;
			}
			else {
				x3 = x2 * cz - y1 * sz;
				y3 = x2 * sz + y1 * cz;
			}
			const float z3 = z2;
			const float persp = 1.f / std::max(0.18f, 1.f + perspective * (z3 + 0.65f));
			const float screenX = params.rigidZRotation
				? (x3 * imageScale * persp + static_cast<float>(width - 1)) * 0.5f
				: (x3 * imageScale * persp * 0.5f + 0.5f) * static_cast<float>(width - 1);
			const float screenY = params.rigidZRotation
				? (y3 * imageScale * persp + static_cast<float>(height - 1)) * 0.5f
				: (y3 * imageScale * persp * 0.5f + 0.5f) * static_cast<float>(height - 1);

			const float shade = clamp01((0.25f + shadeLuma * 0.95f) * gain);
			// A byte picture's line colour is cut to a byte as it always was; a float picture's is not.
			auto lineColour = [&](size_t i) {
				const float v = std::clamp((sv(i) * 0.40f + 255.f * 0.60f) * shade, 0.f, 255.f);
				return sf ? v : static_cast<float>(static_cast<unsigned char>(v));
			};
			const float r = lineColour(srcIndex + 0);
			const float g = lineColour(srcIndex + 1);
			const float b = lineColour(srcIndex + 2);

			if (hasPrevious) {
				stroke(previousX, previousY, screenX, screenY, previousR, previousG, previousB);
			}
			if (srcX == width - 1) {
				// The segment uses the preceding sample's colour. Give the last sample
				// its own deposit, also covering a one-column picture with no segment.
				stroke(screenX, screenY, screenX, screenY, r, g, b);
				break;
			}
			hasPrevious = true;
			previousX = screenX;
			previousY = screenY;
			previousR = r;
			previousG = g;
			previousB = b;
		}
	}

	if (mix < 1.f && sf) {
		for (size_t i = 0; i < byteCount; i += 4u) {
			for (size_t ch = 0; ch < 3u; ++ch) {
				out.f[i + ch] = std::clamp(sf[i + ch] * (1.f - mix) + out.f[i + ch] * mix, 0.f, 255.f);
			}
			out.f[i + 3] = 255.f;
		}
	}
	else if (mix < 1.f) {
		for (size_t i = 0; i < byteCount; i += 4u) {
			out[i + 0] = static_cast<unsigned char>(std::clamp(source[i + 0] * (1.f - mix) + out[i + 0] * mix, 0.f, 255.f));
			out[i + 1] = static_cast<unsigned char>(std::clamp(source[i + 1] * (1.f - mix) + out[i + 1] * mix, 0.f, 255.f));
			out[i + 2] = static_cast<unsigned char>(std::clamp(source[i + 2] * (1.f - mix) + out[i + 2] * mix, 0.f, 255.f));
			out[i + 3] = 255;
		}
	}
}

void VideoGraphRenderer::drawLine(Frame& dst, int width, int height, float x0, float y0, float x1, float y1, float r, float g, float b, float alpha, int thickness) {
	const float dx = x1 - x0;
	const float dy = y1 - y0;
	const int steps = std::max(1, static_cast<int>(std::ceil(std::max(std::abs(dx), std::abs(dy)))));
	for (int step = 0; step <= steps; ++step) {
		const float t = static_cast<float>(step) / static_cast<float>(steps);
		const int px = static_cast<int>(std::round(x0 + dx * t));
		const int py = static_cast<int>(std::round(y0 + dy * t));
		for (int oy = -thickness + 1; oy < thickness; ++oy) {
			for (int ox = -thickness + 1; ox < thickness; ++ox) {
				const float falloff = 1.f - std::min(1.f, std::sqrt(static_cast<float>(ox * ox + oy * oy)) / static_cast<float>(std::max(1, thickness)));
				plotLinePixel(dst, width, height, px + ox, py + oy, r, g, b, alpha * std::max(0.28f, falloff));
			}
		}
	}
}

void VideoGraphRenderer::plotLinePixel(Frame& dst, int width, int height, int x, int y, float r, float g, float b, float alpha) {
	if (x < 0 || y < 0 || x >= width || y >= height || alpha <= 0.f) {
		return;
	}
	const float a = clamp01(alpha);
	const size_t index = (static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x)) * 4u;
	if (dst.isFloat()) {
		// A float picture takes the blend unrounded.
		dst.f[index + 0] = std::clamp(dst.f[index + 0] * (1.f - a) + r * a, 0.f, 255.f);
		dst.f[index + 1] = std::clamp(dst.f[index + 1] * (1.f - a) + g * a, 0.f, 255.f);
		dst.f[index + 2] = std::clamp(dst.f[index + 2] * (1.f - a) + b * a, 0.f, 255.f);
		dst.f[index + 3] = 255.f;
		return;
	}
	dst[index + 0] = static_cast<unsigned char>(std::clamp(dst[index + 0] * (1.f - a) + r * a, 0.f, 255.f));
	dst[index + 1] = static_cast<unsigned char>(std::clamp(dst[index + 1] * (1.f - a) + g * a, 0.f, 255.f));
	dst[index + 2] = static_cast<unsigned char>(std::clamp(dst[index + 2] * (1.f - a) + b * a, 0.f, 255.f));
	dst[index + 3] = 255;
}

float VideoGraphRenderer::clamp01(float value) {
	return std::clamp(value, 0.f, 1.f);
}

float VideoGraphRenderer::fract(float value) {
	return value - std::floor(value);
}

float VideoGraphRenderer::lumaAt(const std::vector<unsigned char>& frame, int width, int height, int x, int y) {
	if (frame.empty() || x < 0 || y < 0 || x >= width || y >= height) {
		return 0.f;
	}
	const size_t index = (static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x)) * 4u;
	const float r = frame[index + 0] / 255.f;
	const float g = frame[index + 1] / 255.f;
	const float b = frame[index + 2] / 255.f;
	return clamp01(r * 0.2126f + g * 0.7152f + b * 0.0722f);
}

void VideoGraphRenderer::hsvToRgb(float h, float s, float v, unsigned char& r, unsigned char& g, unsigned char& b) {
	float rf = 0.f, gf = 0.f, bf = 0.f;
	hsvToRgb255(h, s, v, rf, gf, bf);
	r = static_cast<unsigned char>(rf);
	g = static_cast<unsigned char>(gf);
	b = static_cast<unsigned char>(bf);
}

// The colour in 0..255 units, clamped, not yet a byte. hsvToRgb() truncates this, as it always did.
void VideoGraphRenderer::hsvToRgb255(float h, float s, float v, float& r, float& g, float& b) {
	h = fract(h);
	s = clamp01(s);
	v = clamp01(v);
	const float c = v * s;
	const float hp = h * 6.f;
	const float x = c * (1.f - std::abs(std::fmod(hp, 2.f) - 1.f));
	float rf = 0.f;
	float gf = 0.f;
	float bf = 0.f;
	if (hp < 1.f) {
		rf = c;
		gf = x;
	}
	else if (hp < 2.f) {
		rf = x;
		gf = c;
	}
	else if (hp < 3.f) {
		gf = c;
		bf = x;
	}
	else if (hp < 4.f) {
		gf = x;
		bf = c;
	}
	else if (hp < 5.f) {
		rf = x;
		bf = c;
	}
	else {
		rf = c;
		bf = x;
	}
	const float m = v - c;
	r = std::clamp((rf + m) * 255.f, 0.f, 255.f);
	g = std::clamp((gf + m) * 255.f, 0.f, 255.f);
	b = std::clamp((bf + m) * 255.f, 0.f, 255.f);
}

void VideoGraphRenderer::rgbToHsv(float r, float g, float b, float& h, float& s, float& v) {
	r = clamp01(r); g = clamp01(g); b = clamp01(b);
	const float maxc = std::max(r, std::max(g, b));
	const float minc = std::min(r, std::min(g, b));
	const float delta = maxc - minc;
	v = maxc;
	s = maxc <= 0.f ? 0.f : delta / maxc;
	if (delta <= 0.000001f) h = 0.f;
	else if (maxc == r) h = fract((g - b) / delta / 6.f);
	else if (maxc == g) h = ((b - r) / delta + 2.f) / 6.f;
	else h = ((r - g) / delta + 4.f) / 6.f;
}

// Bilinear lookup of all four RGBA channels at once. Positions are in source pixels; the four
// neighbours are read once and blended, so a DeflectionYoke pixel costs one lookup, not three.
// Positions outside the frame return black.
void VideoGraphRenderer::sampleBilinear(const std::vector<unsigned char>& frame, int width, int height, float x, float y, unsigned char* out) {
	if (frame.empty() || x < 0.f || y < 0.f || x > static_cast<float>(width - 1) || y > static_cast<float>(height - 1)) {
		out[0] = out[1] = out[2] = out[3] = 0;
		return;
	}

	const int x0 = std::clamp(static_cast<int>(std::floor(x)), 0, width - 1);
	const int y0 = std::clamp(static_cast<int>(std::floor(y)), 0, height - 1);
	const int x1 = std::clamp(x0 + 1, 0, width - 1);
	const int y1 = std::clamp(y0 + 1, 0, height - 1);
	const float tx = x - static_cast<float>(x0);
	const float ty = y - static_cast<float>(y0);
	const float w00 = (1.f - tx) * (1.f - ty);
	const float w10 = tx * (1.f - ty);
	const float w01 = (1.f - tx) * ty;
	const float w11 = tx * ty;

	const size_t row0 = static_cast<size_t>(y0) * static_cast<size_t>(width);
	const size_t row1 = static_cast<size_t>(y1) * static_cast<size_t>(width);
	const size_t i00 = (row0 + static_cast<size_t>(x0)) * 4u;
	const size_t i10 = (row0 + static_cast<size_t>(x1)) * 4u;
	const size_t i01 = (row1 + static_cast<size_t>(x0)) * 4u;
	const size_t i11 = (row1 + static_cast<size_t>(x1)) * 4u;

	for (size_t c = 0; c < 4u; ++c) {
		const float v = frame[i00 + c] * w00 + frame[i10 + c] * w10 + frame[i01 + c] * w01 + frame[i11 + c] * w11;
		out[c] = static_cast<unsigned char>(std::clamp(v + 0.5f, 0.f, 255.f));
	}
}

// sampleBilinear on a float picture: the same four neighbours and weights, but the result is not rounded or clamped
// to a byte. Outside the frame it returns black.
void VideoGraphRenderer::sampleBilinearF(const std::vector<float>& frame, int width, int height, float x, float y, float* out) {
	if (frame.empty() || x < 0.f || y < 0.f || x > static_cast<float>(width - 1) || y > static_cast<float>(height - 1)) {
		out[0] = out[1] = out[2] = out[3] = 0.f;
		return;
	}
	const int x0 = std::clamp(static_cast<int>(std::floor(x)), 0, width - 1);
	const int y0 = std::clamp(static_cast<int>(std::floor(y)), 0, height - 1);
	const int x1 = std::clamp(x0 + 1, 0, width - 1);
	const int y1 = std::clamp(y0 + 1, 0, height - 1);
	const float tx = x - static_cast<float>(x0);
	const float ty = y - static_cast<float>(y0);
	const float w00 = (1.f - tx) * (1.f - ty);
	const float w10 = tx * (1.f - ty);
	const float w01 = (1.f - tx) * ty;
	const float w11 = tx * ty;
	const size_t row0 = static_cast<size_t>(y0) * static_cast<size_t>(width);
	const size_t row1 = static_cast<size_t>(y1) * static_cast<size_t>(width);
	const size_t i00 = (row0 + static_cast<size_t>(x0)) * 4u;
	const size_t i10 = (row0 + static_cast<size_t>(x1)) * 4u;
	const size_t i01 = (row1 + static_cast<size_t>(x0)) * 4u;
	const size_t i11 = (row1 + static_cast<size_t>(x1)) * 4u;
	for (size_t c = 0; c < 4u; ++c) {
		out[c] = frame[i00 + c] * w00 + frame[i10 + c] * w10 + frame[i01 + c] * w01 + frame[i11 + c] * w11;
	}
}

namespace {
// Inline 4-channel bilinear readers for coordinates already guaranteed in [0, width-1] x [0, height-1]
// (after inverseMapSource). Exact same 4-channel arithmetic as sampleBilinear / sampleBilinearF so arm64 NEON
// uses the identical 4-wide FMA tree while eliminating empty/bounds/floor overhead.
inline void sampleBilinearRgb(const unsigned char* __restrict__ frame, int width, int height, float x, float y, unsigned char* out) {
	const int x0 = static_cast<int>(x);
	const int y0 = static_cast<int>(y);
	const int x1 = std::min(x0 + 1, width - 1);
	const int y1 = std::min(y0 + 1, height - 1);
	const float tx = x - static_cast<float>(x0);
	const float ty = y - static_cast<float>(y0);
	const float w00 = (1.f - tx) * (1.f - ty);
	const float w10 = tx * (1.f - ty);
	const float w01 = (1.f - tx) * ty;
	const float w11 = tx * ty;
	const size_t row0 = static_cast<size_t>(y0) * static_cast<size_t>(width);
	const size_t row1 = static_cast<size_t>(y1) * static_cast<size_t>(width);
	const unsigned char* p00 = frame + (row0 + static_cast<size_t>(x0)) * 4u;
	const unsigned char* p10 = frame + (row0 + static_cast<size_t>(x1)) * 4u;
	const unsigned char* p01 = frame + (row1 + static_cast<size_t>(x0)) * 4u;
	const unsigned char* p11 = frame + (row1 + static_cast<size_t>(x1)) * 4u;
	for (size_t c = 0; c < 4u; ++c) {
		const float v = p00[c] * w00 + p10[c] * w10 + p01[c] * w01 + p11[c] * w11;
		out[c] = static_cast<unsigned char>(std::clamp(v + 0.5f, 0.f, 255.f));
	}
}

inline void sampleBilinearRgbF(const float* __restrict__ frame, int width, int height, float x, float y, float* out) {
	const int x0 = static_cast<int>(x);
	const int y0 = static_cast<int>(y);
	const int x1 = std::min(x0 + 1, width - 1);
	const int y1 = std::min(y0 + 1, height - 1);
	const float tx = x - static_cast<float>(x0);
	const float ty = y - static_cast<float>(y0);
	const float w00 = (1.f - tx) * (1.f - ty);
	const float w10 = tx * (1.f - ty);
	const float w01 = (1.f - tx) * ty;
	const float w11 = tx * ty;
	const size_t row0 = static_cast<size_t>(y0) * static_cast<size_t>(width);
	const size_t row1 = static_cast<size_t>(y1) * static_cast<size_t>(width);
	const float* p00 = frame + (row0 + static_cast<size_t>(x0)) * 4u;
	const float* p10 = frame + (row0 + static_cast<size_t>(x1)) * 4u;
	const float* p01 = frame + (row1 + static_cast<size_t>(x0)) * 4u;
	const float* p11 = frame + (row1 + static_cast<size_t>(x1)) * 4u;
	for (size_t c = 0; c < 4u; ++c) {
		out[c] = p00[c] * w00 + p10[c] * w10 + p01[c] * w01 + p11[c] * w11;
	}
}

template <InverseMapEdge kEdge>
inline bool inverseMapSourceEdge(const InverseMap& m, int width, int height, float x, float y, float& sx, float& sy) {
	const float dx = x - m.offsetX - m.centreX;
	const float dy = y - m.offsetY - m.centreY;
	sx = (m.cosR * dx - m.sinR * dy) * m.invZoom + m.centreX;
	sy = (m.sinR * dx + m.cosR * dy) * m.invZoom + m.centreY;
	if constexpr (kEdge == InverseMapEdge::Black) {
		return sx >= 0.f && sy >= 0.f && sx <= width - 1 && sy <= height - 1;
	}
	else if constexpr (kEdge == InverseMapEdge::Wrap) {
		sx -= std::floor(sx / width) * width;
		sy -= std::floor(sy / height) * height;
	}
	else if constexpr (kEdge == InverseMapEdge::Mirror) {
		if (width <= 1) sx = 0.f;
		else {
			const float period = 2.f * static_cast<float>(width - 1);
			sx -= std::floor(sx / period) * period;
			if (sx > static_cast<float>(width - 1)) sx = period - sx;
		}
		if (height <= 1) sy = 0.f;
		else {
			const float period = 2.f * static_cast<float>(height - 1);
			sy -= std::floor(sy / period) * period;
			if (sy > static_cast<float>(height - 1)) sy = period - sy;
		}
	}
	else {
		sx = std::clamp(sx, 0.f, static_cast<float>(width - 1));
		sy = std::clamp(sy, 0.f, static_cast<float>(height - 1));
	}
	return true;
}
}  // namespace

// The Colorizer's gradient, one colour for each of the 256 luma values. The Video Mixer's GRADIENT colouring calls
// this too, so the two cannot drift apart. Each stop has a hue, a level and its own saturation; the Colorizer gives
// every stop the same saturation, so its table is what it always was.
void VideoGraphRenderer::gradientTable(const float hueIn[4], const float levelIn[4], const float satIn[4], int bandsIn, float offsetIn, GradientTable& table) {
	GradientTableF exact;
	gradientTableF(hueIn, levelIn, satIn, bandsIn, offsetIn, exact);
	for (int n = 0; n < 256; ++n) {
		for (int c = 0; c < 3; ++c) table[n][c] = static_cast<unsigned char>(exact[n][c]);
	}
}

void VideoGraphRenderer::gradientTableF(const float hueIn[4], const float levelIn[4], const float satIn[4], int bandsIn, float offsetIn, GradientTableF& table) {
	// Hue interpolation and HSV conversion happen once per luma value, not per pixel.
	float hue[4], level[4], sat[4], delta[3];
	for (int i = 0; i < 4; ++i) {
		hue[i] = fract(hueIn[i]);
		level[i] = clamp01(levelIn[i]);
		sat[i] = clamp01(satIn[i]);
	}
	for (int i = 0; i < 3; ++i) delta[i] = fract(hue[i + 1] - hue[i] + 0.5f) - 0.5f;
	const int bands = std::clamp(bandsIn, 0, 8);
	const float offset = fract(offsetIn);
	for (int n = 0; n < 256; ++n) {
		// Luma runs from 0 to 1 inclusive. Only what the offset pushes past 1 wraps back to the bottom;
		// fract() would also send an exact 1 (grey 255 at offset 0) to 0, so white took black's colour.
		float l = n / 255.f + offset;
		if (l > 1.f) l -= 1.f;
		// The top band holds l = 1 too: floor(1 x bands) is bands, one past the last band.
		if (bands >= 2) l = (std::min(std::floor(l * bands), static_cast<float>(bands - 1)) + 0.5f) / bands;
		const int i = std::min(2, static_cast<int>(l * 3.f));
		const float t = l * 3.f - i;
		hsvToRgb255(fract(hue[i] + delta[i] * t), sat[i] + (sat[i + 1] - sat[i]) * t, level[i] + (level[i + 1] - level[i]) * t,
			table[n][0], table[n][1], table[n][2]);
	}
}

void VideoGraphRenderer::renderLayeredColorizerFrame(const Frame* const sources[4], Frame& out, int width, int height, const LayeredColorizerParams& params) {
	using Layer = ColorizerLayerParams;
	struct Picture {
		const float* floats = nullptr;
		const unsigned char* bytes = nullptr;
		float tint[3] {};
	};
	Picture pictures[4];
	for (int i = 0; i < 4; ++i) {
		if (!sources[i]) continue;
		auto& picture = pictures[i];
		if (sources[i]->isFloat()) picture.floats = sources[i]->f.data();
		else picture.bytes = sources[i]->data();
		const auto& controls = params.layers[i].values;
		const float grey = controls[Layer::Red] * 0.2126f + controls[Layer::Green] * 0.7152f + controls[Layer::Blue] * 0.0722f;
		for (int c = 0; c < 3; ++c) picture.tint[c] = grey + (controls[c] - grey) * controls[Layer::Saturation];
	}
	SignalWindow levelCV;
	signalRingReadField(params.levelSignalSlot, levelCV, vclock::kDefaultLines);
	const double visibleSeconds = static_cast<double>(vclock::kDefaultLines) / vclock::kLineRateHz;
	const auto count = static_cast<size_t>(width) * height;
	beginOutput(out, count * 4);
	withDest<StoreRule::RoundHalfUp>(out, [&](auto dst) {
		render_pool::parallelSpan(static_cast<size_t>(height), 8u, [&](size_t rowBegin, size_t rowEnd) {
			for (size_t y = rowBegin; y < rowEnd; ++y) {
				for (int x = 0; x < width; ++x) {
					const size_t pixel = y * width + x;
					const size_t j = pixel * 4;
					float brightest = -1.f;
					float rgb[3] {};
					const float t = visibleSeconds * (pixel + 0.5) / count;
					for (int i = 0; i < 4; ++i) {
						const auto& picture = pictures[i];
						if (!picture.floats && !picture.bytes) continue;
						const float r = picture.floats ? picture.floats[j] : picture.bytes[j];
						const float g = picture.floats ? picture.floats[j + 1] : picture.bytes[j + 1];
						const float b = picture.floats ? picture.floats[j + 2] : picture.bytes[j + 2];
						const float luma = (r * 0.2126f + g * 0.7152f + b * 0.0722f) / 255.f;
						const auto& controls = params.layers[i].values;
						if (luma < controls[Layer::Clip]) continue;
						const float mod = levelCV.valid() ? levelCV.valueAtScanTime(i, t) : 0.f;
						const float gain = std::clamp(controls[Layer::Level] + mod, 0.f, 2.f);
						const float intensity = std::max(0.f, controls[Layer::Pedestal] + gain * luma);
						const float red = clamp01(picture.tint[0] * intensity);
						const float green = clamp01(picture.tint[1] * intensity);
						const float blue = clamp01(picture.tint[2] * intensity);
						const float score = red * 0.2126f + green * 0.7152f + blue * 0.0722f;
						if (score <= brightest) continue;
						brightest = score;
						rgb[0] = red;
						rgb[1] = green;
						rgb[2] = blue;
					}
					for (int c = 0; c < 3; ++c) {
						const float corrected = (rgb[c] - 0.5f) * params.contrast + 0.5f + params.brightness;
						dst.put(j + c, clamp01(corrected) * 255.f);
					}
					dst.put(j + 3, 255.f);
				}
			}
		});
	});
}

void VideoGraphRenderer::renderColorizerFrame(const Frame& source, Frame& out, int width, int height, const ColorizerParams& params) {
	const size_t byteCount = static_cast<size_t>(width) * static_cast<size_t>(height) * 4u;
	beginOutput(out, byteCount);
	GradientTableF table;
	const float saturation = clamp01(params.saturation);
	const float sat[4] = {saturation, saturation, saturation, saturation};
	gradientTableF(params.hue, params.level, sat, params.bands, params.offset, table);
	// A float picture is coloured by the gradient at the exact luma (the two nearest entries blended) so the output
	// has no steps; with BANDS the gradient is steps by design and stays a lookup of the nearest entry.
	const bool smooth = params.bands < 2;
	const float offset = fract(params.offset);
	int seamLo = -1;
	if (smooth && offset > 0.f) {
		for (int n = 1; n < 256; ++n) {
			if (n / 255.f + offset <= 1.f) continue;
			seamLo = n - 1;
			break;
		}
	}
	withSource(source, [&](auto src) {
		withDest<StoreRule::Truncate>(out, [&](auto dst) {
			constexpr bool toFloat = std::is_same<decltype(dst), FloatDest>::value;
			// Rows are independent, so bands of rows go to the pool; every pixel is computed exactly as before.
			render_pool::parallelSpan(static_cast<size_t>(height), 8u, [&](size_t rowBegin, size_t rowEnd) {
				for (int y = static_cast<int>(rowBegin); y < static_cast<int>(rowEnd); ++y) {
					for (int x = 0; x < width; ++x) {
						const size_t i = (static_cast<size_t>(y) * width + x) * 4u;
						const float lumaValue = src[i] * 0.2126f + src[i + 1] * 0.7152f + src[i + 2] * 0.0722f;
						if (toFloat && smooth) {
							const float l = std::clamp(lumaValue, 0.f, 255.f);
							const int lo = std::min(static_cast<int>(l), 255);
							const int hi = std::min(lo + 1, 255);
							const float t = l - static_cast<float>(lo);
							if (lo == seamLo && t > 0.f) {
								// Evaluate the gradient on the sample's own side of the seam.
								float position = l / 255.f + offset;
								if (position > 1.f) position -= 1.f;
								const int stop = std::min(2, static_cast<int>(position * 3.f));
								const float t = position * 3.f - stop;
								const float hue = fract(params.hue[stop]);
								const float delta = fract(fract(params.hue[stop + 1]) - hue + 0.5f) - 0.5f;
								const float loLevel = clamp01(params.level[stop]);
								const float hiLevel = clamp01(params.level[stop + 1]);
								float r, g, b;
								hsvToRgb255(fract(hue + delta * t), saturation, loLevel + (hiLevel - loLevel) * t, r, g, b);
								dst.put(i, r);
								dst.put(i + 1, g);
								dst.put(i + 2, b);
							}
							else {
								dst.put(i, table[lo][0] + (table[hi][0] - table[lo][0]) * t);
								dst.put(i + 1, table[lo][1] + (table[hi][1] - table[lo][1]) * t);
								dst.put(i + 2, table[lo][2] + (table[hi][2] - table[lo][2]) * t);
							}
						}
						else {
							const int luma = std::clamp(static_cast<int>(std::lround(lumaValue)), 0, 255);
							dst.put(i, table[luma][0]);
							dst.put(i + 1, table[luma][1]);
							dst.put(i + 2, table[luma][2]);
						}
						dst.put(i + 3, src[i + 3]);
					}
				}
			});
		});
	});
}

// With the fade option on, a stored level below this (in 0..255 units, so 1/1024 of one grey level) is stored as 0.
// It is a thousand times finer than the 8-bit step, so no picture can show it (the 8-bit output rounds anything
// under half a level to 0), and about thirty orders of magnitude above the smallest normal float, so a decaying
// trail ends at exact zero long before it could become a denormal.
constexpr float kFeedbackFadeSnapLevel = 1.f / 1024.f;

// Reads Feedback's newest stored picture into feedbackPrev, in the plane the pass needs. Full precision stores
// float-only entries (no byte plane); a byte pass that meets one rounds it half up, and a float pass that meets a byte
// entry widens it. With the setting off no entry is ever float-only, so the byte pass is unchanged.
bool VideoGraphRenderer::readFeedbackHistory(int slotId) {
	feedbackPrev = frameRingReadShared(slotId, 0);
	return feedbackPrev != nullptr;
}

// The stored picture as this node's output (another renderer already stored this tick's picture).
void VideoGraphRenderer::feedbackHistoryAsOutput(Frame& out, int width, int height) {
	if (passFloat) {
		const std::vector<float>* srcF = !feedbackPrev->rgbaF.empty() ? &feedbackPrev->rgbaF : nullptr;
		if (!srcF) {
			feedbackPrevF.resize(feedbackPrev->rgba.size());
			bytesToFloat(feedbackPrev->rgba.data(), feedbackPrevF.data(), feedbackPrev->rgba.size());
			srcF = &feedbackPrevF;
		}
		out.beginF32(static_cast<size_t>(width) * static_cast<size_t>(height) * 4u);
		if (feedbackPrev->width == width && feedbackPrev->height == height) shared_frame_pool::copyVector(*srcF, out.f);
		else resampleIntoF(*srcF, feedbackPrev->width, feedbackPrev->height, out.f, width, height);
		return;
	}
	const std::vector<unsigned char>* srcU = !feedbackPrev->rgba.empty() ? &feedbackPrev->rgba : nullptr;
	if (!srcU) {
		feedbackPrevBytes.resize(feedbackPrev->rgbaF.size());
		floatToBytes(feedbackPrev->rgbaF.data(), feedbackPrevBytes.data(), feedbackPrev->rgbaF.size());
		srcU = &feedbackPrevBytes;
	}
	if (feedbackPrev->width == width && feedbackPrev->height == height) {
		out.beginU8(srcU->size());
		shared_frame_pool::copyVector(*srcU, static_cast<std::vector<unsigned char>&>(out));
	}
	else {
		resampleInto(*srcU, feedbackPrev->width, feedbackPrev->height, out, width, height);
	}
}

// Feedback. With the plugin setting "Full precision between modules" on, the node reads a float source, mixes in
// float, writes a float picture and keeps a float-only history (as if "Fade trails fully to black" were on, but with
// no byte plane); that setting overrides the module option for the pass. With the plugin setting off, the module
// option means what it always did.
void VideoGraphRenderer::renderFeedbackFrame(const Frame& input, Frame& out, int width, int height, const FeedbackParams& p) {
	frameRingClear(p.ringSlotId, p.clearCounter);
	const Frame& src = passFloat ? floatInput(input) : input;
	if (frameRingIsStored(p.ringSlotId, p.frameCounter)) {
		if (!readFeedbackHistory(p.ringSlotId)) {
			out.copyFrom(src);
			return;
		}
		feedbackHistoryAsOutput(out, width, height);
		return;
	}
	const bool fade = p.fadeToBlack != 0 || passFloat;
	if (!fade) {
		// The float planes belong to the fade option; give their memory back when it is off.
		if (!feedbackPrevF.empty()) std::vector<float>().swap(feedbackPrevF);
		if (!feedbackResampledF.empty()) std::vector<float>().swap(feedbackResampledF);
		if (!feedbackOutF.empty()) std::vector<float>().swap(feedbackOutF);
	}
	if (!readFeedbackHistory(p.ringSlotId)) {
		out.copyFrom(src);
		if (passFloat) {
			frameRingPushFloatOnly(p.ringSlotId, p.frameCounter, out.f, width, height);
		}
		else if (fade) {
			feedbackOutF.resize(out.size());
			bytesToFloat(out.data(), feedbackOutF.data(), out.size());
			frameRingPushFloatSwap(p.ringSlotId, p.frameCounter, out, feedbackOutF, width, height);
		}
		else frameRingPush(p.ringSlotId, p.frameCounter, out, width, height);
		return;
	}
	const std::vector<unsigned char>* prev = nullptr;
	const std::vector<float>* prevF = nullptr;
	const bool sameSize = feedbackPrev->width == width && feedbackPrev->height == height;
	if (fade) {
		// The history is the float plane. A frame stored without one (the option was just switched on, or another
		// writer stored it) is read as its 8-bit picture.
		if (!feedbackPrev->rgbaF.empty() && (passFloat || feedbackPrev->rgbaF.size() == feedbackPrev->rgba.size() || feedbackPrev->rgba.empty())) {
			prevF = &feedbackPrev->rgbaF;
		}
		else {
			feedbackPrevF.resize(feedbackPrev->rgba.size());
			bytesToFloat(feedbackPrev->rgba.data(), feedbackPrevF.data(), feedbackPrev->rgba.size());
			prevF = &feedbackPrevF;
		}
		if (!sameSize) {
			resampleIntoF(*prevF, feedbackPrev->width, feedbackPrev->height, feedbackResampledF, width, height);
			prevF = &feedbackResampledF;
		}
		if (!passFloat) feedbackOutF.resize(static_cast<size_t>(width) * static_cast<size_t>(height) * 4u);
	}
	else {
		if (!feedbackPrev->rgba.empty()) {
			prev = &feedbackPrev->rgba;
		}
		else {
			feedbackPrevBytes.resize(feedbackPrev->rgbaF.size());
			floatToBytes(feedbackPrev->rgbaF.data(), feedbackPrevBytes.data(), feedbackPrev->rgbaF.size());
			prev = &feedbackPrevBytes;
		}
		if (!sameSize) {
			resampleInto(*prev, feedbackPrev->width, feedbackPrev->height, feedbackResampled, width, height);
			prev = &feedbackResampled;
		}
	}
	InverseMap map = makeInverseMap(width, height, p.zoom, p.rotate, p.offsetX, p.offsetY,
		static_cast<InverseMapEdge>(p.edge));
	// At exact cardinal turns, residual sine/cosine error can put boundary pixels outside BLACK.
	if (std::abs(p.rotate) == 0.5f) {
		map.cosR = -1.f;
		map.sinR = 0.f;
	}
	else if (std::abs(p.rotate) == 0.25f) {
		map.cosR = 0.f;
		map.sinR = std::copysign(1.f, p.rotate);
	}
	const float c = std::cos(p.hue * 2.f * kPi);
	const float s = std::sin(p.hue * 2.f * kPi);
	// Luma-preserving hue rotation: neutral greys stay neutral through every pass.
	const float hue[3][3] = {
		{0.299f + 0.701f*c + 0.168f*s, 0.587f - 0.587f*c + 0.330f*s, 0.114f - 0.114f*c - 0.498f*s},
		{0.299f - 0.299f*c - 0.328f*s, 0.587f + 0.413f*c + 0.035f*s, 0.114f - 0.114f*c + 0.293f*s},
		{0.299f - 0.299f*c + 1.250f*s, 0.587f - 0.587f*c - 1.050f*s, 0.114f + 0.886f*c - 0.200f*s}
	};
	const float gain = std::clamp(p.gain, 0.f, 1.2f);
	const float blend = std::min(gain, 1.f);
	const float key = clamp01(p.key);
	if (passFloat) out.beginF32(static_cast<size_t>(width) * static_cast<size_t>(height) * 4u);
	else prepare(out, width, height);
	const float* srcF = passFloat ? src.f.data() : nullptr;
	const unsigned char* srcU = passFloat ? nullptr : src.data();
	float* outF = passFloat ? out.f.data() : nullptr;
	unsigned char* outU = passFloat ? nullptr : out.data();
	float* fbOutF = (!passFloat && fade) ? feedbackOutF.data() : nullptr;
	const float* prevFPtr = prevF ? prevF->data() : nullptr;
	const unsigned char* prevUPtr = prev ? prev->data() : nullptr;
	const bool doKey = key > 0.001f;
	const float keyLo = std::max(0.f, key - 0.1f);
	const bool mixMode = p.mode == 1;
	const bool identityHue = p.hue == 0.f;
	const InverseMapEdge edge = static_cast<InverseMapEdge>(std::clamp(p.edge, 0, 3));
	// Specialize the hot pixel loop on pass format, fade history, key, blend mode, hue and edge so inner loops are branch-free.
	auto runPixels = [&](auto fTag, auto fadeTag, auto edgeTag) {
		constexpr bool kF = decltype(fTag)::value;
		constexpr bool kFade = decltype(fadeTag)::value;
		constexpr InverseMapEdge kEdge = decltype(edgeTag)::value;
		render_pool::parallelSpan(static_cast<size_t>(height), 16u, [&](size_t begin, size_t end) {
			for (int y = static_cast<int>(begin); y < static_cast<int>(end); ++y) {
				const float fy = static_cast<float>(y);
				for (int x = 0; x < width; ++x) {
					float sx = 0.f, sy = 0.f;
					float px[4] = {0.f, 0.f, 0.f, 0.f};
					if (inverseMapSourceEdge<kEdge>(map, width, height, static_cast<float>(x), fy, sx, sy)) {
						if constexpr (kFade) {
							if constexpr (kEdge == InverseMapEdge::Wrap) {
								if (sx > width - 1 || sy > height - 1) {
									sx = wrapSeam(sx, width);
									sy = wrapSeam(sy, height);
									const int x0 = static_cast<int>(sx), y0 = static_cast<int>(sy);
									const int x1 = (x0 + 1) % width, y1 = (y0 + 1) % height;
									const float tx = sx - x0, ty = sy - y0;
									for (int ch = 0; ch < 4; ++ch) {
										const float a = prevFPtr[(static_cast<size_t>(y0)*width+x0)*4+ch] * (1.f-tx) + prevFPtr[(static_cast<size_t>(y0)*width+x1)*4+ch] * tx;
										const float b = prevFPtr[(static_cast<size_t>(y1)*width+x0)*4+ch] * (1.f-tx) + prevFPtr[(static_cast<size_t>(y1)*width+x1)*4+ch] * tx;
										px[ch] = std::clamp(a*(1.f-ty)+b*ty, 0.f, 255.f);
									}
								}
								else sampleBilinearRgbF(prevFPtr, width, height, sx, sy, px);
							}
							else sampleBilinearRgbF(prevFPtr, width, height, sx, sy, px);
						}
						else {
							unsigned char rgba[4] = {0, 0, 0, 0};
							if constexpr (kEdge == InverseMapEdge::Wrap) {
								if (sx > width - 1 || sy > height - 1) {
									sx = wrapSeam(sx, width);
									sy = wrapSeam(sy, height);
									const int x0 = static_cast<int>(sx), y0 = static_cast<int>(sy);
									const int x1 = (x0 + 1) % width, y1 = (y0 + 1) % height;
									const float tx = sx - x0, ty = sy - y0;
									for (int ch = 0; ch < 4; ++ch) {
										const float a = prevUPtr[(static_cast<size_t>(y0)*width+x0)*4+ch] * (1.f-tx) + prevUPtr[(static_cast<size_t>(y0)*width+x1)*4+ch] * tx;
										const float b = prevUPtr[(static_cast<size_t>(y1)*width+x0)*4+ch] * (1.f-tx) + prevUPtr[(static_cast<size_t>(y1)*width+x1)*4+ch] * tx;
										rgba[ch] = static_cast<unsigned char>(std::clamp(a*(1.f-ty)+b*ty+0.5f, 0.f, 255.f));
									}
								}
								else sampleBilinearRgb(prevUPtr, width, height, sx, sy, rgba);
							}
							else sampleBilinearRgb(prevUPtr, width, height, sx, sy, rgba);
							px[0] = rgba[0]; px[1] = rgba[1]; px[2] = rgba[2];
						}
					}
					float fb[3];
					if (identityHue) {
						fb[0] = clamp01(px[0] / 255.f);
						fb[1] = clamp01(px[1] / 255.f);
						fb[2] = clamp01(px[2] / 255.f);
					}
					else {
						for (int ch = 0; ch < 3; ++ch) {
							fb[ch] = clamp01((hue[ch][0]*px[0] + hue[ch][1]*px[1] + hue[ch][2]*px[2]) / 255.f);
						}
					}
					if (doKey) {
						const float luma = fb[0]*0.2126f + fb[1]*0.7152f + fb[2]*0.0722f;
						const float t = clamp01((luma - keyLo) / (key - keyLo));
						const float k = t*t*(3.f - 2.f*t);
						fb[0] *= k; fb[1] *= k; fb[2] *= k;
					}
					const size_t i = (static_cast<size_t>(y)*width+x)*4u;
					for (int ch = 0; ch < 3; ++ch) {
						const float input = (kF ? srcF[i+ch] : static_cast<float>(srcU[i+ch])) / 255.f;
						const float v = mixMode ? input*(1.f-blend) + fb[ch]*blend : input + gain*fb[ch];
						const float level = clamp01(v)*255.f;
						if constexpr (kF) {
							outF[i+ch] = level < kFeedbackFadeSnapLevel ? 0.f : level;
						}
						else {
							outU[i+ch] = static_cast<unsigned char>(level + 0.5f);
							if constexpr (kFade) fbOutF[i+ch] = level < kFeedbackFadeSnapLevel ? 0.f : level;
						}
					}
					if constexpr (kF) {
						outF[i+3] = 255.f;
					}
					else {
						outU[i+3] = 255;
						if constexpr (kFade) fbOutF[i+3] = 255.f;
					}
				}
			}
		});
	};
	auto dispatchEdge = [&](auto fTag, auto fadeTag) {
		switch (edge) {
		case InverseMapEdge::Black: runPixels(fTag, fadeTag, std::integral_constant<InverseMapEdge, InverseMapEdge::Black>{}); break;
		case InverseMapEdge::Wrap: runPixels(fTag, fadeTag, std::integral_constant<InverseMapEdge, InverseMapEdge::Wrap>{}); break;
		case InverseMapEdge::Mirror: runPixels(fTag, fadeTag, std::integral_constant<InverseMapEdge, InverseMapEdge::Mirror>{}); break;
		default: runPixels(fTag, fadeTag, std::integral_constant<InverseMapEdge, InverseMapEdge::Clamp>{}); break;
		}
	};
	if (passFloat) dispatchEdge(std::true_type{}, std::true_type{});
	else if (fade) dispatchEdge(std::false_type{}, std::true_type{});
	else dispatchEdge(std::false_type{}, std::false_type{});
	const bool stored = passFloat ? frameRingPushFloatOnly(p.ringSlotId, p.frameCounter, out.f, width, height)
		: fade ? frameRingPushFloatSwap(p.ringSlotId, p.frameCounter, out, feedbackOutF, width, height)
		: frameRingPush(p.ringSlotId, p.frameCounter, out, width, height);
	if (!stored && readFeedbackHistory(p.ringSlotId)) {
		// A concurrent renderer may have won the write while this pass was being computed.
		feedbackHistoryAsOutput(out, width, height);
	}
}

// Focus (VRU-24): CONVERGE, then FOCUS and SMEAR, then SHARP, then MIX (see focus_filter.hpp). A control at its
// zero costs nothing; with every control at zero, or MIX at 0, the output is the unchanged source.
void VideoGraphRenderer::renderFocusFrame(const Frame& src, Frame& out, int width, int height, const FocusParams& params) {
	namespace ff = focus_filter;
	const size_t pixels = static_cast<size_t>(width) * static_cast<size_t>(height);
	if (src.count() != pixels * 4u || width < 1 || height < 1) {
		out.copyFrom(src);
		return;
	}
	const float mix = clamp01(params.mix);
	const float focusPx = ff::focusRadius(params.focus, width);
	const float smearPx = ff::smearLength(params.smear, width);
	const float shiftPx = ff::convergeShift(params.converge, width);
	const float sharp = clamp01(params.sharp);
	const bool doFocus = focusPx >= 0.05f;
	const bool doSmear = smearPx >= 0.05f;
	const bool doSharp = sharp > 0.001f;
	const bool doConverge = std::fabs(shiftPx) >= 0.01f;
	if (mix <= 0.0005f || !(doFocus || doSmear || doSharp || doConverge)) {
		out.copyFrom(src);
		return;
	}
	// Full precision: the planes are float already, so the final cut to a byte is skipped and the picture is handed on
	// as floats. The input is read from whichever plane holds it.
	const bool floatOut = passFloat || src.isFloat();
	if (floatOut) out.beginF32(pixels * 4u);
	else prepare(out, width, height);

	// Scratch, sized only when the picture size changes. C is needed only for SHARP's blurred copy.
	const size_t planeCount = pixels;
	const int sets = doSharp ? 3 : 2;
	for (int s = 0; s < 3; ++s) {
		const size_t want = s < sets ? planeCount * 3u : 0u;
		if (focusPlanes[s].size() < want) {
			focusPlanes[s].resize(want);
		}
	}
	// The line pad is the largest window any pass here uses, plus its partial pixel.
	const float focusHalf = focusPx * 0.5f;  // two passes of this reach focusPx, the stated radius
	const ff::Window focusWin = ff::makeWindow(focusHalf, focusHalf);
	const float smearHalf = smearPx * 0.5f;  // two passes, so the tail is about the stated length
	const ff::Window smearWin = ff::makeWindow(smearHalf * ff::kSmearBehindShare, smearHalf * (1.f - ff::kSmearBehindShare));
	const float sharpHalf = std::max(1.f, ff::kSharpRadiusFraction * static_cast<float>(width)) * 0.5f;
	const ff::Window sharpWin = ff::makeWindow(sharpHalf, sharpHalf);
	int maxPad = 1;
	if (doFocus) maxPad = std::max(maxPad, ff::reach(focusWin));
	if (doSmear) maxPad = std::max(maxPad, ff::reach(smearWin));
	if (doSharp) maxPad = std::max(maxPad, ff::reach(sharpWin));
	// Each horizontal job runs 4 rows simultaneously in two padded AoSoA buffers (bufA4, bufB4), keeping
	// working memory in L1 cache and vectorizing the running sums 4-wide across rows with identical float ops.
	const int jobs = std::min(render_pool::threadBudget() * 2, std::max(1, height / 8));
	const size_t buf4Stride = static_cast<size_t>(width + 2 * maxPad) * 4u;
	const size_t jobStride = 2u * buf4Stride;
	focusRows.resize(static_cast<size_t>(jobs) * jobStride);
	focusColumn.resize(3u * width);
	float* A = focusPlanes[0].data();
	float* B = focusPlanes[1].data();
	float* C = doSharp ? focusPlanes[2].data() : nullptr;
	// A vertical job owns a disjoint 64-column strip for both passes. It always starts at the top,
	// keeping the running sums bit-identical regardless of the number of workers, and stays hot in L1/L2.
	auto vertical = [&](float* plane, const ff::Window& win) {
		constexpr int stripWidth = 64;
		const int strips = (width + stripWidth - 1) / stripWidth;
		render_pool::parallelChunks(3 * strips, [&](int part) {
			const int c = part / strips;
			const int begin = (part % strips) * stripWidth;
			const int end = std::min(width, begin + stripWidth);
			float* data = plane + c * planeCount;
			float* tmp = B + c * planeCount;
			float* column = focusColumn.data() + c * width;
			ff::boxColumnRange(data, tmp, width, height, win, column, begin, end);
			ff::boxColumnRange(tmp, data, width, height, win, column, begin, end);
		});
	};

	// 1. 4 rows at a time, while the rows are still in L1 cache: load a channel (red slid right and blue slid left for
	// CONVERGE, linear between pixels), then FOCUS's sideways passes and SMEAR (sideways only), each two passes so
	// the kernel is a triangle.
	withSource(src, [&](auto rd) {
		render_pool::parallelChunks(jobs, [&](int job) {
			const int yBegin = job * height / jobs;
			const int yEnd = (job + 1) * height / jobs;
			if (!doFocus && !doSmear) {
				for (int y = yBegin; y < yEnd; ++y) {
					const size_t rowBase = static_cast<size_t>(y) * width * 4u;
					const size_t dstBase = static_cast<size_t>(y) * width;
					if (!doConverge) {
						float* __restrict__ a0 = A + dstBase;
						float* __restrict__ a1 = A + planeCount + dstBase;
						float* __restrict__ a2 = A + 2 * planeCount + dstBase;
						for (int x = 0; x < width; ++x) {
							a0[x] = rd[rowBase + static_cast<size_t>(x) * 4u + 0u];
							a1[x] = rd[rowBase + static_cast<size_t>(x) * 4u + 1u];
							a2[x] = rd[rowBase + static_cast<size_t>(x) * 4u + 2u];
						}
					}
					else {
						for (int c = 0; c < 3; ++c) {
							float* __restrict__ ac = A + c * planeCount + dstBase;
							if (c != 1) {
								const float shift = c == 0 ? -shiftPx : shiftPx;
								for (int x = 0; x < width; ++x) {
									const float at = std::clamp(static_cast<float>(x) + shift, 0.f, static_cast<float>(width - 1));
									const int i0 = static_cast<int>(at);
									const int i1 = std::min(i0 + 1, width - 1);
									const float f = at - static_cast<float>(i0);
									ac[x] = rd[rowBase + i0 * 4 + c] * (1.f - f) + rd[rowBase + i1 * 4 + c] * f;
								}
							}
							else {
								for (int x = 0; x < width; ++x) {
									ac[x] = rd[rowBase + static_cast<size_t>(x) * 4u + 1u];
								}
							}
						}
					}
				}
				return;
			}
			float* bufA4 = focusRows.data() + static_cast<size_t>(job) * jobStride;
			float* bufB4 = bufA4 + buf4Stride;
			const int padF = doFocus ? ff::reach(focusWin) : 0;
			const int padS = doSmear ? ff::reach(smearWin) : 0;
			for (int y = yBegin; y < yEnd; y += 4) {
				const int rows = std::min(4, yEnd - y);
				const size_t rb[4] = {
					static_cast<size_t>(y) * width * 4u,
					static_cast<size_t>(std::min(y + 1, yEnd - 1)) * width * 4u,
					static_cast<size_t>(std::min(y + 2, yEnd - 1)) * width * 4u,
					static_cast<size_t>(std::min(y + 3, yEnd - 1)) * width * 4u
				};
				for (int c = 0; c < 3; ++c) {
					float* dstA = bufA4 + static_cast<size_t>(maxPad) * 4u;
					if (doConverge && c != 1) {
						const float shift = c == 0 ? -shiftPx : shiftPx;
						for (int x = 0; x < width; ++x) {
							const float at = std::clamp(static_cast<float>(x) + shift, 0.f, static_cast<float>(width - 1));
							const int i0 = static_cast<int>(at);
							const int i1 = std::min(i0 + 1, width - 1);
							const float f = at - static_cast<float>(i0);
							const float f1 = 1.f - f;
							float* d = dstA + static_cast<size_t>(x) * 4u;
							for (int r = 0; r < 4; ++r) {
								d[r] = rd[rb[r] + i0 * 4 + c] * f1 + rd[rb[r] + i1 * 4 + c] * f;
							}
						}
					}
					else {
						for (int x = 0; x < width; ++x) {
							const size_t off = static_cast<size_t>(x) * 4u + static_cast<size_t>(c);
							float* d = dstA + static_cast<size_t>(x) * 4u;
							d[0] = rd[rb[0] + off];
							d[1] = rd[rb[1] + off];
							d[2] = rd[rb[2] + off];
							d[3] = rd[rb[3] + off];
						}
					}
					if (doFocus) {
						ff::padRow4(bufA4 + static_cast<size_t>(maxPad - padF) * 4u, width, padF);
						ff::boxRow4(bufA4 + static_cast<size_t>(maxPad - padF) * 4u, bufB4 + static_cast<size_t>(maxPad - padF) * 4u, width, focusWin, padF);
						ff::padRow4(bufB4 + static_cast<size_t>(maxPad - padF) * 4u, width, padF);
						ff::boxRow4(bufB4 + static_cast<size_t>(maxPad - padF) * 4u, bufA4 + static_cast<size_t>(maxPad - padF) * 4u, width, focusWin, padF);
					}
					if (doSmear) {
						ff::padRow4(bufA4 + static_cast<size_t>(maxPad - padS) * 4u, width, padS);
						ff::boxRow4(bufA4 + static_cast<size_t>(maxPad - padS) * 4u, bufB4 + static_cast<size_t>(maxPad - padS) * 4u, width, smearWin, padS);
						ff::padRow4(bufB4 + static_cast<size_t>(maxPad - padS) * 4u, width, padS);
						ff::boxRow4(bufB4 + static_cast<size_t>(maxPad - padS) * 4u, bufA4 + static_cast<size_t>(maxPad - padS) * 4u, width, smearWin, padS);
					}
					float* outRows[4] = {
						A + c * planeCount + static_cast<size_t>(y) * width,
						A + c * planeCount + static_cast<size_t>(std::min(y + 1, yEnd - 1)) * width,
						A + c * planeCount + static_cast<size_t>(std::min(y + 2, yEnd - 1)) * width,
						A + c * planeCount + static_cast<size_t>(std::min(y + 3, yEnd - 1)) * width
					};
					if (rows == 4) {
						float* __restrict__ o0 = outRows[0];
						float* __restrict__ o1 = outRows[1];
						float* __restrict__ o2 = outRows[2];
						float* __restrict__ o3 = outRows[3];
						for (int x = 0; x < width; ++x) {
							const float* s = dstA + static_cast<size_t>(x) * 4u;
							o0[x] = s[0]; o1[x] = s[1]; o2[x] = s[2]; o3[x] = s[3];
						}
					}
					else {
						for (int x = 0; x < width; ++x) {
							const float* s = dstA + static_cast<size_t>(x) * 4u;
							for (int r = 0; r < rows; ++r) outRows[r][x] = s[r];
						}
					}
				}
			}
		});
	});

	// 2. FOCUS's up and down passes need whole planes.
	if (doFocus) vertical(A, focusWin);

	// 3. SHARP: unsharp mask. C is a small blur of the picture; the difference is added back.
	if (doSharp) {
		const int padSh = ff::reach(sharpWin);
		render_pool::parallelChunks(jobs, [&](int job) {
			const int yBegin = job * height / jobs;
			const int yEnd = (job + 1) * height / jobs;
			float* bufA4 = focusRows.data() + static_cast<size_t>(job) * jobStride;
			float* bufB4 = bufA4 + buf4Stride;
			float* dstA = bufA4 + static_cast<size_t>(maxPad) * 4u;
			for (int y = yBegin; y < yEnd; y += 4) {
				const int rows = std::min(4, yEnd - y);
				for (int c = 0; c < 3; ++c) {
					const float* in0 = A + c * planeCount + static_cast<size_t>(y) * width;
					const float* in1 = A + c * planeCount + static_cast<size_t>(std::min(y + 1, yEnd - 1)) * width;
					const float* in2 = A + c * planeCount + static_cast<size_t>(std::min(y + 2, yEnd - 1)) * width;
					const float* in3 = A + c * planeCount + static_cast<size_t>(std::min(y + 3, yEnd - 1)) * width;
					for (int x = 0; x < width; ++x) {
						float* d = dstA + static_cast<size_t>(x) * 4u;
						d[0] = in0[x]; d[1] = in1[x]; d[2] = in2[x]; d[3] = in3[x];
					}
					ff::padRow4(bufA4 + static_cast<size_t>(maxPad - padSh) * 4u, width, padSh);
					ff::boxRow4(bufA4 + static_cast<size_t>(maxPad - padSh) * 4u, bufB4 + static_cast<size_t>(maxPad - padSh) * 4u, width, sharpWin, padSh);
					ff::padRow4(bufB4 + static_cast<size_t>(maxPad - padSh) * 4u, width, padSh);
					ff::boxRow4(bufB4 + static_cast<size_t>(maxPad - padSh) * 4u, bufA4 + static_cast<size_t>(maxPad - padSh) * 4u, width, sharpWin, padSh);
					float* o0 = C + c * planeCount + static_cast<size_t>(y) * width;
					float* o1 = C + c * planeCount + static_cast<size_t>(std::min(y + 1, yEnd - 1)) * width;
					float* o2 = C + c * planeCount + static_cast<size_t>(std::min(y + 2, yEnd - 1)) * width;
					float* o3 = C + c * planeCount + static_cast<size_t>(std::min(y + 3, yEnd - 1)) * width;
					if (rows == 4) {
						for (int x = 0; x < width; ++x) {
							const float* s = dstA + static_cast<size_t>(x) * 4u;
							o0[x] = s[0]; o1[x] = s[1]; o2[x] = s[2]; o3[x] = s[3];
						}
					}
					else {
						float* o[4] = {o0, o1, o2, o3};
						for (int x = 0; x < width; ++x) {
							const float* s = dstA + static_cast<size_t>(x) * 4u;
							for (int r = 0; r < rows; ++r) o[r][x] = s[r];
						}
					}
				}
			}
		});
		vertical(C, sharpWin);
	}

	// 4. Pass the scalars by value so the SDK's fast maths uses the same grouping as
	// the former whole-picture loop, including when SHARP and full precision are on.
	// Single contiguous pass per row writes R, G, B, A together instead of 4 strided passes.
	const float amount = sharp * ff::kSharpMaxAmount;
	withSource(src, [&](auto in) {
		withDest<StoreRule::RoundHalfUp>(out, [&](auto dst) {
			render_pool::parallelSpan(height, 8u, [&](size_t begin, size_t end) {
				auto combine = [](int begin, int end, int width, size_t planeCount, const float* A, const float* C,
						bool doSharp, auto in, auto dst, float amount, float mix) {
					for (int y = begin; y < end; ++y) {
						const size_t base = static_cast<size_t>(y) * width;
						const size_t base4 = base * 4u;
						const float* a0 = A + base;
						const float* a1 = A + planeCount + base;
						const float* a2 = A + 2 * planeCount + base;
						if (doSharp) {
							const float* d0 = C + base;
							const float* d1 = C + planeCount + base;
							const float* d2 = C + 2 * planeCount + base;
							for (int x = 0; x < width; ++x) {
								const size_t p = base4 + static_cast<size_t>(x) * 4u;
								float v0 = a0[x]; v0 += amount * (v0 - d0[x]);
								float v1 = a1[x]; v1 += amount * (v1 - d1[x]);
								float v2 = a2[x]; v2 += amount * (v2 - d2[x]);
								const float dry0 = in[p + 0];
								const float dry1 = in[p + 1];
								const float dry2 = in[p + 2];
								dst.put(p + 0, dry0 + (v0 - dry0) * mix);
								dst.put(p + 1, dry1 + (v1 - dry1) * mix);
								dst.put(p + 2, dry2 + (v2 - dry2) * mix);
								dst.put(p + 3, 255.f);
							}
						}
						else {
							for (int x = 0; x < width; ++x) {
								const size_t p = base4 + static_cast<size_t>(x) * 4u;
								const float dry0 = in[p + 0];
								const float dry1 = in[p + 1];
								const float dry2 = in[p + 2];
								dst.put(p + 0, dry0 + (a0[x] - dry0) * mix);
								dst.put(p + 1, dry1 + (a1[x] - dry1) * mix);
								dst.put(p + 2, dry2 + (a2[x] - dry2) * mix);
								dst.put(p + 3, 255.f);
							}
						}
					}
				};
				combine(begin, end, width, planeCount, A, C, doSharp, in, dst, amount, mix);
			});
		});
	});
}

void VideoGraphRenderer::renderRotatorFrame(const Frame& input, Frame& out, int width, int height, const RotatorParams& p) {
	const int folds = std::clamp(p.folds, 1, 12);
	const bool identity = std::abs(p.angle) < 1e-7f && std::abs(p.zoom - 1.f) < 1e-7f && p.offsetX == 0.f
		&& p.offsetY == 0.f && folds == 1;
	if (identity || !input.hasPixels()) {
		out.copyFrom(input);
		return;
	}
	// Full precision: sample the float picture and write floats, nothing rounded between passes. A byte source is
	// widened first in a separate buffer.
	const bool useFloat = passFloat || input.isFloat();
	const Frame& src = useFloat ? floatInput(input) : input;
	static constexpr InverseMapEdge kEdges[4] = {InverseMapEdge::Black, InverseMapEdge::Clamp, InverseMapEdge::Wrap, InverseMapEdge::Mirror};
	const InverseMapEdge edge = kEdges[std::clamp(p.edge, 0, 3)];
	InverseMap map = makeInverseMap(width, height, std::clamp(p.zoom, 0.05f, 20.f), p.angle, p.offsetX, p.offsetY, edge);
	// A right angle is exact: cos and sin of a quarter turn come out as 4e-8, not 0, and that is enough to blur a
	// 90 degree turn by a hair. Snap them.
	const float quarters = p.angle * 4.f;
	if (std::abs(quarters - std::round(quarters)) < 1e-5f) {
		const int q = ((static_cast<int>(std::lround(quarters)) % 4) + 4) % 4;
		static constexpr float kCos[4] = {1.f, 0.f, -1.f, 0.f};
		static constexpr float kSin[4] = {0.f, 1.f, 0.f, -1.f};
		map.cosR = kCos[q];
		map.sinR = kSin[q];
	}
	// The map turns and zooms about its centre, so moving the centre moves the pivot. The picture's offset is
	// applied afterwards, so the pivot rides along with it.
	map.centreX += p.pivotX * width;
	map.centreY += p.pivotY * height;
	const float foldX = map.centreX + map.offsetX;
	const float foldY = map.centreY + map.offsetY;
	const float wedge = 2.f * kPi / static_cast<float>(folds);
	// Folds run in screen space before zoom and rotation. With a steady fold centre the
	// same screen coordinates can be reused even while ANGLE and ZOOM move.
	auto foldPoint = [&](float x, float y) -> std::array<float, 2> {
		const float dx = x - foldX, dy = y - foldY;
		const float r = std::sqrt(dx * dx + dy * dy);
		float a = std::atan2(dy, dx);
		a -= std::floor(a / wedge) * wedge;
		if (a > wedge * 0.5f) a = wedge - a;
		return {foldX + r * std::cos(a), foldY + r * std::sin(a)};
	};
	const std::array<float, 2>* cachedPoints = nullptr;
	if (folds > 1) {
		const bool same = foldMap.width == width && foldMap.height == height && foldMap.folds == folds
			&& foldMap.centerX == foldX && foldMap.centerY == foldY;
		if (!same) {
			foldMap.width = width;
			foldMap.height = height;
			foldMap.folds = folds;
			foldMap.centerX = foldX;
			foldMap.centerY = foldY;
			foldMap.ready = false;
		}
		else {
			if (!foldMap.ready) {
				foldMap.points.resize(static_cast<size_t>(width) * height);
				render_pool::parallelSpan(static_cast<size_t>(height), 8u, [&](size_t first, size_t last) {
					for (size_t y = first; y < last; ++y) {
						for (int x = 0; x < width; ++x) {
							foldMap.points[y * width + x] = foldPoint(static_cast<float>(x), static_cast<float>(y));
						}
					}
				});
				foldMap.ready = true;
			}
			cachedPoints = foldMap.points.data();
		}
	}
	const bool doFolds = folds > 1;
	if (useFloat) out.beginF32(static_cast<size_t>(width) * static_cast<size_t>(height) * 4u);
	else prepare(out, width, height);
	const float* srcFPtr = useFloat ? src.f.data() : nullptr;
	const unsigned char* srcUPtr = useFloat ? nullptr : src.data();
	float* dstFPtr = useFloat ? out.f.data() : nullptr;
	unsigned char* dstUPtr = useFloat ? nullptr : out.data();
	auto runRotator = [&](auto fTag, auto foldTag, auto edgeTag) {
		constexpr bool kF = decltype(fTag)::value;
		constexpr bool kFolds = decltype(foldTag)::value;
		constexpr InverseMapEdge kEdge = decltype(edgeTag)::value;
		render_pool::parallelSpan(static_cast<size_t>(height), 16u, [&](size_t begin, size_t end) {
			for (int y = static_cast<int>(begin); y < static_cast<int>(end); ++y) {
				const float fy = static_cast<float>(y);
				for (int x = 0; x < width; ++x) {
					float px = static_cast<float>(x), py = fy;
					if constexpr (kFolds) {
						const auto point = cachedPoints ? cachedPoints[static_cast<size_t>(y) * width + x] : foldPoint(px, py);
						px = point[0];
						py = point[1];
					}
					float sx = 0.f, sy = 0.f;
					const size_t i = (static_cast<size_t>(y) * width + x) * 4u;
					if constexpr (kF) {
						float rgba[4] = {0.f, 0.f, 0.f, 255.f};
						if (inverseMapSourceEdge<kEdge>(map, width, height, px, py, sx, sy)) {
							if constexpr (kEdge == InverseMapEdge::Wrap) {
								if (sx > width - 1 || sy > height - 1) {
									sx = wrapSeam(sx, width);
									sy = wrapSeam(sy, height);
									const int x0 = static_cast<int>(sx), y0 = static_cast<int>(sy);
									const int x1 = (x0 + 1) % width, y1 = (y0 + 1) % height;
									const float tx = sx - x0, ty = sy - y0;
									for (int ch = 0; ch < 4; ++ch) {
										const float a = srcFPtr[(static_cast<size_t>(y0) * width + x0) * 4 + ch] * (1.f - tx) + srcFPtr[(static_cast<size_t>(y0) * width + x1) * 4 + ch] * tx;
										const float b = srcFPtr[(static_cast<size_t>(y1) * width + x0) * 4 + ch] * (1.f - tx) + srcFPtr[(static_cast<size_t>(y1) * width + x1) * 4 + ch] * tx;
										rgba[ch] = std::clamp(a * (1.f - ty) + b * ty, 0.f, 255.f);
									}
								}
								else sampleBilinearRgbF(srcFPtr, width, height, sx, sy, rgba);
							}
							else sampleBilinearRgbF(srcFPtr, width, height, sx, sy, rgba);
						}
						dstFPtr[i] = rgba[0]; dstFPtr[i + 1] = rgba[1]; dstFPtr[i + 2] = rgba[2];
						dstFPtr[i + 3] = 255.f;
					}
					else {
						unsigned char rgba[4] = {0, 0, 0, 255};
						if (inverseMapSourceEdge<kEdge>(map, width, height, px, py, sx, sy)) {
							if constexpr (kEdge == InverseMapEdge::Wrap) {
								if (sx > width - 1 || sy > height - 1) {
									sx = wrapSeam(sx, width);
									sy = wrapSeam(sy, height);
									const int x0 = static_cast<int>(sx), y0 = static_cast<int>(sy);
									const int x1 = (x0 + 1) % width, y1 = (y0 + 1) % height;
									const float tx = sx - x0, ty = sy - y0;
									for (int ch = 0; ch < 4; ++ch) {
										const float a = srcUPtr[(static_cast<size_t>(y0) * width + x0) * 4 + ch] * (1.f - tx) + srcUPtr[(static_cast<size_t>(y0) * width + x1) * 4 + ch] * tx;
										const float b = srcUPtr[(static_cast<size_t>(y1) * width + x0) * 4 + ch] * (1.f - tx) + srcUPtr[(static_cast<size_t>(y1) * width + x1) * 4 + ch] * tx;
										rgba[ch] = static_cast<unsigned char>(std::clamp(a * (1.f - ty) + b * ty + 0.5f, 0.f, 255.f));
									}
								}
								else sampleBilinearRgb(srcUPtr, width, height, sx, sy, rgba);
							}
							else sampleBilinearRgb(srcUPtr, width, height, sx, sy, rgba);
						}
						dstUPtr[i] = rgba[0]; dstUPtr[i + 1] = rgba[1]; dstUPtr[i + 2] = rgba[2];
						dstUPtr[i + 3] = 255;
					}
				}
			}
		});
	};
	auto dispatchEdge = [&](auto fTag, auto foldTag) {
		switch (edge) {
		case InverseMapEdge::Black: runRotator(fTag, foldTag, std::integral_constant<InverseMapEdge, InverseMapEdge::Black>{}); break;
		case InverseMapEdge::Wrap: runRotator(fTag, foldTag, std::integral_constant<InverseMapEdge, InverseMapEdge::Wrap>{}); break;
		case InverseMapEdge::Mirror: runRotator(fTag, foldTag, std::integral_constant<InverseMapEdge, InverseMapEdge::Mirror>{}); break;
		default: runRotator(fTag, foldTag, std::integral_constant<InverseMapEdge, InverseMapEdge::Clamp>{}); break;
		}
	};
	if (useFloat) {
		if (doFolds) dispatchEdge(std::true_type{}, std::true_type{});
		else dispatchEdge(std::true_type{}, std::false_type{});
	}
	else {
		if (doFolds) dispatchEdge(std::false_type{}, std::true_type{});
		else dispatchEdge(std::false_type{}, std::false_type{});
	}
}

VideoGraphRenderer::Status VideoGraphRenderer::renderVideoMixerNode(const VideoMixerParams& p, int width, int height, int depth, Frame& out) {
	const size_t byteCount = static_cast<size_t>(width) * static_cast<size_t>(height) * 4u;
	const bool all = p.mode == 3;
	const int airIndex = std::clamp(p.onAir, 0, 3);
	const int nextIndex = std::clamp(p.next, 0, 3);
	const float fader = clamp01(p.fader);
	// Roles 0–3 hold either the ALL pictures or live, next and pattern. Read MATTE
	// before KEY so an independent matte can supply a flat key without reading KEY.
	constexpr int matte = 4;
	constexpr int key = 5;
	int bus[6] = {};
	if (all) {
		for (int i = 0; i < 4; ++i) {
			if (p.level[i] > 0.f) bus[i] = p.inputBus[i];
		}
	}
	else {
		if (fader < 1.f) bus[0] = p.inputBus[airIndex];
		if (fader > 0.f) bus[1] = p.inputBus[nextIndex];
		if (p.mode == 2 && fader > 0.f && fader < 1.f) bus[2] = p.patternBus;
	}
	if (p.keyOn) {
		bus[matte] = p.matteBus;
		bus[key] = p.keyBus;
	}
	const Frame* frame[6] = {};
	for (int role = 0; role < 6; ++role) {
		if (bus[role] <= 0 || (role == key && p.keyFill == 1 && frame[matte])) {
			continue;
		}
		const int* previous = std::find(bus, bus + role, bus[role]);
		if (previous != bus + role) {
			frame[role] = frame[previous - bus];
			continue;
		}
		const Frame* slot = nullptr;
		const Status status = renderNode(bus[role], width, height, depth + 1, slot);
		if (status == Status::Cycle || status == Status::Contended) {
			return status;
		}
		if (status == Status::Ok && slot->count() == byteCount) {
			frame[role] = slot;
		}
	}
	renderVideoMixerFrame(all ? nullptr : frame[0], all ? nullptr : frame[1], all ? nullptr : frame[2],
		frame[key], frame[matte], out, width, height, p, all ? frame : nullptr);
	return Status::Ok;
}

void VideoGraphRenderer::renderVideoMixerFrame(const Frame* onAir, const Frame* next, const Frame* pattern, const Frame* key, const Frame* matte, Frame& out, int width, int height, const VideoMixerParams& p, const Frame* const* pictures) {
	// Per pixel, in this order: colour each of the two pictures, mix them, lay the key over the mix, fade to black.
	// See docs/architecture.md, "Video Mixer", for the maths of each stage.
	beginOutput(out, static_cast<size_t>(width) * static_cast<size_t>(height) * 4u);
	const int airIndex = std::clamp(p.onAir, 0, 3);
	const int nextIndex = std::clamp(p.next, 0, 3);
	const float fader = clamp01(p.fader);
	const int mode = std::clamp(p.mode, 0, 2);
	const float soft = std::clamp(p.soft, 0.001f, 1.f);
	const float black = clamp01(p.black);
	const float sat = clamp01(p.sat);
	const bool toFloat = out.isFloat();
	auto hueColor = [&](float hue, float saturation) {
		std::array<float, 3> rgb;
		if (toFloat) {
			hsvToRgb255(hue, saturation, 1.f, rgb[0], rgb[1], rgb[2]);
		}
		else {
			unsigned char r, g, b;
			hsvToRgb(hue, saturation, 1.f, r, g, b);
			rgb = {static_cast<float>(r), static_cast<float>(g), static_cast<float>(b)};
		}
		for (float& channel : rgb) channel /= 255.f;
		return rgb;
	};
	const auto flat = hueColor(p.keyHue, 0.9f);

	// Colour is one multiply for each coloured picture: its brightness times a tint, the hue pulled toward white
	// as SAT falls. Black stays black, white becomes the full tint, and at SAT 0 the tint is white (plain grey).
	struct Tint {
		bool on = false;
		bool gradient = false;
		float r = 1.f, g = 1.f, b = 1.f;
		GradientTable table;
		GradientTableF tableF;
	};
	auto tintOf = [&](int index) {
		Tint tint;
		if (p.gradientOn[index]) {
			// Black, the input's hue, the hue one SPAN further round, then white. Levels follow luma, so at SAT 0
			// the picture is its plain grey; SAT scales the three coloured stops and white keeps none.
			const float hue = p.hue[index];
			const float step = std::clamp(p.span, 0.f, 0.5f);
			const float hues[4] = {hue, hue, hue + step, hue + 2.f * step};
			const float levels[4] = {0.f, 1.f / 3.f, 2.f / 3.f, 1.f};
			const float sats[4] = {sat, sat, sat, 0.f};
			gradientTableF(hues, levels, sats, 0, 0.f, tint.tableF);
			for (int n = 0; n < 256; ++n) {
				for (int c = 0; c < 3; ++c) tint.table[n][c] = static_cast<unsigned char>(tint.tableF[n][c]);
			}
			tint.on = true;
			tint.gradient = true;
			return tint;
		}
		if (!p.colorOn[index]) {
			return tint;
		}
		const auto hue = hueColor(p.hue[index], 1.f);
		tint.on = true;
		tint.r = 1.f + (hue[0] - 1.f) * sat;
		tint.g = 1.f + (hue[1] - 1.f) * sat;
		tint.b = 1.f + (hue[2] - 1.f) * sat;
		return tint;
	};
	const Tint airTint = tintOf(airIndex);
	const Tint nextTint = tintOf(nextIndex);

	// ALL (mode 3): every picture that is patched and has a LEVEL above 0 is coloured as above, scaled by its LEVEL,
	// and added to the others. The sum is clamped at white, or divided by the number of patched pictures when
	// AVERAGE is set. The key and black then work as in the other modes; FADER does not reach this.
	if (p.mode == 3) {
		const Tint tints[4] = {tintOf(0), tintOf(1), tintOf(2), tintOf(3)};
		int connected = 0;
		for (int i = 0; i < 4; ++i) {
			connected += p.inputBus[i] > 0 ? 1 : 0;
		}
		const float scale = (p.average && connected > 0) ? 1.f / static_cast<float>(connected) : 1.f;
		const Frame* matteSource = matte != nullptr ? matte : key;
		const bool flatFill = p.keyFill == 1;
		const bool keyActive = p.keyOn && matteSource != nullptr && (flatFill || key != nullptr);
		const float keyThresh = clamp01(p.keyThresh);
		const float keySoft = std::clamp(p.keySoft, 0.001f, 1.f);

		bool has[4] = {false, false, false, false};
		MixedSource in[4] = {MixedSource{nullptr, nullptr}, MixedSource{nullptr, nullptr}, MixedSource{nullptr, nullptr}, MixedSource{nullptr, nullptr}};
		for (int i = 0; i < 4; ++i) {
			has[i] = pictures != nullptr && pictures[i] != nullptr && p.level[i] > 0.f;
			if (has[i]) {
				in[i] = mixedSourceOf(*pictures[i]);
			}
		}
		const MixedSource keyR = key != nullptr ? mixedSourceOf(*key) : MixedSource{nullptr, nullptr};
		const MixedSource matteR = matteSource != nullptr ? mixedSourceOf(*matteSource) : MixedSource{nullptr, nullptr};
		auto grey = [](const MixedSource& r, size_t j) {
			return (r[j + 0] * 0.2126f + r[j + 1] * 0.7152f + r[j + 2] * 0.0722f) * (1.f / 255.f);
		};
		// The same reading as the other modes: a gradient at the exact grey on a float picture, from its table on a byte one.
		auto load = [&](const MixedSource& r, size_t j, const Tint& tint, float* rgb) {
			if (tint.gradient) {
				if (toFloat) {
					const float l = std::clamp(grey(r, j) * 255.f, 0.f, 255.f);
					const int lo = std::min(static_cast<int>(l), 255);
					const int hi = std::min(lo + 1, 255);
					const float t = l - static_cast<float>(lo);
					rgb[0] = (tint.tableF[lo][0] + (tint.tableF[hi][0] - tint.tableF[lo][0]) * t) * (1.f / 255.f);
					rgb[1] = (tint.tableF[lo][1] + (tint.tableF[hi][1] - tint.tableF[lo][1]) * t) * (1.f / 255.f);
					rgb[2] = (tint.tableF[lo][2] + (tint.tableF[hi][2] - tint.tableF[lo][2]) * t) * (1.f / 255.f);
				}
				else {
					const int luma = std::clamp(static_cast<int>(std::lround(grey(r, j) * 255.f)), 0, 255);
					rgb[0] = tint.table[luma][0] * (1.f / 255.f);
					rgb[1] = tint.table[luma][1] * (1.f / 255.f);
					rgb[2] = tint.table[luma][2] * (1.f / 255.f);
				}
			}
			else if (tint.on) {
				const float l = grey(r, j);
				rgb[0] = l * tint.r;
				rgb[1] = l * tint.g;
				rgb[2] = l * tint.b;
			}
			else {
				rgb[0] = r[j + 0] * (1.f / 255.f);
				rgb[1] = r[j + 1] * (1.f / 255.f);
				rgb[2] = r[j + 2] * (1.f / 255.f);
			}
		};

		withDest<StoreRule::RoundHalfUp>(out, [&](auto dst) {
			const int threads = render_pool::threadBudget();
			parallelRanges(height, threads, [&](int begin, int end) {
				for (int y = begin; y < end; ++y) {
					for (int x = 0; x < width; ++x) {
						const size_t i = (static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x)) * 4u;
						float v[3] = {0.f, 0.f, 0.f};
						for (int k = 0; k < 4; ++k) {
							if (!has[k]) {
								continue;
							}
							float rgb[3];
							load(in[k], i, tints[k], rgb);
							for (int c = 0; c < 3; ++c) {
								v[c] += rgb[c] * p.level[k];
							}
						}
						for (int c = 0; c < 3; ++c) {
							v[c] = clamp01(v[c] * scale);
						}
						if (keyActive) {
							float m = clamp01((grey(matteR, i) - keyThresh + keySoft * 0.5f) / keySoft);
							if (p.keyInvert) {
								m = 1.f - m;
							}
							for (int c = 0; c < 3; ++c) {
								const float fill = flatFill ? flat[c] : keyR[i + static_cast<size_t>(c)] * (1.f / 255.f);
								v[c] = v[c] * (1.f - m) + fill * m;
							}
						}
						if (black > 0.f) {
							for (int c = 0; c < 3; ++c) {
								v[c] *= 1.f - black;
							}
						}
						for (int c = 0; c < 3; ++c) {
							dst.putBiased(i + static_cast<size_t>(c), v[c] * 255.f + 0.5f);
						}
						dst.put(i + 3u, 255.f);
					}
				}
			});
		});
		return;
	}

	// Transition. A wipe's threshold runs from just above white (nothing has arrived) to just below black (all
	// of it has), with SOFT as the width of the edge in grey levels.
	const float addAir = std::min(1.f, 2.f * (1.f - fader));
	const float addNext = std::min(1.f, 2.f * fader);
	const float edge = (1.f + soft * 0.5f) + (-soft * 0.5f - (1.f + soft * 0.5f)) * fader;
	const float invSoft = 1.f / soft;

	// Key. The matte comes from MATTE when something is patched there, else from the KEY picture itself. A
	// layer with no matte source, or a picture fill with no KEY picture, does nothing.
	const Frame* matteSource = matte != nullptr ? matte : key;
	const bool flatFill = p.keyFill == 1;
	const bool keyActive = p.keyOn && matteSource != nullptr && (flatFill || key != nullptr);
	const float keyThresh = clamp01(p.keyThresh);
	const float keySoft = std::clamp(p.keySoft, 0.001f, 1.f);

	const bool showAir = onAir != nullptr && fader < 1.f;
	const bool showNext = next != nullptr && fader > 0.f;
	const bool havePattern = pattern != nullptr;
	const bool haveNext = next != nullptr;

	// One reader per input, one function for the whole loop. When every picture is bytes the readers are plain
	// pointers (the loop it always was); otherwise each read checks its picture's format.
	auto run = [&](auto airR, auto nextR, auto patternR, auto keyR, auto matteR) {
		withDest<StoreRule::RoundHalfUp>(out, [&](auto dst) {
			constexpr bool toFloat = std::is_same<decltype(dst), FloatDest>::value;
			auto grey = [](const auto& r, size_t j) {
				return (r[j + 0] * 0.2126f + r[j + 1] * 0.7152f + r[j + 2] * 0.0722f) * (1.f / 255.f);
			};
			auto load = [&](const auto& r, size_t j, const Tint& tint, float* rgb) {
				if (tint.gradient) {
					if (toFloat) {
						// The gradient at the exact grey, the two nearest entries blended, so there are no steps.
						const float l = std::clamp(grey(r, j) * 255.f, 0.f, 255.f);
						const int lo = std::min(static_cast<int>(l), 255);
						const int hi = std::min(lo + 1, 255);
						const float t = l - static_cast<float>(lo);
						rgb[0] = (tint.tableF[lo][0] + (tint.tableF[hi][0] - tint.tableF[lo][0]) * t) * (1.f / 255.f);
						rgb[1] = (tint.tableF[lo][1] + (tint.tableF[hi][1] - tint.tableF[lo][1]) * t) * (1.f / 255.f);
						rgb[2] = (tint.tableF[lo][2] + (tint.tableF[hi][2] - tint.tableF[lo][2]) * t) * (1.f / 255.f);
					}
					else {
						const int luma = std::clamp(static_cast<int>(std::lround(grey(r, j) * 255.f)), 0, 255);
						rgb[0] = tint.table[luma][0] * (1.f / 255.f);
						rgb[1] = tint.table[luma][1] * (1.f / 255.f);
						rgb[2] = tint.table[luma][2] * (1.f / 255.f);
					}
				}
				else if (tint.on) {
					const float l = grey(r, j);
					rgb[0] = l * tint.r;
					rgb[1] = l * tint.g;
					rgb[2] = l * tint.b;
				}
				else {
					rgb[0] = r[j + 0] * (1.f / 255.f);
					rgb[1] = r[j + 1] * (1.f / 255.f);
					rgb[2] = r[j + 2] * (1.f / 255.f);
				}
			};

			const int threads = render_pool::threadBudget();
			parallelRanges(height, threads, [&](int begin, int end) {
				for (int y = begin; y < end; ++y) {
					for (int x = 0; x < width; ++x) {
						const size_t i = (static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x)) * 4u;
						float a[3] = {0.f, 0.f, 0.f};
						float n[3] = {0.f, 0.f, 0.f};
						if (showAir) load(airR, i, airTint, a);
						if (showNext) load(nextR, i, nextTint, n);
						float v[3];
						if (fader <= 0.f) {
							v[0] = a[0]; v[1] = a[1]; v[2] = a[2];
						}
						else if (fader >= 1.f) {
							v[0] = n[0]; v[1] = n[1]; v[2] = n[2];
						}
						else if (mode == 0) {
							for (int c = 0; c < 3; ++c) v[c] = a[c] * (1.f - fader) + n[c] * fader;
						}
						else if (mode == 1) {
							for (int c = 0; c < 3; ++c) v[c] = std::min(1.f, a[c] * addAir + n[c] * addNext);
						}
						else {
							// With no PATTERN the next picture's own greys, before it is coloured, shape the wipe.
							const float l = havePattern ? grey(patternR, i) : (haveNext ? grey(nextR, i) : 0.f);
							const float m = clamp01((l - edge) * invSoft + 0.5f);
							for (int c = 0; c < 3; ++c) v[c] = a[c] * (1.f - m) + n[c] * m;
						}
						if (keyActive) {
							float m = clamp01((grey(matteR, i) - keyThresh + keySoft * 0.5f) / keySoft);
							if (p.keyInvert) m = 1.f - m;
							for (int c = 0; c < 3; ++c) {
								const float fill = flatFill ? flat[c] : keyR[i + static_cast<size_t>(c)] * (1.f / 255.f);
								v[c] = v[c] * (1.f - m) + fill * m;
							}
						}
						if (black > 0.f) {
							for (int c = 0; c < 3; ++c) v[c] *= 1.f - black;
						}
						for (int c = 0; c < 3; ++c) {
							dst.putBiased(i + static_cast<size_t>(c), v[c] * 255.f + 0.5f);
						}
						dst.put(i + 3u, 255.f);
					}
				}
			});
		});
	};
	const Frame* all[5] = {onAir, next, pattern, key, matteSource};
	bool allBytes = true;
	for (const Frame* f : all) {
		if (f != nullptr && f->isFloat()) allBytes = false;
	}
	auto bytesOf = [](const Frame* f) { return ByteSource{f != nullptr ? f->data() : nullptr}; };
	auto mixedOf = [](const Frame* f) { return f != nullptr ? mixedSourceOf(*f) : MixedSource{nullptr, nullptr}; };
	if (allBytes) {
		run(bytesOf(onAir), bytesOf(next), bytesOf(pattern), bytesOf(key), bytesOf(matteSource));
	}
	else {
		run(mixedOf(onAir), mixedOf(next), mixedOf(pattern), mixedOf(key), mixedOf(matteSource));
	}
}
