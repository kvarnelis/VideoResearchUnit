#include "frame_downsample.hpp"
#include "frame_ring.hpp"
#include "inverse_map.hpp"
#include "render_service.hpp"
#include "render_pool.hpp"
#include "video_external_frame.hpp"
#include "video_graph_renderer.hpp"
#include "vru_bus.h"

#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <limits>
#include <random>
#include <thread>
#include <tuple>

extern "C" const VruBusApiV1* vruBusGetApi(uint32_t requestedVersion);

struct VideoGraphRendererTestAccess {
	static size_t filterScratch(const VideoGraphRenderer& renderer) {
		size_t total = renderer.filterRows.capacity() + renderer.filterColumns.capacity();
		for (const auto& plane : renderer.filterPlanes) total += plane.bytes();
		return total;
	}
	static bool hasStore(const VideoGraphRenderer& renderer, int id) {
		return static_cast<bool>(renderer.signalStores[id]);
	}
	static size_t capacity(const VideoGraphRenderer& renderer, int id, int output) {
		const auto& store = renderer.signalStores[id];
		return store ? store->out[output].frame.v.capacity() : 0;
	}
	static size_t conversionCapacity(const VideoGraphRenderer& renderer, int id, SignalRead read, bool signedLuma = false) {
		const auto& store = renderer.signalStores[id];
		if (!store) return 0;
		if (signedLuma) return store->outputLuma[0].frame.v.capacity();
		return (read == SignalRead::Luma ? store->luma : store->color).frame.v.capacity();
	}
};

namespace {
using Status = VideoGraphRenderer::Status;
int failures = 0;
int checks = 0;

void check(bool passed, const char* message) {
	++checks;
	if (!passed) {
		++failures;
		std::fprintf(stderr, "FAIL: %s\n", message);
	}
}

bool near(float a, float b, float tolerance = 1e-6f) {
	return std::abs(a - b) <= tolerance;
}

void matrixMath() {
	struct Row { float weights[3]; float offset; float expected; };
	const Row rows[] {
		{{1.f, 0.f, 0.f}, 0.f, 0.25f}, {{1.f, 1.f, 1.f}, 0.f, 0.5f},
		{{1.f, -1.f, 0.f}, 0.f, -0.5f}, {{-1.f, 0.f, 0.f}, 1.f, 0.75f},
		{{2.f, -1.f, 0.5f}, 0.25f, -0.25f}, {{0.f, 0.f, 0.f}, -0.75f, -0.75f}
	};
	for (const auto& row : rows)
		check(matrixMixerPoint(row.weights, row.offset, 0.25f, 0.75f, -0.5f) == row.expected,
			"matrix row sums signed terms and adds its offset");
	const float big[] {2.f, -2.f, 2.f};
	check(storeSignal(matrixMixerPoint(big, 0.f, 1024.f, 1024.f, 0.25f)) == 0.5f,
		"matrix coefficients can cancel terms beyond the rail before the final store");
	check(storeSignal(matrixMixerPoint(big, 0.f, 1024.f, -1024.f, 0.f)) == kSignalLimit,
		"matrix result reaches the signal rail at the final store");
	const float order[] {1.f, -1.f, 1.f};
	check(matrixMixerPoint(order, 0.00001f, 1024.f, 1024.f, 0.00001f) == 0.00002f,
		"matrix product accumulation obeys row order under the release flags");
}

void bandMath() {
	BandSeparatorParams p;
	p.low = 0.25f;
	p.high = 0.75f;
	p.softness = 0.f;
	auto verify = [&](float y, BandWeights expected) {
		for (int reverse = 0; reverse < 2; ++reverse) {
			const auto bands = bandWeights(y, BandThresholds(p));
			check(near(bands.dark, expected.dark) && near(bands.middle, expected.middle) &&
				near(bands.light, expected.light), "band weights follow sorted thresholds and softness");
			std::swap(p.low, p.high);
		}
	};
	verify(-0.5f, {1.f, 0.f, 0.f});
	verify(0.25f, {0.f, 1.f, 0.f});
	verify(0.75f, {0.f, 0.f, 1.f});
	verify(1.5f, {0.f, 0.f, 1.f});
	p.softness = 0.2f;
	verify(0.15f, {1.f, 0.f, 0.f});
	verify(0.25f, {0.5f, 0.5f, 0.f});
	verify(0.30f, {0.25f, 0.75f, 0.f});
	verify(0.50f, {0.f, 1.f, 0.f});
	verify(0.75f, {0.f, 0.5f, 0.5f});
	verify(0.85f, {0.f, 0.f, 1.f});
	p.low = 0.45f;
	p.high = 0.55f;
	p.softness = 0.4f;
	verify(0.5f, {0.375f, 0.25f, 0.375f});
	p.high = p.low;
	verify(p.low, {0.5f, 0.f, 0.5f});
	p.low = 0.f;
	p.high = 1.f;
	p.softness = std::numeric_limits<float>::denorm_min();
	verify(0.f, {0.5f, 0.5f, 0.f});

	std::mt19937 random(36);
	std::uniform_real_distribution<float> unit(0.f, 1.f);
	std::uniform_real_distribution<float> signal(-2.f, 2.f);
	bool complementary = true;
	for (int i = 0; i < 4096; ++i) {
		p.low = unit(random);
		p.high = unit(random);
		p.softness = unit(random);
		const std::array<float, 3> rgb {signal(random), signal(random), signal(random)};
		const auto weights = bandWeights(componentLuma(rgb), BandThresholds(p));
		complementary &= weights.dark >= 0.f && weights.middle >= 0.f && weights.light >= 0.f &&
			near(weights.dark + weights.middle + weights.light, 1.f);
		for (float value : rgb)
			complementary &= near(value * weights.dark + value * weights.middle + value * weights.light, value);
	}
	check(complementary, "random signed RGB band pictures reconstruct across crossed and overlapping thresholds");
}

void colorComponentMath() {
	struct TableRow { std::array<float, 3> rgb; float luma; float blue; float red; };
	const TableRow table[] {
		{{1.f, 0.f, 0.f}, 0.2126f, -0.1145721f, 0.5f},
		{{0.f, 1.f, 0.f}, 0.7152f, -0.3854279f, -0.4541529f},
		{{0.f, 0.f, 1.f}, 0.0722f, 0.5f, -0.0458471f},
		{{0.4f, 0.4f, 0.4f}, 0.4f, 0.f, 0.f},
		{{-0.5f, 0.25f, 1.5f}, 0.1808f, 0.7109291f, -0.4323089f}
	};
	for (const auto& row : table) {
		const float y = componentLuma(row.rgb);
		const auto diff = colorDifferences(row.rgb);
		check(near(y, row.luma, 1e-6f) && near(diff.luma, row.luma, 1e-6f) &&
			near(diff.blue, row.blue, 1e-6f) && near(diff.red, row.red, 1e-6f),
			"colorDifferences and componentLuma match all five rows of the design table literally");
	}
	for (int i = 0; i < 8; ++i) {
		const std::array<float, 3> rgb {float(i & 1), float((i >> 1) & 1), float(i >> 2)};
		const auto restored = colorFromDifferences(colorDifferences(rgb));
		for (int c = 0; c < 3; ++c)
			check(near(restored[c], rgb[c], 2e-6f), "RGB cube corner survives split and join");
	}
	for (int i = 0; i < 256; ++i) {
		const float v = i / 255.f;
		const auto split = colorDifferences({v, v, v});
		check(split.luma == v && split.blue == 0.f && split.red == 0.f &&
			colorFromDifferences(split) == std::array<float, 3>{v, v, v}, "neutral grey is exact");
	}
	std::mt19937 random(31);
	std::uniform_real_distribution<float> signal(-800.f, 800.f);
	std::uniform_real_distribution<float> unit(0.f, 1.f);
	bool roundTrip = true;
	for (int i = 0; i < 4096; ++i) {
		const bool ordinary = i % 2 == 0;
		auto& level = ordinary ? unit : signal;
		const std::array<float, 3> rgb {level(random), level(random), level(random)};
		const auto restored = colorFromDifferences(colorDifferences(rgb));
		const float scale = std::max({1.f, std::abs(rgb[0]), std::abs(rgb[1]), std::abs(rgb[2])});
		for (int c = 0; c < 3; ++c) roundTrip &= near(restored[c], rgb[c], 2e-6f * scale);
	}
	check(roundTrip, "random ordinary and signed RGB survive luma and chroma round trips");
	const auto reference = ChromaAxes(4.f / 3.f).encode({0.4f, 0.25f, 0.f});
	check(reference.blue == 0.59375f && reference.red == 0.5f, "4:3 Axes uses the documented scale");
	for (const float aspect : {4.f / 3.f, 1.f, 3.f / 4.f}) {
		const ChromaAxes axes(aspect);
		const auto pair = axes.encode({0.4f, 0.25f, 0.f});
		CoordinateParams p;
		p.rotate = 0.25f;
		const auto rotated = coordinatePoint(pair.blue, pair.red, p, coordinateTransform(p.rotate, aspect));
		const auto result = axes.decode({pair.luma, rotated[0], rotated[1]});
		check(result.luma == 0.4f && near(result.blue, 0.f) && near(result.red, 0.25f),
			"chroma Axes rotates independently of picture aspect");
	}
}

void conversions() {
	VideoFrame picture, restored;
	picture.beginU8(256 * 4);
	for (int i = 0; i < 256; ++i) {
		for (int c = 0; c < 3; ++c) picture[i * 4 + c] = static_cast<unsigned char>(i);
		picture[i * 4 + 3] = 255;
	}
	SignalFrame signal;
	pictureToLuma(picture, 256, 1, signal);
	signalToPicture(signal, false, restored);
	check(signal.channels == 1 && restored == picture, "all byte levels survive the luma round trip");
	for (int i = 0; i < 256; ++i) picture[i * 4 + 1] = static_cast<unsigned char>(255 - i);
	pictureToColor(picture, 16, 16, signal);
	signalToPicture(signal, false, restored);
	check(signal.channels == 3 && restored == picture, "all byte levels survive the planar color round trip");

	const float nan = std::numeric_limits<float>::quiet_NaN();
	const float inf = std::numeric_limits<float>::infinity();
	check(storeSignal(nan) == 0.f && storeSignal(inf) == kSignalLimit && storeSignal(-inf) == -kSignalLimit,
		"the store contains NaN and both infinities");
	check(storeSignal(-0.5f) == -0.5f && storeSignal(1.5f) == 1.5f &&
		storeSignal(1200.f) == kSignalLimit && storeSignal(-1200.f) == -kSignalLimit, "signed units and the safety rail");
	signal.begin(3, 1, 1);
	signal.v = {-0.5f, 0.5f, 1.5f};
	signalToPicture(signal, false, restored);
	check(restored[0] == 0 && restored[4] == 128 && restored[8] == 255 && restored[11] == 255,
		"ordinary bytes clamp, round halves up and mark opaque");
	signalToPicture(signal, true, restored);
	check(restored.isFloat() && restored.f[0] == 0.f && restored.f[4] == 127.5f && restored.f[8] == 255.f,
		"ordinary float pictures clamp without rounding");
	restored.f[0] = restored.f[1] = restored.f[2] = -127.5f;
	restored.f[8] = restored.f[9] = restored.f[10] = 382.5f;
	pictureToLuma(restored, 3, 1, signal);
	check(near(signal.v[0], -0.5f) && near(signal.v[2], 1.5f), "float picture to signal does not clip");
}

void signedChain() {
	VideoBusOwner a, b, ordinary;
	VideoArithmeticParams next;
	next.aBus = a.id();
	videoBusPublishArithmetic(b.id(), next);
	videoBusPublishRotator(ordinary.id(), a.id(), {});
	for (bool precise : {false, true}) {
		for (float value : {-0.5f, 1.5f}) {
			VideoArithmeticParams p;
			p.offset = value;
			videoBusPublishArithmetic(a.id(), p);
			VideoGraphRenderer renderer;
			renderer.setFullPrecision(precise);
			renderer.beginPass();
			VideoFrame clipped;
			const auto status = renderer.renderBusInPass(ordinary.id(), 8, 4, clipped, true);
			const unsigned char expected = value < 0 ? 0 : 255;
			check(status == Status::Ok && clipped[0] == expected && clipped[3] == 255 &&
				(!precise || clipped.precise[0] == expected), "an ordinary node sees the clipped picture");
			SignalView first, second;
			const auto raw = renderer.renderSignal(a.id(), SignalRead::Native, 8, 4, 0, first);
			const auto chain = renderer.renderSignal(b.id(), SignalRead::Native, 8, 4, 0, second);
			check(raw == Status::Ok && chain == Status::Ok && first.c[0][0] == value && second.c[0][0] == value &&
				second.channels == 1 && second.fromSignal && second.c[0] == second.c[2],
				"both signal readers see the signed value after the ordinary read");
			check(renderer.busRenderCount(a.id()) == 1, "ordinary and signal readers share the owner's evaluation");
		}
	}
}

void signalFirstSignedChain() {
	VideoBusOwner a, b, ordinary;
	VideoArithmeticParams p;
	p.offset = -0.75f;
	videoBusPublishArithmetic(a.id(), p);
	p.offset = 1.5f;
	p.aBus = a.id();
	videoBusPublishArithmetic(b.id(), p);
	videoBusPublishRotator(ordinary.id(), b.id(), {});
	for (bool precise : {false, true}) {
		VideoGraphRenderer r;
		r.setFullPrecision(precise);
		r.beginPass();
		SignalView view;
		VideoFrame picture;
		check(r.renderSignalInPass(a.id(), SignalRead::Native, 8, 8, view) == Status::Ok &&
			view.c[0][0] == -0.75f && r.renderBusInPass(a.id(), 8, 8, picture) == Status::Ok &&
			picture[0] == 0 && view.c[0][0] == -0.75f,
			"an ordinary reader after a signal reader clips only the ordinary picture");
		check(r.renderBusInPass(ordinary.id(), 8, 8, picture) == Status::Ok && picture[0] == 191 &&
			r.busRenderCount(a.id()) == 1, "an ordinary reader of the second signal node sees the unclipped operand's effect");
	}
}

void coordinates() {
	VideoBusOwner ramp, coordinate;
	VideoOutputTaps taps;
	CoordinateParams p;
	p.wantedOutputs = 3;
	videoBusPublishCoordinate(coordinate.id(), p);
	const int yBus = static_cast<int>(taps.publish(1, coordinate.id(), true));
	VideoGraphRenderer r;
	for (const auto& size : {std::array<int, 2>{640, 480}, {320, 240}, {517, 213}}) {
		const auto [w, h] = size;
		r.beginPass();
		SignalView x, y;
		const auto sx = r.renderSignal(coordinate.id(), SignalRead::Luma, w, h, 0, x);
		const auto sy = r.renderSignal(yBus, SignalRead::Native, w, h, 0, y);
		bool allX = sx == Status::Ok;
		for (int row = 0; allX && row < h; ++row)
			for (int col = 0; col < w; ++col)
				allX &= near(x.c[0][row * w + col], (col + 0.5f) / w);
		check(allX, "X uses the pixel centre across the entire image, including mid-row spans");
		check(sx == Status::Ok && sy == Status::Ok && near(x.c[0][0], 0.5f / w) &&
			near(x.c[0][w - 1], (w - 0.5f) / w) && near(y.c[0][0], 0.5f / h) &&
			near(y.c[0][w * h - 1], (h - 0.5f) / h), "the open inputs yield raster pixel centers");
	}

	p.rotate = 0.25f;
	videoBusPublishCoordinate(coordinate.id(), p);
	r.beginPass();
	SignalView x, y;
	const auto sx = r.renderSignal(coordinate.id(), SignalRead::Native, 640, 320, 0, x);
	const auto sy = r.renderSignal(yBus, SignalRead::Native, 640, 320, 0, y);
	check(sx == Status::Ok && sy == Status::Ok && near(x.c[0][0], 0.5f + (0.5f - 0.5f / 320) / 2.f) &&
		near(y.c[0][0], 0.5f + (0.5f / 640 - 0.5f) * 2.f) && y.c[0][0] < 0.f &&
		x.c[0][0] > x.c[0][319 * 640], "a quarter turn respects aspect, off-frame positions and Rotator's direction");

	p.rotate = 0.f;
	p.xBus = ramp.id();
	videoBusPublishCoordinate(coordinate.id(), p);
	videoBusPublishRamps(ramp.id(), {});
	for (bool precise : {false, true}) {
		r.setFullPrecision(precise);
		r.beginPass();
		const auto status = r.renderSignal(coordinate.id(), SignalRead::Native, 640, 480, 0, x);
		float maxError = 0.f;
		if (status == Status::Ok) {
			for (int i = 0; i < 640; ++i) maxError = std::max(maxError, std::abs(x.c[0][i] - (i + 0.5f) / 640));
		}
		check(status == Status::Ok && maxError <= 1.f / 255.f, "a horizontal Ramps picture works as X");
		SignalView luma, color, again;
		const auto l = r.renderSignal(ramp.id(), SignalRead::Luma, 640, 480, 0, luma);
		const auto c = r.renderSignal(ramp.id(), SignalRead::Native, 640, 480, 0, color);
		const auto a = r.renderSignal(ramp.id(), SignalRead::Luma, 640, 480, 0, again);
		check(l == Status::Ok && c == Status::Ok && a == Status::Ok && luma.c[0] == again.c[0] &&
			color.channels == 3 && !luma.fromSignal && !color.fromSignal && near(luma.c[0][200], color.c[0][200]) &&
			r.busRenderCount(ramp.id()) == 1, "native and luma views coexist, reuse conversions and read an ordinary bus once");
	}
}

void sharedPair() {
	VideoBusOwner coordinate;
	VideoOutputTaps taps;
	const int y = static_cast<int>(taps.publish(1, coordinate.id(), true));
	for (bool tapFirst : {false, true}) {
		CoordinateParams p;
		p.wantedOutputs = 3;
		p.offsetX = -0.25f;
		p.offsetY = -0.25f;
		videoBusPublishCoordinate(coordinate.id(), p);
		VideoGraphRenderer renderer;
		renderer.beginPass();
		VideoFrame a, b;
		const int first = tapFirst ? y : coordinate.id();
		const int second = tapFirst ? coordinate.id() : y;
		auto one = renderer.renderBusInPass(first, 8, 8, a);
		p.offsetX = p.offsetY = 0.25f;
		videoBusPublishCoordinate(coordinate.id(), p);
		auto two = renderer.renderBusInPass(second, 8, 8, b);
		check(one == Status::Ok && two == Status::Ok && a[0] == 80 && b[0] == 80 &&
			renderer.busRenderCount(coordinate.id()) == 1 && renderer.busRenderCount(y) == 0,
			"two roots in either order share one matched coordinate pair");

		p.wantedOutputs = tapFirst ? 2 : 1;
		p.offsetX = p.offsetY = -0.25f;
		videoBusPublishCoordinate(coordinate.id(), p);
		renderer.beginPass();
		one = renderer.renderBusInPass(first, 8, 8, a);
		p.offsetX = p.offsetY = 0.25f;
		videoBusPublishCoordinate(coordinate.id(), p);
		two = renderer.renderBusInPass(second, 8, 8, b);
		check(one == Status::Ok && two == Status::Ok && a[0] == 80 && b[0] == 80 &&
			renderer.busRenderCount(coordinate.id()) == 2, "a late unrequested output uses the same snapshot");
	}
}

void cyclesAndDepth() {
	VideoBusOwner coordinate, middle, delay, ramp;
	VideoOutputTaps taps;
	const int y = static_cast<int>(taps.publish(1, coordinate.id(), true));
	VideoGraphRenderer r;
	VideoFrame picture;
	CoordinateParams p;
	p.xBus = middle.id();
	p.wantedOutputs = 3;
	videoBusPublishCoordinate(coordinate.id(), p);
	for (int source : {coordinate.id(), y}) {
		VideoArithmeticParams q;
		q.aBus = source;
		videoBusPublishArithmetic(middle.id(), q);
		r.beginPass();
		check(r.renderBusInPass(coordinate.id(), 8, 8, picture) == Status::Cycle, "loops through either output are cycles");

		const int slot = frameRingAllocateSlot();
		p.xBus = delay.id();
		p.offsetX = -1.5f;
		videoBusPublishCoordinate(coordinate.id(), p);
		for (int tick = 1; tick <= 2; ++tick) {
			videoBusPublishFrameDelay(delay.id(), source, {slot, tick, 0, 1});
			r.beginPass();
			check(r.renderBusInPass(coordinate.id(), 8, 8, picture) == Status::Ok, "a Frame Delay breaks the output loop");
		}
		r.beginPass();
		SignalView past;
		const auto status = r.renderSignal(delay.id(), SignalRead::Luma, 8, 8, 0, past);
		const float expected = source == coordinate.id() ? 1.5f : 0.5f / 8.f;
		check(status == Status::Ok && past.fromSignal && near(past.c[0][0], expected), "the delay stores the signed coordinate");
		frameRingReleaseSlot(slot);
		p.xBus = middle.id();
		p.offsetX = 0.f;
		videoBusPublishCoordinate(coordinate.id(), p);
	}

	p.xBus = coordinate.id();
	videoBusPublishCoordinate(coordinate.id(), p);
	r.beginPass();
	check(r.renderBusInPass(coordinate.id(), 8, 8, picture) == Status::Ok && picture[0] == 16,
		"a direct own-bus operand uses the default");
	p.xBus = ramp.id();
	videoBusPublishCoordinate(coordinate.id(), p);
	videoBusPublishRamps(ramp.id(), {});
	std::array<VideoBusOwner, 16> chain;
	int input = y;
	for (const auto& node : chain) {
		videoBusPublishRotator(node.id(), input, {});
		input = node.id();
	}
	for (bool prefill : {false, true}) {
		r.beginPass();
		if (prefill) check(r.renderBusInPass(y, 8, 8, picture) == Status::Ok, "the tap subtree is cached first");
		check(r.renderBusInPass(chain[14].id(), 8, 8, picture) == Status::Ok, "a tap adds no level to depth 16");
		check(r.renderBusInPass(chain[15].id(), 8, 8, picture) == Status::Cycle, "depth 17 fails with a cached tap");
	}
	r.beginPass();
	check(r.renderBusInPass(chain[15].id(), 8, 8, picture) == Status::Cycle, "depth 17 also fails with a fresh tap");
}

void signalDepthAndDelay() {
	std::array<VideoBusOwner, 18> chain;
	for (size_t i = 0; i < chain.size(); ++i) {
		VideoArithmeticParams p;
		p.aBus = i > 0 ? chain[i - 1].id() : 0;
		videoBusPublishArithmetic(chain[i].id(), p);
	}
	VideoGraphRenderer r;
	SignalView view;
	r.beginPass();
	check(r.renderSignalInPass(chain.back().id(), SignalRead::Native, 8, 8, view) == Status::Cycle,
		"a fresh 17-level arithmetic graph is rejected by the signal entry");
	for (bool cached : {false, true}) {
		r.beginPass();
		if (cached) check(r.renderSignalInPass(chain[10].id(), SignalRead::Native, 8, 8, view) == Status::Ok,
			"pre-render an arithmetic subtree");
		check(r.renderSignalInPass(chain[cached ? 17 : 16].id(), SignalRead::Native, 8, 8, view) ==
			(cached ? Status::Cycle : Status::Ok), "signal depth budget accounts for cached subtrees");
		check(r.renderSignalInPass(chain[cached ? 16 : 17].id(), SignalRead::Native, 8, 8, view) ==
			(cached ? Status::Ok : Status::Cycle), "signal roots allow 16 dependency levels and reject 17");
	}
	VideoBusOwner delay, source, root;
	VideoArithmeticParams p;
	p.offset = 0.75f;
	videoBusPublishArithmetic(source.id(), p);
	p = {};
	p.aBus = delay.id();
	videoBusPublishArithmetic(root.id(), p);
	const int slot = frameRingAllocateSlot();
	for (int tick = 1; tick <= 2; ++tick) {
		videoBusPublishFrameDelay(delay.id(), source.id(), {slot, tick, 0, 1});
		r.beginPass();
		check(r.renderSignalInPass(root.id(), SignalRead::Native, 8, 8, view) == Status::Ok &&
			near(view.c[0][0], tick == 1 ? 0.f : 0.75f), "a signal root draws deferred delay sources for the next tick");
	}
	frameRingReleaseSlot(slot);
}

void tapLifetime() {
	{
		std::array<int, kVideoBusCount - 1> taken;
		for (size_t i = 0; i < taken.size(); ++i) taken[i] = videoBusAllocate(static_cast<int>(i) + 2);
		VideoOutputTaps taps;
		check(taps.publish(1, 2, true) == 0.f, "a tap never claims the only free id 1");
		const int first = videoBusAllocate();
		check(first == 1 && taps.publish(1, 2, true) == 0.f, "an exhausted tap emits 0 V");
		videoBusRelease(taken.back());
		for (int i = 0; i < 254; ++i) taps.publish(1, 2, true);
		check(!videoBusIsActive(64) && taps.publish(1, 2, true) == 64.f, "a failed tap claim retries at sample 256");
		check(taps.publish(1, 2, false) == 0.f && !videoBusIsActive(64) &&
			taps.publish(1, 2, true) == 64.f, "unplug clears the node and replug keeps the id");
		videoBusRelease(first);
		for (size_t i = 0; i + 1 < taken.size(); ++i) videoBusRelease(taken[i]);
	}
	VideoBusOwner heldTap;
	VideoGraphRenderer r;
	VideoFrame picture;
	{
		VideoBusOwner owner;
		videoBusPublishArithmetic(owner.id(), {});
		videoBusPublishOutputTap(heldTap.id(), owner.id(), {1});
		r.beginPass();
		check(r.renderBusInPass(heldTap.id(), 8, 8, picture) == Status::Empty, "a tap cannot read a nonexistent output");
		videoBusPublishCoordinate(owner.id(), {});
		r.beginPass();
		check(r.renderBusInPass(heldTap.id(), 8, 8, picture) == Status::Ok, "a valid tap produces a picture");
	}
	check(r.renderBusInPass(heldTap.id(), 8, 8, picture) == Status::Empty, "a memoized tap stops when its owner is deleted");
	r.beginPass();
	check(r.renderBusInPass(heldTap.id(), 8, 8, picture) == Status::Empty, "a fresh read of an orphaned tap is empty");
}

void changedRoutes() {
	VideoBusOwner tap, other;
	const int first = videoBusAllocate();
	videoBusPublishCoordinate(first, {});
	CoordinateParams p;
	p.offsetY = 0.25f;
	videoBusPublishCoordinate(other.id(), p);
	videoBusPublishOutputTap(tap.id(), first, {1});
	VideoGraphRenderer r;
	VideoFrame picture;
	SignalView view;
	r.beginPass();
	check(r.renderBusInPass(tap.id(), 8, 8, picture) == Status::Ok && picture[0] == 16,
		"first owner publishes visible Y");
	SignalView oldView;
	check(r.renderSignalInPass(first, SignalRead::Native, 8, 8, oldView) == Status::Ok &&
		r.renderBusInPass(first, 8, 8, picture) == Status::Ok && picture[0] == 16,
		"first owner publishes visible X");
	videoBusPublishOutputTap(tap.id(), other.id(), {1});
	const auto raw = r.renderSignal(tap.id(), SignalRead::Native, 8, 8, 0, view);
	const auto clipped = r.renderBusInPass(tap.id(), 8, 8, picture);
	check(raw == Status::Ok && clipped == Status::Ok && picture[0] != 16 &&
		picture[0] == std::lround(std::clamp(view.c[0][0], 0.f, 1.f) * 255.f),
		"picture and signal readers see the repointed tap");
	videoBusPublishOutputTap(tap.id(), first, {1});
	check(r.renderBusInPass(tap.id(), 8, 8, picture) == Status::Ok, "the original route can be drawn again");
	videoBusRelease(first);
	const int reused = videoBusAllocate(first);
	VideoArithmeticParams a;
	a.offset = 0.75f;
	videoBusPublishArithmetic(reused, a);
	check(reused == first && r.renderBusInPass(tap.id(), 8, 8, picture) == Status::Empty &&
		r.renderSignal(tap.id(), SignalRead::Native, 8, 8, 0, view) == Status::Empty,
		"the old tap cannot display output from an owner id reused by a different type");
	const auto newRaw = r.renderSignal(reused, SignalRead::Native, 8, 8, 0, view);
	check(newRaw == Status::Ok && view.c[0][0] == 0.75f &&
		r.renderBusInPass(reused, 8, 8, picture) == Status::Ok && picture[0] == 191,
		"the reused primary id draws its new module on both paths");
	check(oldView.channels == 1 && oldView.c[0][0] == 0.0625f,
		"the previously borrowed plane remains valid until the end of its pass");
	videoBusRelease(reused);
}

void retryAndSibling() {
	VideoBusOwner owner, tap, input;
	CoordinateParams p;
	p.yBus = input.id();
	videoBusPublishCoordinate(owner.id(), p);
	videoBusPublishOutputTap(tap.id(), owner.id(), {1});
	VideoGraphRenderer r;
	r.beginPass();
	SignalView x, y;
	check(r.renderSignal(owner.id(), SignalRead::Native, 8, 8, 16, x) == Status::Cycle,
		"the first attempt fails when its operand is beyond the depth limit");
	p.offsetX = 0.25f;
	p.yBus = 0;
	videoBusPublishCoordinate(owner.id(), p);
	const auto retry = r.renderSignal(owner.id(), SignalRead::Native, 8, 8, 0, x);
	check(retry == Status::Ok && !near(x.c[0][0], 0.0625f), "shallower retry reads the replacement snapshot");

	for (bool clear : {false, true}) {
		r.beginPass();
		p = {};
		p.yBus = input.id();
		videoBusPublishCoordinate(owner.id(), p);
		videoBusClear(input.id());
		check(r.renderSignal(owner.id(), SignalRead::Native, 8, 8, 16, x) == Status::Cycle,
			"the first attempt with a live owner fails again");
		if (clear) videoBusClear(owner.id());
		else {
			VideoArithmeticParams a;
			a.offset = 0.75f;
			videoBusPublishArithmetic(owner.id(), a);
		}
		const auto status = r.renderSignal(owner.id(), SignalRead::Native, 8, 8, 0, x);
		check(clear ? status == Status::Empty : status == Status::Ok && x.c[0][0] == 0.75f,
			"the retry observes a cleared owner or its new type");
	}

	r.beginPass();
	videoBusPublishCoordinate(owner.id(), p);
	check(r.renderSignal(owner.id(), SignalRead::Native, 8, 8, 0, x) == Status::Ok, "X reads while Y IN is empty");
	VideoArithmeticParams a;
	a.offset = 0.75f;
	videoBusPublishArithmetic(input.id(), a);
	check(r.renderSignal(tap.id(), SignalRead::Native, 8, 8, 0, y) == Status::Ok &&
		y.c[0][0] == x.c[0][0], "late Y retains its originally absent input");

	r.beginPass();
	check(r.renderSignalInPass(owner.id(), SignalRead::Native, 8, 8, x) == Status::Ok &&
		r.renderSignal(tap.id(), SignalRead::Native, 8, 8, 16, y) == Status::Cycle,
		"an uncomputed sibling still checks the depth of the original operand subtree");
	check(r.renderSignalInPass(tap.id(), SignalRead::Native, 8, 8, y) == Status::Ok && y.c[0][0] == 0.75f,
		"a depth rejection leaves the retained operand available to a shallower sibling read");
}

void selfConnections() {
	VideoBusOwner owner, tap, ramps;
	videoBusPublishOutputTap(tap.id(), owner.id(), {1});
	VideoGraphRenderer r;
	for (int source : {owner.id(), tap.id()}) {
		for (bool patchY : {false, true}) {
			CoordinateParams p;
			(patchY ? p.yBus : p.xBus) = source;
			videoBusPublishCoordinate(owner.id(), p);
			r.beginPass();
			VideoFrame picture;
			check(r.renderBusInPass(tap.id(), 8, 8, picture) == Status::Ok && picture[0] == 16,
				"X and Y OUT into either own input use the default");
			SignalView x;
			check(r.renderSignal(owner.id(), SignalRead::Native, 8, 8, 0, x) == Status::Ok && x.c[0][0] == 0.0625f,
				"the default still applies after memoizing the tap");
		}
	}
	RampsParams ramp;
	ramp.modBusId = tap.id();
	ramp.modAmount = 1.f;
	videoBusPublishRamps(ramps.id(), ramp);
	CoordinateParams p;
	p.xBus = ramps.id();
	videoBusPublishCoordinate(owner.id(), p);
	r.beginPass();
	VideoFrame picture;
	check(r.renderBusInPass(owner.id(), 8, 8, picture) == Status::Cycle, "a return through Ramps MOD IN is a cycle");
}

void idleOutputs() {
	VideoBusOwner owner, tap, ramp, arithmetic;
	videoBusPublishRamps(ramp.id(), {});
	VideoArithmeticParams p;
	p.aBus = ramp.id();
	videoBusPublishArithmetic(arithmetic.id(), p);
	videoBusPublishCoordinate(owner.id(), {});
	videoBusPublishOutputTap(tap.id(), owner.id(), {1});
	VideoGraphRenderer r;
	SignalView view;
	r.beginPass();
	check(r.renderSignalInPass(tap.id(), SignalRead::Native, 8, 8, view) == Status::Ok, "draw Y before it becomes idle");
	static size_t reportedBytes;
	reportedBytes = 0;
	VideoGraphRenderer::setProfileSink([](int, VideoBusNodeType, int, int, double, size_t bytes) {
		reportedBytes = std::max(reportedBytes, bytes);
	});
	check(r.renderSignalInPass(ramp.id(), SignalRead::Luma, 8, 8, view) == Status::Ok &&
		r.renderSignalInPass(arithmetic.id(), SignalRead::Luma, 8, 8, view) == Status::Ok &&
		reportedBytes >= 4 * 8 * 8 * sizeof(float), "the byte profile includes the RGB planes and their luma cache");
	VideoGraphRenderer::setProfileSink(nullptr);
	for (int i = 0; i < 120; ++i) {
		r.beginPass();
		r.renderSignalInPass(owner.id(), SignalRead::Native, 8, 8, view);
		r.renderSignalInPass(arithmetic.id(), SignalRead::Native, 8, 8, view);
	}
	check(VideoGraphRendererTestAccess::capacity(r, owner.id(), 0) > 0 &&
		VideoGraphRendererTestAccess::capacity(r, owner.id(), 1) == 0, "a Y plane expires after 120 idle passes while X stays in use");
	check(r.renderSignal(tap.id(), SignalRead::Native, 8, 8, 0, view) == Status::Ok && view.c[0][63] == 0.9375f,
		"the expired plane redraws correctly");
	check(VideoGraphRendererTestAccess::conversionCapacity(r, ramp.id(), SignalRead::Luma) == 0 &&
		VideoGraphRendererTestAccess::conversionCapacity(r, ramp.id(), SignalRead::Native) > 0 &&
		VideoGraphRendererTestAccess::conversionCapacity(r, arithmetic.id(), SignalRead::Luma, true) == 0,
		"ordinary and signed luma age out while native colour stays in use");
	for (int i = 0; i < 120; ++i) r.beginPass();
	check(VideoGraphRendererTestAccess::conversionCapacity(r, ramp.id(), SignalRead::Native) == 0 &&
		VideoGraphRendererTestAccess::capacity(r, arithmetic.id(), 0) == 0, "idle RGB conversion and output planes also expire");
}

void pictureControls() {
	constexpr int w = 32, h = 24;
	VideoBusOwner owner, tap;
	videoBusPublishOutputTap(tap.id(), owner.id(), {1});
	VideoGraphRenderer r;
	auto draw = [&](const CoordinateParams& p, SignalView& x, SignalView& y) {
		videoBusPublishCoordinate(owner.id(), p);
		r.beginPass();
		return r.renderSignal(owner.id(), SignalRead::Native, w, h, 0, x) == Status::Ok &&
			r.renderSignal(tap.id(), SignalRead::Native, w, h, 0, y) == Status::Ok;
	};
	auto sample = [](const SignalView& x, const SignalView& y, int col, int row, int sourceX, int sourceY) {
		const int i = row * w + col;
		return static_cast<int>(x.c[0][i] * w) == sourceX && static_cast<int>(y.c[0][i] * h) == sourceY;
	};
	SignalView x, y;
	CoordinateParams p;
	p.mirrorX = true;
	check(draw(p, x, y) && sample(x, y, 7, 6, 24, 6) && sample(x, y, 24, 6, 24, 6),
		"Mirror X copies the feature at column 24 to column 7 and keeps the original");
	p = {};
	p.mirrorY = true;
	check(draw(p, x, y) && sample(x, y, 7, 6, 7, 17) && sample(x, y, 7, 17, 7, 17),
		"Mirror Y copies the feature on row 17 to row 6 and keeps the original");
	p = {};
	p.scaleX = -1.f;
	check(draw(p, x, y) && sample(x, y, 7, 6, 24, 6), "negative Scale X flips the feature from column 24 to 7");
	p = {};
	p.scaleX = p.scaleY = 2.f;
	check(draw(p, x, y) && sample(x, y, 24, 16, 20, 14) && sample(x, y, 25, 17, 20, 14),
		"Scale 2 doubles the feature's size and distance from the centre");
	p = {};
	p.scaleX = -0.0001f;
	check(draw(p, x, y) && x.c[0][16] < -15.f && x.c[0][16] > -16.f,
		"the minimum scale divisor retains a small negative scale's sign");
	p = {};
	p.offsetX = 0.25f;
	p.offsetY = 0.25f;
	check(draw(p, x, y) && sample(x, y, 15, 12, 7, 6), "positive offsets move the feature eight right and six down");
	p = {};
	p.mirrorX = true;
	p.scaleX = 2.f;
	p.rotate = 0.25f;
	p.offsetX = 0.125f;
	check(draw(p, x, y) && sample(x, y, 19, 6, 18, 11),
		"the picture mirrors first, then scales, rotates counter-clockwise, and moves right");
	p = {};
	p.rotate = 0.125f;
	bool matches = draw(p, x, y);
	const auto map = makeInverseMap(w, h, 1.f, p.rotate, 0.f, 0.f, InverseMapEdge::Black);
	for (int row = 0; matches && row < h; ++row) {
		for (int col = 0; col < w; ++col) {
			float sx, sy;
			inverseMapSource(map, w, h, col, row, sx, sy);
			matches &= near(x.c[0][row * w + col], (sx + 0.5f) / w) &&
				near(y.c[0][row * w + col], (sy + 0.5f) / h);
		}
	}
	check(matches, "positive Rotate matches the Rotator inverse map at every pixel");
}

void concurrentTaps() {
	std::atomic<bool> ready{false}, done{false};
	std::thread churn([&] {
		while (!ready.load()) std::this_thread::yield();
		while (!done.load()) {
			std::array<VideoBusOwner, 4> modules;
			for (const auto& module : modules) videoBusPublishRamps(module.id(), {});
		}
	});
	int rejected = 0;
	std::thread writer([&] {
		while (!ready.load()) std::this_thread::yield();
		for (int i = 0; i < 6000; ++i) {
			VideoBusOwner owner;
			VideoOutputTaps taps;
			for (int j = 0; j < 4; ++j) {
				videoBusPublishCoordinate(owner.id(), {});
				if (taps.publish(1, owner.id(), true) == 0.f && j == 0) ++rejected;
				std::this_thread::yield();
			}
		}
		done.store(true);
	});
	VideoGraphRenderer r;
	VideoFrame picture;
	bool valid = true;
	bool sawFrame = false;
	ready.store(true);
	do {
		r.beginPass();
		const auto status = r.renderBusInPass(64, 8, 8, picture);
		valid &= status != Status::Cycle;
		if (status == Status::Ok) {
			sawFrame = true;
			valid &= picture.size() == 8 * 8 * 4 && picture[0] == 16 && picture[3] == 255;
		}
	} while (!done.load());
	writer.join();
	churn.join();
	check(valid && sawFrame && !videoBusIsActive(64), "tap create/delete can race with a reader");
	check(rejected > 0, "a tap try-lock can fail while other modules claim and release ids with capacity available");
}

void arithmetic() {
	VideoBusOwner a, b, gain, operation, reconstruction;
	auto constant = [](int id, float value) {
		VideoArithmeticParams p;
		p.offset = value;
		videoBusPublishArithmetic(id, p);
	};
	constant(a.id(), -0.5f);
	constant(b.id(), 0.75f);
	constant(gain.id(), 0.5f);
	VideoArithmeticParams p;
	p.aBus = a.id();
	p.bBus = b.id();
	p.gainBus = gain.id();
	p.gain = 0.5f;
	p.offset = -0.125f;
	p.gamma = 2.f;
	const std::array<double, 6> references = {-0.5 + 0.75, -0.5 - 0.75, -0.5 * 0.75, 1.25, -0.5, 0.75};
	VideoGraphRenderer r;
	for (int mode = 0; mode < 6; ++mode) {
		p.mode = static_cast<VideoArithmeticMode>(mode);
		for (int rectify = 0; rectify < 3; ++rectify) {
			p.rectify = static_cast<VideoRectify>(rectify);
			videoBusPublishArithmetic(operation.id(), p);
			r.beginPass();
			SignalView result;
			const auto status = r.renderSignal(operation.id(), SignalRead::Native, 8, 8, 0, result);
			double expected = references[mode] / 4.0 - 0.125;
			if (rectify == 1 && expected < 0.0) expected = 0.0;
			if (rectify == 2 && expected < 0.0) expected = -expected;
			expected *= std::abs(expected);
			check(status == Status::Ok && near(result.c[0][0], static_cast<float>(expected)), "mode, gain, offset, rectify and gamma match the reference");
		}
	}
	VideoBusOwner coordinate;
	VideoOutputTaps taps;
	videoBusPublishCoordinate(coordinate.id(), {});
	const int y = static_cast<int>(taps.publish(1, coordinate.id(), true));
	p = {};
	p.aBus = coordinate.id();
	p.bBus = y;
	p.mode = VideoArithmeticMode::Subtract;
	videoBusPublishArithmetic(operation.id(), p);
	p.aBus = operation.id();
	p.mode = VideoArithmeticMode::Add;
	videoBusPublishArithmetic(reconstruction.id(), p);
	r.beginPass();
	SignalView raw, rebuilt;
	const auto original = r.renderSignal(coordinate.id(), SignalRead::Native, 8, 8, 0, raw);
	const auto sum = r.renderSignal(reconstruction.id(), SignalRead::Native, 8, 8, 0, rebuilt);
	check(original == Status::Ok && sum == Status::Ok && std::equal(raw.c[0], raw.c[0] + 64, rebuilt.c[0]),
		"(X - Y) + Y reconstructs exactly representable coordinates");

	VideoBusOwner ramp;
	videoBusPublishRamps(ramp.id(), {});
	p.aBus = coordinate.id();
	p.bBus = ramp.id();
	p.mode = VideoArithmeticMode::Multiply;
	videoBusPublishArithmetic(operation.id(), p);
	r.beginPass();
	SignalView rgb, luma, cached;
	const auto c = r.renderSignal(operation.id(), SignalRead::Native, 8, 8, 0, rgb);
	const auto l = r.renderSignal(operation.id(), SignalRead::Luma, 8, 8, 0, luma);
	const auto l2 = r.renderSignal(operation.id(), SignalRead::Luma, 8, 8, 0, cached);
	check(c == Status::Ok && l == Status::Ok && l2 == Status::Ok && rgb.channels == 3 &&
		luma.channels == 1 && rgb.fromSignal && luma.fromSignal && luma.c[0] == cached.c[0] &&
		rgb.c[0][0] == rgb.c[2][0] && near(rgb.c[0][0], luma.c[0][0]),
		"mono broadcasts to RGB and a signal's luma is cached");
}

void arithmeticInputsAndLimits() {
	VideoBusOwner rgb, mono, operation;
	const int rgbSlot = videoExternalFrameAllocate();
	const unsigned char pixels[] = {51, 102, 204, 255};
	videoExternalFramePublish(rgbSlot, pixels, 1, 1, 0.0);
	videoBusPublishExternalFrame(rgb.id(), rgbSlot);
	VideoArithmeticParams constant;
	constant.offset = -0.25f;
	videoBusPublishArithmetic(mono.id(), constant);
	VideoGraphRenderer r;
	SignalView view;
	for (bool monoFirst : {false, true}) {
		VideoArithmeticParams p;
		p.mode = VideoArithmeticMode::Subtract;
		p.aBus = monoFirst ? mono.id() : rgb.id();
		p.bBus = monoFirst ? rgb.id() : mono.id();
		videoBusPublishArithmetic(operation.id(), p);
		r.beginPass();
		bool correct = r.renderSignalInPass(operation.id(), SignalRead::Native, 8, 8, view) == Status::Ok && view.channels == 3;
		for (int c = 0; correct && c < 3; ++c) {
			const float expected = (pixels[c] / 255.f + 0.25f) * (monoFirst ? -1.f : 1.f);
			correct = near(view.c[c][42], expected);
		}
		check(correct, "Native keeps unequal RGB channels and broadcasts mono in either operand");
	}
	videoExternalFrameRelease(rgbSlot);

	const std::array<float, 6> absentA {-0.25f, 0.25f, 0.f, 0.25f, -0.25f, 0.f};
	const std::array<float, 6> absentB {-0.25f, -0.25f, -0.25f, 0.25f, -0.25f, 0.f};
	for (bool openA : {false, true}) {
		for (size_t mode = 0; mode < absentA.size(); ++mode) {
			VideoArithmeticParams p;
			p.mode = static_cast<VideoArithmeticMode>(mode);
			p.aBus = openA ? 0 : mono.id();
			p.bBus = openA ? mono.id() : 0;
			videoBusPublishArithmetic(operation.id(), p);
			r.beginPass();
			check(r.renderSignalInPass(operation.id(), SignalRead::Native, 8, 8, view) == Status::Ok &&
				view.c[0][42] == (openA ? absentA : absentB)[mode], "all six modes use the documented absent operand values");
		}
	}
	const float inf = std::numeric_limits<float>::infinity();
	const float nan = std::numeric_limits<float>::quiet_NaN();
	const float past = std::nextafter(kSignalLimit, inf);
	for (const auto& sample : {std::pair{nan, 0.f}, {inf, 1024.f}, {-inf, -1024.f},
		{1024.f, 1024.f}, {-1024.f, -1024.f}, {past, 1024.f}, {-past, -1024.f}}) {
		const auto isExpected = [expected = sample.second](float v) { return v == expected; };
		VideoArithmeticParams p;
		p.offset = sample.first;
		videoBusPublishArithmetic(operation.id(), p);
		r.beginPass();
		check(r.renderSignalInPass(operation.id(), SignalRead::Native, 8, 8, view) == Status::Ok &&
			std::all_of(view.c[0], view.c[0] + 64, isExpected),
			"the optimized pixel loop contains NaN, both infinities and values at or just beyond the rail");
	}
	VideoArithmeticParams p;
	p.aBus = mono.id();
	p.gamma = 0.5f;
	videoBusPublishArithmetic(operation.id(), p);
	r.beginPass();
	check(r.renderSignalInPass(operation.id(), SignalRead::Native, 8, 8, view) == Status::Ok &&
		view.c[0][42] == -0.5f, "fractional gamma on a negative value keeps its sign");
}

int shapesAcceleratorCalls = 0;
bool countShapesAcceleration(VideoFrame&, int, int, const ShapesParams&, bool) {
	++shapesAcceleratorCalls;
	return false;
}

void shapesCoordinates() {
	VideoBusOwner shape, coord, middle, delay;
	VideoOutputTaps taps;
	CoordinateParams cp;
	cp.wantedOutputs = 3;
	videoBusPublishCoordinate(coord.id(), cp);
	const int y = static_cast<int>(taps.publish(1, coord.id(), true));
	VideoGraphRenderer r;
	VideoFrame plain, warped;
	int worst = 0;
	float worstFloatSimple = 0.f;
	float worstFloatBusy = 0.f;
	for (bool busy : {false, true}) {
		ShapesParams p;
		if (busy) {
			p.sides = 5.3f;
			p.copies = 5;
			p.repeat = 3;
			p.round = 0.3f;
			p.melt = 0.45f;
		}
		for (bool precise : {false, true}) {
			r.setFullPrecision(precise);
			videoBusPublishShapes(shape.id(), p);
			r.beginPass();
			const auto plainStatus = r.renderBusInPass(shape.id(), 320, 240, plain, precise);
			auto identity = p;
			identity.coordXBus = coord.id();
			identity.coordYBus = y;
			videoBusPublishShapes(shape.id(), identity);
			r.beginPass();
			const auto warpStatus = r.renderBusInPass(shape.id(), 320, 240, warped, precise);
			check(plainStatus == Status::Ok && warpStatus == Status::Ok && plain.size() == warped.size(),
				"both ordinary and identity-coordinate Shapes draw");
			for (size_t i = 0; i < std::min(plain.size(), warped.size()); ++i) {
				worst = std::max(worst, std::abs(static_cast<int>(plain[i]) - warped[i]));
			}
			if (precise) {
				check(plain.precise.size() == plain.size() && warped.precise.size() == warped.size(),
					"full-precision identity Shapes retains float planes for both paths");
				float& worstFloat = busy ? worstFloatBusy : worstFloatSimple;
				for (size_t i = 0; i < std::min(plain.precise.size(), warped.precise.size()); ++i) {
					worstFloat = std::max(worstFloat, std::abs(plain.precise[i] - warped.precise[i]));
				}
			}
		}
	}
	std::printf("Shapes identity worst byte difference: %d; float diff (0..255): simple=%.6g busy=%.6g\n",
		worst, worstFloatSimple, worstFloatBusy);
	check(worst <= 1, "identity matches regular Shapes within one grey level");
	check(worstFloatSimple <= 1e-3f && worstFloatBusy <= 0.5f,
		"identity float plane matches ordinary CPU Shapes within 0.001 level (simple) and 0.5 level (tabulated busy)");

	setShapesAccelerator(countShapesAcceleration);
	r.setFullPrecision(false);
	r.beginPass();
	r.renderBusInPass(shape.id(), 32, 32, warped);
	check(shapesAcceleratorCalls == 0, "coordinate Shapes bypasses the accelerator");
	ShapesParams self;
	self.coordXBus = shape.id();
	videoBusPublishShapes(shape.id(), self);
	r.beginPass();
	r.renderBusInPass(shape.id(), 32, 32, warped);
	check(shapesAcceleratorCalls == 1, "a direct self-patch is open and keeps the legacy accelerator path");
	setShapesAccelerator(nullptr);

	r.setFullPrecision(false);
	ShapesParams p;
	p.coordXBus = coord.id();
	p.coordYBus = y;
	p.round = 1.f;
	p.x = 0.125f;
	p.y = -0.125f;
	p.size = 0.10f;
	p.matte = 1;
	cp.scaleX = cp.scaleY = 2.f;
	cp.offsetX = 0.05f;
	cp.offsetY = -0.05f;
	cp.rotate = 0.25f;
	cp.mirrorX = true;
	videoBusPublishCoordinate(coord.id(), cp);
	videoBusPublishShapes(shape.id(), p);
	r.beginPass();
	auto pixel = [&](int x, int row) { return warped[(static_cast<size_t>(row) * 100 + x) * 4]; };
	check(r.renderBusInPass(shape.id(), 100, 100, warped) == Status::Ok &&
		pixel(79, 19) == 255 && pixel(79, 69) == 255 && pixel(55, 45) == 0,
		"the feature doubles about centre, mirrors left, turns counter-clockwise and moves right and up");

	VideoArithmeticParams position;
	position.offset = 0.625f;
	videoBusPublishArithmetic(middle.id(), position);
	p.coordXBus = middle.id();
	p.coordYBus = 0;
	videoBusPublishShapes(shape.id(), p);
	r.beginPass();
	check(r.renderBusInPass(shape.id(), 100, 100, warped) == Status::Ok &&
		pixel(1, 62) == 255 && pixel(98, 62) == 255 && pixel(1, 10) == 0,
		"patching X alone repeats the feature horizontally and Y follows the raster");
	auto edge = p;
	edge.x = 0.5f;
	edge.y = 0.f;
	edge.size = 0.26f;
	edge.sides = 5.3f;
	edge.aspect = 1.4f;
	edge.copies = 5;
	edge.ring = 0.1f;
	edge.melt = 0.4f;
	videoBusPublishShapes(shape.id(), edge);
	position.offset = 1.f;
	videoBusPublishArithmetic(middle.id(), position);
	r.beginPass();
	check(r.renderBusInPass(shape.id(), 320, 240, warped) == Status::Ok && warped[(120 * 320 + 160) * 4] == 255,
		"a busy shape placed on the right edge lights a sample at X = 1");
	position.offset = 4.f;
	videoBusPublishArithmetic(middle.id(), position);
	r.beginPass();
	check(r.renderBusInPass(shape.id(), 320, 240, warped) == Status::Ok && warped[(120 * 320 + 160) * 4] == 0,
		"far off-frame X shades outside the shape instead of clamping to the lit edge");

	videoBusPublishShapes(shape.id(), p);
	videoBusPublishRotator(middle.id(), shape.id(), {});
	r.beginPass();
	check(r.renderBusInPass(shape.id(), 100, 100, warped) == Status::Cycle, "Shapes follows its coordinate dependencies for cycles");
	const int slot = frameRingAllocateSlot();
	videoBusPublishFrameDelay(delay.id(), middle.id(), {slot, 1, 0, 1});
	p.coordXBus = delay.id();
	videoBusPublishShapes(shape.id(), p);
	r.beginPass();
	check(r.renderBusInPass(shape.id(), 100, 100, warped) == Status::Ok && frameRingIsStored(slot, 1),
		"a Frame Delay breaks a Shapes coordinate cycle");
	frameRingReleaseSlot(slot);
}

double waveReference(double pos, double knob) {
	pos -= std::floor(pos);
	const double tri = 2.0 * std::min(pos, 1.0 - pos);
	const double waves[] = {pos, tri, (1.0 - std::cos(6.283185307179586 * pos)) / 2.0,
		std::clamp(4.0 * tri - 1.5, 0.0, 1.0)};
	const int segment = std::min(2, static_cast<int>(knob * 3.0));
	const double fraction = knob * 3.0 - segment;
	return waves[segment] * (1.0 - fraction) + waves[segment + 1] * fraction;
}

void rampsCoordinatesAndTaps() {
	VideoBusOwner ramps, coord, mod;
	VideoOutputTaps taps, coordTaps;
	std::array<int, 4> bus;
	for (int i = 0; i < 4; ++i) bus[i] = static_cast<int>(taps.publish(i + 1, ramps.id(), true));
	const int yBus = static_cast<int>(coordTaps.publish(1, coord.id(), true));
	VideoGraphRenderer r;
	constexpr int w = 64, h = 32;
	SignalView view;
	VideoFrame picture, reference;
	RampsParams p;
	videoBusPublishRamps(ramps.id(), p);
	r.beginPass();
	check(r.renderBusInPass(ramps.id(), w, h, reference) == Status::Ok &&
		!VideoGraphRendererTestAccess::hasStore(r, ramps.id()), "an ordinary Ramps read allocates no signal store");

	p.wantedOutputs = 0x1e;
	p.coordXBus = coord.id();
	videoBusPublishCoordinate(coord.id(), {});
	videoBusPublishRamps(ramps.id(), p);
	r.setFullPrecision(true);
	r.beginPass();
	bool identity = r.renderSignalInPass(bus[0], SignalRead::Luma, w, h, view) == Status::Ok
		&& r.renderBusInPass(ramps.id(), w, h, picture, true) == Status::Ok;
	for (int i = 0; identity && i < w * h; ++i) {
		const float x = (i % w + 0.5f) / w;
		identity = view.c[0][i] == x && picture.precise[i * 4] == 255.f * x;
	}
	check(identity, "coordinate Ramps and A OUT agree exactly with a pixel-centre horizontal ramp");

	CoordinateParams turn;
	turn.rotate = 0.25f;
	turn.wantedOutputs = 3;
	videoBusPublishCoordinate(coord.id(), turn);
	p.coordYBus = yBus;
	p.axisA = 2;
	p.freqA = 0.5f;
	p.axisB = 3;
	p.mix = 1;
	p.modBusId = mod.id();
	p.modAmount = 0.125f;
	VideoArithmeticParams white;
	white.offset = 1.5f;
	videoBusPublishArithmetic(mod.id(), white);
	videoBusPublishRamps(ramps.id(), p);

	r.beginPass();
	std::array<SignalView, 4> out;
	bool gotAll = true;
	for (int i : {3, 1, 0, 2}) {
		gotAll &= r.renderSignalInPass(bus[i], SignalRead::Native, w, h, out[i]) == Status::Ok;
	}
	gotAll &= r.renderBusInPass(bus[2], w, h, picture) == Status::Ok;
	check(gotAll && r.busRenderCount(ramps.id()) == 1, "four wanted taps in arbitrary order share one evaluation across roots");
	bool polar = gotAll && r.renderBusInPass(ramps.id(), w, h, picture, true) == Status::Ok;
	for (int row = 0; polar && row < h; ++row) {
		for (int col = 0; polar && col < w; ++col) {
			const double dx = col + 0.5 - w * 0.5;
			const double dy = row + 0.5 - h * 0.5;
			const double radius = std::hypot(dx, dy) / h;
			const double angle = std::atan2(dx, -dy) / 6.283185307179586;
			const size_t i = row * w + col;
			const float a = waveReference(radius + 0.125, 0.0);
			const float b = waveReference(angle, 0.0);
			polar = near(out[0].c[0][i], a) && near(out[1].c[0][i], b)
				&& near(picture.precise[i * 4] / 255.f, (a + b) * 0.5f);
		}
	}
	check(polar, "rotated radial and angular coordinates match the aspect-correct map, with clipped MOD IN on A");

	r.setFullPrecision(false);
	p = {};
	p.wantedOutputs = 0x1e;
	for (float knob : {0.f, 0.18f, 1.f / 3.f, 0.52f, 2.f / 3.f, 0.81f, 1.f}) {
		p.waveA = p.waveB = knob;
		videoBusPublishRamps(ramps.id(), p);
		r.beginPass();
		bool good = true;
		for (int i = 0; i < 4; ++i) {
			good &= r.renderSignalInPass(bus[i], SignalRead::Native, w, h, out[i]) == Status::Ok && out[i].channels == 1;
		}
		bool positive = false, negative = false, aboveWhite = false;
		for (int i = 0; good && i < w * h; ++i) {
			const float a = waveReference((i % w + 0.5) / w, knob);
			const float b = waveReference((i / w + 0.5) / h, knob);
			const float sum = out[2].c[0][i], diff = out[3].c[0][i];
			good = near(out[0].c[0][i], a) && near(out[1].c[0][i], b)
				&& near(sum, a + b) && near(diff, a - b) && sum >= 0.f && sum <= 2.f && std::abs(diff) <= 1.f;
			positive |= diff > 0.f;
			negative |= diff < 0.f;
			aboveWhite |= sum > 1.f;
		}
		check(good && positive && negative && aboveWhite, "each Ramps wave and morph agrees with an independent per-pixel reference");
	}

	p = {};
	p.wantedOutputs = 0x1e;
	auto changed = p;
	changed.phaseA = 0.5f;
	for (bool tapFirst : {false, true}) {
		videoBusPublishRamps(ramps.id(), p);
		r.beginPass();
		if (tapFirst) {
			check(r.renderSignalInPass(bus[0], SignalRead::Native, w, h, view) == Status::Ok, "read A first");
			videoBusPublishRamps(ramps.id(), changed);
			check(r.renderBusInPass(ramps.id(), w, h, picture) == Status::Ok, "read BUS after republishing");
		}
		else {
			check(r.renderBusInPass(ramps.id(), w, h, picture) == Status::Ok, "read BUS first");
			videoBusPublishRamps(ramps.id(), changed);
			check(r.renderSignalInPass(bus[0], SignalRead::Native, w, h, view) == Status::Ok, "read A after republishing");
		}
		check(picture == reference && view.channels && view.c[0][0] == 0.5f / w,
			"BUS keeps its legacy pixels and the taps see the same pre-publication controls");
	}

	p.modBusId = mod.id();
	p.modAmount = 0.125f;
	p.wantedOutputs = 0;
	videoBusPublishRamps(ramps.id(), p);
	r.beginPass();
	check(r.renderBusInPass(ramps.id(), w, h, reference) == Status::Ok, "read the legacy modulated BUS");
	p.wantedOutputs = 0x1e;
	videoBusPublishRamps(ramps.id(), p);
	r.beginPass();
	check(r.renderSignalInPass(bus[3], SignalRead::Luma, w, h, view) == Status::Ok &&
		r.renderBusInPass(ramps.id(), w, h, picture) == Status::Ok && picture == reference,
		"the modulated BUS keeps its bytes when the taps also read that modulation");
}

void signedDelayLoop() {
	VideoBusOwner arithmeticBus, delay;
	const int slot = frameRingAllocateSlot();
	VideoGraphRenderer r;
	int reset = 0;
	for (const auto& [gain, seed] : {std::pair{0.9f, -0.5f}, {1.1f, -0.5f}, {1.1f, 0.5f}}) {
		++reset;
		VideoArithmeticParams loop;
		loop.aBus = delay.id();
		loop.gain = gain;
		loop.offset = seed;
		float expected = 0.f;
		bool correct = true;
		const int ticks = gain < 1.f ? 460 : 180;
		for (int tick = 1; tick <= ticks; ++tick) {
			videoBusPublishFrameDelay(delay.id(), arithmeticBus.id(), {slot, tick, reset, 1});
			videoBusPublishArithmetic(arithmeticBus.id(), loop);
			r.beginPass();
			SignalView view;
			correct &= r.renderSignalInPass(delay.id(), SignalRead::Native, 2, 2, view) == Status::Ok && view.fromSignal;
			if (!correct) break;
			const float observed = view.c[0][0];
			correct &= expected == 0.f ? observed == 0.f : std::abs(observed / expected - 1.f) < 0.00003f;
			expected = std::clamp(loop.gain * expected + loop.offset, -1024.f, 1024.f);
			if (std::abs(expected) < 1e-20f) expected = 0.f;
			loop.offset = 0.f;
		}
		check(correct && expected == (gain < 1.f ? 0.f : std::copysign(1024.f, seed)),
			gain < 1.f ? "signed delay decays as 0.9^n and reaches exact zero" : "signed delay saturates at the rail and remains finite");
	}
	frameRingReleaseSlot(slot);
}

void concurrentSignedHistory() {
	constexpr int w = 97, h = 9, count = w * h;
	const int slot = frameRingAllocateSlot();
	frameRingSetCapacity(slot, 4);
	std::atomic<bool> done {false};
	std::atomic<bool> good {true};
	std::atomic<unsigned> reads {0};
	std::thread reader([&] {
		while (!done.load()) {
			auto frame = frameRingReadShared(slot, 0);
			if (!frame) continue;
			if (frame->signal.channels != 3 || frame->signal.v.size() != count * 3u) {
				good.store(false);
				continue;
			}
			++reads;
			const float value = static_cast<float>(frame->frameCounter);
			for (int c = 0; c < 3; ++c) {
				for (int i = 0; i < count; ++i) {
					if (frame->signal.plane(c)[i] != value * (c - 1)) good.store(false);
				}
			}
		}
	});
	std::array<float, count> below, middle {}, above;
	for (int tick = 1; tick < 320; ++tick) {
		below.fill(-static_cast<float>(tick));
		above.fill(static_cast<float>(tick));
		SignalView source {{below.data(), middle.data(), above.data()}, 3, true, count};
		frameRingPushDelaySignal(slot, 0, tick, 3, source, w, h);
		if (tick == 1 && frameRingIsStored(slot, tick)) {
			while (!reads.load() && good.load()) std::this_thread::yield();
		}
	}
	done.store(true);
	reader.join();
	check(good.load() && reads.load() && frameRingIsStored(slot, 319) && frameRingCount(slot) == 4,
		"concurrent readers see whole immutable signed frames while buffers are reused");
	frameRingReleaseSlot(slot);
}

uint64_t serviceTick = 0;
uint64_t testTick() { return serviceTick; }
double testTime() { return serviceTick / 60.0; }

struct BatchNode {
	VideoBusNodeType type;
	int outputs;
	int inputs;
	ComponentSource source = ComponentSource::Picture;

	void publish(int id, uint32_t wanted, const std::array<int, 3>& bus = {}, bool change = false) const {
		switch (type) {
			case VideoBusNodeType::ColorComponents: {
				ColorComponentsParams p;
				p.wantedOutputs = wanted;
				p.source = source;
				if (source == ComponentSource::Picture) p.pictureBus = bus[0];
				else if (source == ComponentSource::RGB) std::copy(bus.begin(), bus.end(), p.rgbBus);
				else std::copy(bus.begin(), bus.end(), p.componentBus);
				p.chroma = change ? ChromaFormat::Axes : ChromaFormat::Signed;
				videoBusPublishColorComponents(id, p);
				break;
			}
			case VideoBusNodeType::MatrixMixer: {
				MatrixMixerParams p;
				p.wantedOutputs = wanted;
				std::copy(bus.begin(), bus.end(), p.inputBus);
				if (change) p.offset[1] = 0.25f;
				videoBusPublishMatrixMixer(id, p);
				break;
			}
			case VideoBusNodeType::BandSeparator: {
				BandSeparatorParams p;
				p.wantedOutputs = wanted;
				p.inputBus = bus[0];
				p.output = change ? BandOutput::Mask : BandOutput::Picture;
				videoBusPublishBandSeparator(id, p);
				break;
			}
			case VideoBusNodeType::ChromaKeyer: {
				ChromaKeyerParams p;
				p.wantedOutputs = wanted;
				p.frontBus = bus[0];
				p.backBus = bus[1];
				p.invert = change;
				videoBusPublishChromaKeyer(id, p);
				break;
			}
			default: std::abort();
		}
	}
};

constexpr BatchNode batchNodes[] {
	{VideoBusNodeType::ColorComponents, 7, 1, ComponentSource::Picture},
	{VideoBusNodeType::ColorComponents, 7, 3, ComponentSource::RGB},
	{VideoBusNodeType::ColorComponents, 7, 3, ComponentSource::Luma},
	{VideoBusNodeType::MatrixMixer, 3, 3, ComponentSource::Picture},
	{VideoBusNodeType::BandSeparator, 3, 1, ComponentSource::Picture},
	{VideoBusNodeType::ChromaKeyer, 2, 2, ComponentSource::Picture}
};

struct Sample {
	int channels = 0;
	std::array<float, 3> rgb {};

	bool operator==(const Sample& other) const { return channels == other.channels && rgb == other.rgb; }
};

Sample batchSample(VideoGraphRenderer& r, int bus) {
	SignalView result;
	if (r.renderSignalInPass(bus, SignalRead::Native, 8, 8, result) != Status::Ok || !result.fromSignal) return {};
	return {result.channels, {result.c[0][0], result.c[1][0], result.c[2][0]}};
}

void batchConstant(int bus, float value) {
	VideoArithmeticParams p;
	p.offset = value;
	videoBusPublishArithmetic(bus, p);
}

void batchSignalRoutes() {
	for (const auto& spec : batchNodes) {
		VideoBusOwner owner, source, lateSource, rgb;
		VideoOutputTaps taps;
		const int id = owner.id();
		std::array<int, kMaxSignalOutputs> routes {id};
		for (int output = 1; output < spec.outputs; ++output)
			routes[output] = static_cast<int>(taps.publish(output, id, true));
		const uint32_t mask = (1u << spec.outputs) - 1;
		ColorComponentsParams rgbSource;
		rgbSource.source = ComponentSource::RGB;
		rgbSource.rgbBus[0] = source.id();
		rgbSource.rgbBus[1] = lateSource.id();
		videoBusPublishColorComponents(rgb.id(), rgbSource);
		for (int sourceBus : {source.id(), rgb.id()}) {
			const std::array<int, 3> inputs {sourceBus, lateSource.id(), 0};
			batchConstant(source.id(), -0.25f);
			videoBusClear(lateSource.id());
			spec.publish(id, mask, inputs);
			VideoGraphRenderer r;
			r.beginPass();
			std::array<Sample, kMaxSignalOutputs> original;
			for (int out = 0; out < spec.outputs; ++out) original[out] = batchSample(r, routes[out]);
			check(r.busRenderCount(id) == 1 && original[0].channels > 0, "batch owner draws the connected group once");

			for (bool precise : {false, true}) {
				r.setFullPrecision(precise);
				for (int first = spec.outputs; first > 0; --first) {
					const int start = first % spec.outputs;
					spec.publish(id, mask, inputs);
					r.beginPass();
					for (int i = 0; i < spec.outputs; ++i) {
						const int out = (start + i) % spec.outputs;
						VideoFrame picture;
						const auto before = i % 2 ? Sample{} : batchSample(r, routes[out]);
						const auto status = r.renderBusInPass(routes[out], 8, 8, picture, precise);
						const auto after = batchSample(r, routes[out]);
						check(status == Status::Ok && picture.count() == 256 && after == original[out] &&
							(i % 2 || before == after), "ordinary and signed reads preserve every batch output in either order");
						if (status == Status::Ok && picture.count() == 256) {
							check(picture.precise.size() == (precise ? 256u : 0u), "batch picture retains float values when requested");
							for (int c = 0; c < 4; ++c) {
								const float value = c < 3 ? std::clamp(original[out].rgb[c], 0.f, 1.f) * 255.f : 255.f;
								check(picture[c] == std::floor(value + 0.5f), "ordinary batch read clips RGB and adds opaque alpha");
								if (!picture.precise.empty())
									check(near(picture.precise[c], value, 2e-5f), "batch float picture keeps the clipped fractional value");
							}
						}
						if (out) check(r.busRenderCount(routes[out]) == 0, "batch tap never draws independently");
					}
					check(r.busRenderCount(id) == 1, "rotating root order keeps one batch evaluation");
				}
			}

			const int last = spec.outputs - 1;
			spec.publish(id, 1u << last, inputs);
			r.beginPass();
			check(batchSample(r, routes[last]) == original[last], "batch tap renders without reading the primary");
			batchConstant(source.id(), 0.8f);
			batchConstant(lateSource.id(), 0.5f);
			spec.publish(id, mask, {lateSource.id(), source.id(), source.id()}, true);
			r.beginPass();
			const auto next = batchSample(r, id);
			check(next.channels > 0 && !(next == original[0]), "batch changes become visible on the next pass");

			batchConstant(source.id(), -0.25f);
			videoBusClear(lateSource.id());
			spec.publish(id, 1u << last, inputs);
			VideoGraphRenderer lazy;
			lazy.beginPass();
			check(batchSample(lazy, routes[last]) == original[last], "unconnected siblings begin with no allocation");
			for (int out = 0; out < last; ++out)
				check(VideoGraphRendererTestAccess::capacity(lazy, id, out) == 0, "unread batch plane remains unallocated");
			batchConstant(source.id(), 0.85f);
			batchConstant(lateSource.id(), 0.95f);
			spec.publish(id, mask, {lateSource.id(), source.id(), lateSource.id()}, true);
			for (int out = 0; out < last; ++out)
				check(batchSample(lazy, routes[out]) == original[out], "late batch sibling keeps original controls and present or absent operands");
			for (int i = 0; i < 119; ++i) lazy.beginPass();
			check(VideoGraphRendererTestAccess::hasStore(lazy, id), "batch output remains available for 119 idle passes");
			lazy.beginPass();
			check(!VideoGraphRendererTestAccess::hasStore(lazy, id), "batch output planes expire on the 120th idle pass");
		}

		VideoGraphRenderer r;
		spec.publish(id, mask);
		r.beginPass();
		std::array<Sample, kMaxSignalOutputs> absent;
		for (int out = 0; out < spec.outputs; ++out) absent[out] = batchSample(r, routes[out]);
		for (int first = 0; first < spec.outputs; ++first) {
			for (int input = 0; input < spec.inputs; ++input) {
				std::array<int, 3> bus {};
				bus[input] = routes[first];
				spec.publish(id, mask, bus);
				r.beginPass();
				for (int offset = 0; offset < spec.outputs; ++offset) {
					const int out = (first + offset) % spec.outputs;
					check(batchSample(r, routes[out]) == absent[out], "cached and fresh direct returns use the batch input default");
				}
			}
		}
	}
}

void batchGraphLimits() {
	for (const auto& spec : batchNodes) {
		VideoBusOwner owner, through, delay;
		VideoOutputTaps taps;
		const int last = spec.outputs - 1;
		const int tap = static_cast<int>(taps.publish(last, owner.id(), true));
		std::array<int, 3> inputs {};
		const int input = spec.type == VideoBusNodeType::MatrixMixer ? 1 : 0;
		inputs[input] = through.id();
		spec.publish(owner.id(), 0, inputs);
		VideoArithmeticParams p;
		p.aBus = tap;
		p.offset = -0.5f;
		videoBusPublishArithmetic(through.id(), p);
		VideoGraphRenderer r;
		r.beginPass();
		SignalView signal;
		check(r.renderSignalInPass(tap, SignalRead::Native, 8, 8, signal) == Status::Cycle,
			"batch feedback through another module is a cycle");

		const int slot = frameRingAllocateSlot();
		inputs[input] = delay.id();
		spec.publish(owner.id(), 0, inputs);
		videoBusPublishFrameDelay(delay.id(), through.id(), {slot, 1, 0, 1});
		r.beginPass();
		check(r.renderSignalInPass(tap, SignalRead::Native, 8, 8, signal) == Status::Ok,
			"batch feedback can traverse a Frame Delay");
		videoBusPublishFrameDelay(delay.id(), through.id(), {slot, 2, 0, 1});
		r.beginPass();
		const auto sample = batchSample(r, delay.id());
		check(sample.channels > 0 && sample.rgb[0] < 0.f, "batch loop stores signed delay history");
		frameRingReleaseSlot(slot);

		spec.publish(owner.id(), 0);
		std::array<VideoBusOwner, 17> chain;
		for (size_t i = 0; i < chain.size(); ++i) {
			p.aBus = i ? chain[i - 1].id() : tap;
			videoBusPublishArithmetic(chain[i].id(), p);
		}
		for (bool cached : {false, true}) {
			for (int depth : {16, 17}) {
				r.beginPass();
				if (cached) check(batchSample(r, tap).channels > 0, "batch depth test primes the tap");
				const auto status = r.renderSignalInPass(chain[depth - 1].id(), SignalRead::Native, 8, 8, signal);
				check(status == (depth == 16 ? Status::Ok : Status::Cycle),
					"batch tap is one owner level within the same cached and fresh depth limit");
			}
		}
	}
}

void componentAssemblyAndBands() {
	VideoBusOwner input, level, red, green, blue, split, matrix, separator;
	VideoOutputTaps componentTaps, bandTaps;
	const int axisBlue = static_cast<int>(componentTaps.publish(5, split.id(), true));
	const int dark = static_cast<int>(bandTaps.publish(1, separator.id(), true));
	const int light = static_cast<int>(bandTaps.publish(2, separator.id(), true));
	batchConstant(red.id(), 0.2f);
	batchConstant(green.id(), 0.4f);
	batchConstant(blue.id(), 0.8f);
	batchConstant(level.id(), -0.25f);
	ColorComponentsParams p;
	p.source = ComponentSource::RGB;
	p.rgbBus[0] = red.id();
	p.rgbBus[1] = green.id();
	p.rgbBus[2] = blue.id();
	videoBusPublishColorComponents(input.id(), p);
	p = {};
	p.source = ComponentSource::RGB;
	p.rgbBus[0] = input.id();
	videoBusPublishColorComponents(split.id(), p);
	VideoGraphRenderer r;
	r.beginPass();
	auto sample = batchSample(r, split.id());
	check(sample.channels == 3 && near(sample.rgb[0], 0.38636f) && sample.rgb[1] == 0.f && sample.rgb[2] == 0.f,
		"an RGB picture in a component jack contributes its Rec. 709 luma");

	p = {};
	p.source = ComponentSource::Luma;
	p.chroma = ChromaFormat::Axes;
	p.componentBus[0] = level.id();
	p.componentBus[1] = axisBlue;
	p.componentBus[2] = split.id();
	videoBusPublishColorComponents(split.id(), p);
	r.beginPass();
	sample = batchSample(r, split.id());
	check(sample.channels == 3 && sample.rgb == std::array<float, 3>{-0.25f, -0.25f, -0.25f} &&
		batchSample(r, axisBlue).rgb[0] == 0.5f, "open or self-patched Axes chroma is neutral for signed luma");
	p.chroma = ChromaFormat::Signed;
	p.componentBus[1] = red.id();
	batchConstant(red.id(), kSignalLimit);
	videoBusPublishColorComponents(split.id(), p);
	r.beginPass();
	const auto railed = batchSample(r, split.id());
	const auto difference = batchSample(r, axisBlue);
	check(railed.rgb[2] == kSignalLimit && near(difference.rgb[0], colorDifferences(railed.rgb).blue, 0.0001f),
		"railed luma reconstruction reports the differences of its stored RGB");

	batchConstant(red.id(), 0.2f);
	MatrixMixerParams mix;
	mix.inputBus[0] = input.id();
	mix.inputBus[1] = level.id();
	mix.weight[0][1] = 1.f;
	videoBusPublishMatrixMixer(matrix.id(), mix);
	r.beginPass();
	sample = batchSample(r, matrix.id());
	check(sample.channels == 3 && near(sample.rgb[0], -0.05f) && near(sample.rgb[1], 0.15f) &&
		near(sample.rgb[2], 0.55f), "matrix broadcasts a signed mono operand across the RGB channels");

	BandSeparatorParams bands;
	bands.inputBus = matrix.id();
	bands.wantedOutputs = 7;
	bands.low = 0.23f;
	bands.high = 0.19f;
	bands.softness = 0.35f;
	videoBusPublishBandSeparator(separator.id(), bands);
	mix = {};
	mix.inputBus[0] = dark;
	mix.inputBus[1] = separator.id();
	mix.inputBus[2] = light;
	mix.weight[0][1] = mix.weight[0][2] = 1.f;
	videoBusPublishMatrixMixer(split.id(), mix);
	r.beginPass();
	const auto restored = batchSample(r, split.id());
	for (int c = 0; c < 3; ++c)
		check(restored.channels == 3 && near(sample.rgb[c], restored.rgb[c]),
			"matrix reassembles all signed RGB channels from overlapping picture bands");
	bands.output = BandOutput::Mask;
	bands.inputBus = 0;
	videoBusPublishBandSeparator(separator.id(), bands);
	r.beginPass();
	check(batchSample(r, dark).rgb[0] == 0.f, "an absent band input gives an empty dark mask");
	bands.inputBus = level.id();
	batchConstant(level.id(), 0.f);
	videoBusPublishBandSeparator(separator.id(), bands);
	r.beginPass();
	check(batchSample(r, dark).rgb[0] == 1.f, "a supplied black signal gives a full dark mask");

	// Color Components: Luma + Signed with absent chroma (positive and signed luma).
	{
		VideoBusOwner cc, lumaIn;
		VideoOutputTaps ccTaps;
		const int cbTap = static_cast<int>(ccTaps.publish(5, cc.id(), true));
		const int crTap = static_cast<int>(ccTaps.publish(6, cc.id(), true));
		ColorComponentsParams lp;
		lp.source = ComponentSource::Luma;
		lp.chroma = ChromaFormat::Signed;
		lp.componentBus[0] = lumaIn.id();
		lp.wantedOutputs = 0x7fu;
		for (float y : {0.7f, -0.35f}) {
			batchConstant(lumaIn.id(), y);
			videoBusPublishColorComponents(cc.id(), lp);
			r.beginPass();
			const auto bus = batchSample(r, cc.id());
			check(bus.channels == 3 && bus.rgb == std::array<float, 3>{y, y, y} &&
				batchSample(r, cbTap).rgb[0] == 0.f && batchSample(r, crTap).rgb[0] == 0.f,
				"Luma + Signed with absent chroma produces neutral grey at the supplied luma");
		}
	}

	// Color Components: late-sibling case "LUMA read first, both chroma inputs republished, then BUS".
	{
		VideoBusOwner cc, lumaIn, cbIn, crIn;
		VideoOutputTaps ccTaps;
		const int lumaTap = static_cast<int>(ccTaps.publish(4, cc.id(), true));
		ColorComponentsParams lp;
		lp.source = ComponentSource::Luma;
		lp.chroma = ChromaFormat::Signed;
		lp.componentBus[0] = lumaIn.id();
		lp.componentBus[1] = cbIn.id();
		lp.componentBus[2] = crIn.id();
		lp.wantedOutputs = 1u << 4;

		// Case A: both chroma inputs initially present, then republished before BUS is read.
		batchConstant(lumaIn.id(), 0.4f);
		batchConstant(cbIn.id(), 0.1f);
		batchConstant(crIn.id(), -0.2f);
		videoBusPublishColorComponents(cc.id(), lp);
		r.beginPass();
		check(near(batchSample(r, lumaTap).rgb[0], 0.4f), "Luma tap renders first");
		batchConstant(cbIn.id(), -0.35f);
		batchConstant(crIn.id(), 0.4f);
		const auto expectedPresent = colorFromDifferences({0.4f, 0.1f, -0.2f});
		const auto busPresent = batchSample(r, cc.id());
		check(busPresent.channels == 3 && near(busPresent.rgb[0], expectedPresent[0]) &&
			near(busPresent.rgb[1], expectedPresent[1]) && near(busPresent.rgb[2], expectedPresent[2]),
			"Color Components late BUS keeps originally resolved chroma after both chroma inputs republish");

		// Case B: both chroma inputs initially absent, then published before BUS is read.
		videoBusClear(cbIn.id());
		videoBusClear(crIn.id());
		videoBusPublishColorComponents(cc.id(), lp);
		r.beginPass();
		check(near(batchSample(r, lumaTap).rgb[0], 0.4f), "Luma tap renders first with absent chroma");
		batchConstant(cbIn.id(), 0.3f);
		batchConstant(crIn.id(), -0.25f);
		const auto busAbsent = batchSample(r, cc.id());
		check(busAbsent.channels == 3 && busAbsent.rgb == std::array<float, 3>{0.4f, 0.4f, 0.4f},
			"Color Components late BUS keeps absent chroma after both chroma inputs publish");
	}

	// Color Components: neutral grey stays neutral (and colours rotate cleanly) through Axes + Coordinate Processor at square, landscape and portrait sizes.
	{
		VideoBusOwner src, sp, coord, jn;
		std::array<VideoBusOwner, 3> ch;
		VideoOutputTaps spTaps, coordTaps;
		const int spLuma = static_cast<int>(spTaps.publish(4, sp.id(), true));
		const int spCb = static_cast<int>(spTaps.publish(5, sp.id(), true));
		const int spCr = static_cast<int>(spTaps.publish(6, sp.id(), true));
		const int coordY = static_cast<int>(coordTaps.publish(1, coord.id(), true));

		ColorComponentsParams srcRgb;
		srcRgb.source = ComponentSource::RGB;
		for (int i = 0; i < 3; ++i) srcRgb.rgbBus[i] = ch[i].id();
		videoBusPublishColorComponents(src.id(), srcRgb);

		ColorComponentsParams spParams;
		spParams.source = ComponentSource::Picture;
		spParams.chroma = ChromaFormat::Axes;
		spParams.pictureBus = src.id();
		spParams.wantedOutputs = (1u << 4) | (1u << 5) | (1u << 6);
		videoBusPublishColorComponents(sp.id(), spParams);

		ColorComponentsParams jnParams;
		jnParams.source = ComponentSource::Luma;
		jnParams.chroma = ChromaFormat::Axes;
		jnParams.componentBus[0] = spLuma;
		jnParams.componentBus[1] = coord.id();
		jnParams.componentBus[2] = coordY;
		jnParams.wantedOutputs = 1u;
		videoBusPublishColorComponents(jn.id(), jnParams);

		for (const auto [w, h] : {std::pair{32, 32}, {48, 36}, {36, 48}}) {
			for (float angle : {0.25f, 0.17f}) {
				CoordinateParams cp;
				cp.xBus = spCb;
				cp.yBus = spCr;
				cp.rotate = angle;
				cp.wantedOutputs = 3;
				videoBusPublishCoordinate(coord.id(), cp);
				for (float grey : {0.4f, -0.3f}) {
					for (int i = 0; i < 3; ++i) batchConstant(ch[i].id(), grey);
					r.beginPass();
					SignalView out;
					bool ok = r.renderSignalInPass(jn.id(), SignalRead::Native, w, h, out) == Status::Ok && out.channels == 3;
					for (size_t i = 0; ok && i < out.pixels; ++i) {
						ok &= near(out.c[0][i], grey) && near(out.c[1][i], grey) && near(out.c[2][i], grey) &&
							out.c[0][i] == out.c[1][i] && out.c[1][i] == out.c[2][i];
					}
					check(ok, "neutral grey stays exact neutral through Axes and Coordinate Processor rotation across frame aspects");
				}
			}
			CoordinateParams quarter;
			quarter.xBus = spCb;
			quarter.yBus = spCr;
			quarter.rotate = 0.25f;
			quarter.wantedOutputs = 3;
			videoBusPublishCoordinate(coord.id(), quarter);
			const std::array<float, 3> colour {0.2f, 0.4f, 0.8f};
			for (int i = 0; i < 3; ++i) batchConstant(ch[i].id(), colour[i]);
			r.beginPass();
			SignalView out;
			const auto status = r.renderSignalInPass(jn.id(), SignalRead::Native, w, h, out);
			const auto origDiff = colorDifferences(colour);
			const auto rotDiff = colorDifferences({out.c[0][0], out.c[1][0], out.c[2][0]});
			check(status == Status::Ok && near(rotDiff.luma, origDiff.luma, 1e-5f) &&
				near(rotDiff.blue, -origDiff.red, 1e-5f) && near(rotDiff.red, origDiff.blue, 1e-5f),
				"Axes quarter-turn through renderer gives (Cb', Cr') = (-Cr, Cb) at square, landscape and portrait sizes");
		}
	}

	// Matrix Mixer: identity preserves three unequal RGB inputs, all-open gives mono zero, zero-weight input still counts for channel count and cycles.
	{
		VideoBusOwner m;
		VideoOutputTaps mTaps;
		const int m2 = static_cast<int>(mTaps.publish(1, m.id(), true));
		const int m3 = static_cast<int>(mTaps.publish(2, m.id(), true));

		// All open -> one-channel zero outputs.
		MatrixMixerParams openParams;
		openParams.wantedOutputs = 7;
		videoBusPublishMatrixMixer(m.id(), openParams);
		r.beginPass();
		for (int out : {m.id(), m2, m3}) {
			const auto s = batchSample(r, out);
			check(s.channels == 1 && s.rgb[0] == 0.f, "Matrix Mixer with all open inputs yields one-channel zero");
		}

		// Identity preserves three unequal RGB inputs.
		std::array<VideoBusOwner, 3> rgbOwners;
		std::array<std::array<VideoBusOwner, 3>, 3> chOwners;
		const std::array<std::array<float, 3>, 3> expected {{
			{0.1f, -0.2f, 0.3f},
			{0.4f, 1.5f, -0.6f},
			{-0.7f, 0.8f, 0.9f}
		}};
		for (int idx = 0; idx < 3; ++idx) {
			ColorComponentsParams cp;
			cp.source = ComponentSource::RGB;
			for (int c = 0; c < 3; ++c) {
				batchConstant(chOwners[idx][c].id(), expected[idx][c]);
				cp.rgbBus[c] = chOwners[idx][c].id();
			}
			videoBusPublishColorComponents(rgbOwners[idx].id(), cp);
		}
		MatrixMixerParams idParams;
		idParams.wantedOutputs = 7;
		for (int idx = 0; idx < 3; ++idx) idParams.inputBus[idx] = rgbOwners[idx].id();
		videoBusPublishMatrixMixer(m.id(), idParams);
		r.beginPass();
		const int mOuts[] {m.id(), m2, m3};
		for (int idx = 0; idx < 3; ++idx) {
			const auto s = batchSample(r, mOuts[idx]);
			check(s.channels == 3 && near(s.rgb[0], expected[idx][0]) &&
				near(s.rgb[1], expected[idx][1]) && near(s.rgb[2], expected[idx][2]),
				"Matrix Mixer identity preserves three unequal signed RGB inputs");
		}

		// Connected RGB input with zero weight still determines 3-channel output.
		VideoBusOwner monoA, loopMid;
		batchConstant(monoA.id(), 0.5f);
		MatrixMixerParams zeroWeight;
		zeroWeight.wantedOutputs = 1;
		zeroWeight.inputBus[0] = monoA.id();
		zeroWeight.inputBus[1] = rgbOwners[0].id();
		zeroWeight.weight[0][0] = 1.f;
		zeroWeight.weight[0][1] = zeroWeight.weight[1][1] = zeroWeight.weight[2][1] = 0.f;
		videoBusPublishMatrixMixer(m.id(), zeroWeight);
		r.beginPass();
		const auto zwSample = batchSample(r, m.id());
		check(zwSample.channels == 3 && zwSample.rgb == std::array<float, 3>{0.5f, 0.5f, 0.5f},
			"Matrix Mixer connected RGB input with zero weight still counts for channel count");

		// Connected input with zero weight still counts for cycle detection.
		VideoArithmeticParams pass;
		pass.aBus = m.id();
		videoBusPublishArithmetic(loopMid.id(), pass);
		zeroWeight.inputBus[1] = loopMid.id();
		videoBusPublishMatrixMixer(m.id(), zeroWeight);
		r.beginPass();
		SignalView cycleView;
		check(r.renderSignalInPass(m.id(), SignalRead::Native, 8, 8, cycleView) == Status::Cycle,
			"Matrix Mixer connected input with zero weight still counts for cycle detection");
	}

	// Band Separator: pure primaries at default hard boundaries; mono -0.5 gives DARK -0.5 through renderer.
	{
		VideoBusOwner sep, prim, monoNeg;
		std::array<VideoBusOwner, 3> primCh;
		VideoOutputTaps sepTaps;
		const int sepDark = static_cast<int>(sepTaps.publish(1, sep.id(), true));
		const int sepLight = static_cast<int>(sepTaps.publish(2, sep.id(), true));
		ColorComponentsParams cp;
		cp.source = ComponentSource::RGB;
		for (int c = 0; c < 3; ++c) cp.rgbBus[c] = primCh[c].id();
		videoBusPublishColorComponents(prim.id(), cp);

		BandSeparatorParams hard;
		hard.inputBus = prim.id();
		hard.wantedOutputs = 7;
		hard.softness = 0.f; // default low = 1/3, high = 2/3
		for (int c = 0; c < 3; ++c) {
			for (int k = 0; k < 3; ++k) batchConstant(primCh[k].id(), k == c ? 1.f : 0.f);
			hard.output = BandOutput::Mask;
			videoBusPublishBandSeparator(sep.id(), hard);
			r.beginPass();
			const float expDark = c == 1 ? 0.f : 1.f;
			const float expLight = c == 1 ? 1.f : 0.f;
			check(batchSample(r, sepDark).rgb[0] == expDark && batchSample(r, sep.id()).rgb[0] == 0.f &&
				batchSample(r, sepLight).rgb[0] == expLight,
				"pure primaries at default hard band boundaries send green to LIGHT and red/blue to DARK (Mask)");

			hard.output = BandOutput::Picture;
			videoBusPublishBandSeparator(sep.id(), hard);
			r.beginPass();
			const std::array<float, 3> pure {c == 0 ? 1.f : 0.f, c == 1 ? 1.f : 0.f, c == 2 ? 1.f : 0.f};
			const std::array<float, 3> zero {0.f, 0.f, 0.f};
			check(batchSample(r, sepDark).rgb == (c == 1 ? zero : pure) &&
				batchSample(r, sep.id()).rgb == zero &&
				batchSample(r, sepLight).rgb == (c == 1 ? pure : zero),
				"pure primaries at default hard band boundaries send green to LIGHT and red/blue to DARK (Picture)");
		}

		batchConstant(monoNeg.id(), -0.5f);
		BandSeparatorParams negParams;
		negParams.inputBus = monoNeg.id();
		negParams.wantedOutputs = 7;
		videoBusPublishBandSeparator(sep.id(), negParams);
		r.beginPass();
		const auto darkNeg = batchSample(r, sepDark);
		check(darkNeg.channels == 1 && darkNeg.rgb[0] == -0.5f &&
			batchSample(r, sep.id()).rgb[0] == 0.f && batchSample(r, sepLight).rgb[0] == 0.f,
			"mono -0.5 gives DARK -0.5 through Band Separator in the renderer");
	}
}

void chromaMathAndColors() {
	check(near(chromaHueDistance(0.01f, 0.99f), 0.04f) && chromaHueDistance(0.5f, 0.f) == 1.f,
		"chroma hue distance crosses the turn seam and normalizes opposite hues to one");
	ChromaKeyerParams hard;
	hard.softness = 0.f;
	check(chromaSelection(hard.tolerance, hard) == 1.f &&
		chromaSelection(hard.tolerance + 0.001f, hard) == 0.f, "hard chroma tolerance includes the boundary");
	const float half = chromaSelection(chromaDominance({0.3f, 1.f, 0.1f}, 1.f, 1), ChromaKeyerParams{});
	check(near(half, 0.5f) && near(chromaComposite(0.3f, 0.f, half), 0.15f) &&
		near(chromaComposite(1.f, 0.f, half), 0.5f) && near(chromaComposite(0.1f, 1.f, half), 0.55f),
		"half-selected green and blue channels match the reference composite");
	VideoBusOwner key, front, back;
	std::array<VideoBusOwner, 3> channels;
	VideoOutputTaps taps;
	ChromaKeyerParams p;
	p.frontBus = front.id();
	p.backBus = back.id();
	p.wantedOutputs = 3;
	const int matte = static_cast<int>(taps.publish(1, key.id(), true));
	ColorComponentsParams rgb;
	rgb.source = ComponentSource::RGB;
	for (int i = 0; i < 3; ++i) rgb.rgbBus[i] = channels[i].id();
	videoBusPublishColorComponents(front.id(), rgb);
	VideoGraphRenderer renderer;
	auto foreground = [&](const std::array<float, 3>& values) {
		for (int i = 0; i < 3; ++i) batchConstant(channels[i].id(), values[i]);
	};
	auto render = [&](float expected) {
		videoBusPublishChromaKeyer(key.id(), p);
		renderer.beginPass();
		const auto out = batchSample(renderer, matte);
		check(out.channels == 1 && near(out.rgb[0], expected), "chroma graph produces the expected replacement matte");
	};
	struct Card { std::array<float, 3> rgb; float matte; };
	const std::array<float, 3> lumaCoeff {0.2126f, 0.7152f, 0.0722f};
	for (int mode = 0; mode < 3; ++mode) {
		p.mode = static_cast<ChromaKeyMode>(mode);
		const int c1 = (mode + 1) % 3, c2 = (mode + 2) % 3;
		auto make = [&](float primary, float first, float second) {
			std::array<float, 3> rgb {};
			rgb[mode] = primary;
			rgb[c1] = first;
			rgb[c2] = second;
			return rgb;
		};
		const float eqLuma = lumaCoeff[mode];
		const Card cards[] {
			{make(1.f, 0.f, 0.f), 1.f},
			{make(0.3f, 0.f, 0.f), 1.f},
			{{eqLuma, eqLuma, eqLuma}, 0.f},
			{make(1.f, 0.2f, 0.1f), 1.f},
			{make(1.f, 0.3f, 0.1f), 0.5f},
			{make(1.f, 0.4f, 0.1f), 0.f},
			{make(1.f, 1.f, 0.f), 0.f},
			{make(1.f, 0.f, 1.f), 0.f},
			{{0.f, 0.f, 0.f}, 0.f}
		};
		for (const auto& card : cards) {
			foreground(card.rgb);
			render(card.matte);
			p.invert = true;
			render(1.f - card.matte);
			p.invert = false;
		}
	}
	// Neutral grey is rejected in Red mode even at MIN SAT 0.
	p.mode = ChromaKeyMode::Red;
	p.tolerance = 1.f;
	p.softness = 0.f;
	p.minSaturation = 0.f;
	foreground({0.6f, 0.6f, 0.6f});
	render(0.f);

	p.mode = ChromaKeyMode::Hue;
	p.tolerance = 0.05f;
	p.softness = 0.f;
	p.hue = 0.99f;
	foreground({1.f, 0.06f, 0.f});
	render(1.f);
	p.hue = 0.f;
	p.minSaturation = 0.5f;
	foreground({1.f, 0.5f, 0.5f});
	render(1.f);
	foreground({1.f, 0.51f, 0.51f});
	render(0.f);
	p.minSaturation = 0.f;
	foreground({0.6f, 0.6f, 0.6f});
	render(0.f);

	p = {};
	p.frontBus = front.id();
	p.backBus = back.id();
	p.wantedOutputs = 3;
	batchConstant(back.id(), -0.25f);
	foreground({-0.5f, 0.f, 1.25f});
	render(0.f);
	check(batchSample(renderer, key.id()).rgb == std::array<float, 3>{-0.5f, 0.f, 1.25f},
		"chroma keeps the original signed foreground when not selected");
	foreground({-0.5f, 1.25f, 0.f});
	render(1.f);
	check(batchSample(renderer, key.id()).rgb == std::array<float, 3>{-0.25f, -0.25f, -0.25f},
		"chroma keeps the original signed replacement when selected");

	// Absent FRONT with present signed RGB BACK passes signed BACK on BUS regardless of INVERT.
	VideoBusOwner signedBack;
	std::array<VideoBusOwner, 3> backCh;
	ColorComponentsParams backRgb;
	backRgb.source = ComponentSource::RGB;
	const std::array<float, 3> signedBackVals {-0.25f, 0.5f, 1.75f};
	for (int c = 0; c < 3; ++c) {
		batchConstant(backCh[c].id(), signedBackVals[c]);
		backRgb.rgbBus[c] = backCh[c].id();
	}
	videoBusPublishColorComponents(signedBack.id(), backRgb);
	p.frontBus = 0;
	p.backBus = signedBack.id();
	for (bool inv : {false, true}) {
		p.invert = inv;
		render(1.f);
		const auto bus = batchSample(renderer, key.id());
		check(bus.channels == 3 && bus.rgb == signedBackVals,
			"absent FRONT with present BACK passes the signed BACK pixel on BUS");
	}
	// Both FRONT and BACK absent gives black on BUS and 0 on MATTE regardless of INVERT.
	p.backBus = 0;
	for (bool inv : {false, true}) {
		p.invert = inv;
		render(0.f);
		const auto bus = batchSample(renderer, key.id());
		check(bus.channels == 3 && bus.rgb == std::array<float, 3>{0.f, 0.f, 0.f},
			"absent FRONT and BACK give black on BUS and 0 on MATTE");
	}
	p.frontBus = front.id();
	p.invert = false;
	render(1.f);
	check(batchSample(renderer, key.id()).rgb == std::array<float, 3>{0.f, 0.f, 0.f},
		"selected foreground falls to black when the replacement is absent");

	// Late sibling: fully selected green FRONT with BACK initially absent, BACK published before BUS is read.
	VideoBusOwner lateBack;
	videoBusClear(lateBack.id());
	foreground({0.f, 1.f, 0.f});
	p = {};
	p.frontBus = front.id();
	p.backBus = lateBack.id();
	p.wantedOutputs = 2u; // only MATTE wanted initially
	videoBusPublishChromaKeyer(key.id(), p);
	renderer.beginPass();
	check(batchSample(renderer, matte).rgb[0] == 1.f, "green FRONT matte renders as 1 while BACK is absent");
	batchConstant(lateBack.id(), 0.75f);
	const auto lateBus = batchSample(renderer, key.id());
	check(lateBus.channels == 3 && lateBus.rgb == std::array<float, 3>{0.f, 0.f, 0.f},
		"Chroma Keyer late BUS keeps originally absent BACK even after BACK publishes");
}

void chromaHardToleranceBoundaries() {
	VideoBusOwner key, front, back;
	std::array<VideoBusOwner, 3> channels;
	VideoOutputTaps taps;
	const int matte = static_cast<int>(taps.publish(1, key.id(), true));
	ColorComponentsParams rgb;
	rgb.source = ComponentSource::RGB;
	for (int i = 0; i < 3; ++i) rgb.rgbBus[i] = channels[i].id();
	videoBusPublishColorComponents(front.id(), rgb);
	batchConstant(back.id(), 0.25f);
	VideoGraphRenderer renderer;

	auto renderMatte = [&](const ChromaKeyerParams& params, const std::array<float, 3>& values) {
		for (int i = 0; i < 3; ++i) batchConstant(channels[i].id(), values[i]);
		videoBusPublishChromaKeyer(key.id(), params);
		renderer.beginPass();
		return batchSample(renderer, matte).rgb[0];
	};

	for (int mode = 0; mode < 3; ++mode) {
		for (float boundary : {0.1f, 0.2f, 0.3f, 0.6f, 0.7f}) {
			ChromaKeyerParams p;
			p.frontBus = front.id();
			p.backBus = back.id();
			p.wantedOutputs = 3;
			p.mode = static_cast<ChromaKeyMode>(mode);
			p.tolerance = boundary;
			p.softness = 0.f;
			p.minSaturation = 0.f;

			std::array<float, 3> exact {};
			exact[mode] = 1.f;
			exact[(mode + 1) % 3] = boundary;
			check(renderMatte(p, exact) == 1.f,
				"hard dominance boundary selects an exact decimal match");

			std::array<float, 3> scaled {};
			scaled[mode] = 0.5f;
			scaled[(mode + 2) % 3] = 0.5f * boundary;
			check(renderMatte(p, scaled) == 1.f,
				"hard dominance boundary selects a scaled exact decimal match");

			std::array<float, 3> outside = exact;
			outside[(mode + 1) % 3] = boundary + 0.001f;
			check(renderMatte(p, outside) == 0.f,
				"hard dominance rejects a colour just past the boundary");
		}
	}

	check(chromaHueDistance(0.1f, 0.f) <= 0.2f && chromaHueDistance(0.05f, 0.f) <= 0.1f &&
		chromaHueDistance(0.5f, 0.4f) <= 0.2f,
		"chromaHueDistance does not exceed exact decimal hard boundaries");

	struct HueBoundary { std::array<float, 3> rgb; float target; float tolerance; };
	const HueBoundary hueCases[] {
		{{1.f, 0.f, 0.f}, 0.05f, 0.1f},
		{{0.f, 1.f, 1.f}, 0.4f, 0.2f},
		{{0.5f, 1.f, 0.f}, 0.15f, 0.2f},
		{{0.f, 1.f, 0.f}, 0.f, 2.f / 3.f},
		{{1.f, 1.f, 0.f}, 0.f, 1.f / 3.f},
		{{0.5f, 0.f, 1.f}, 0.05f, 0.6f},
		{{1.f, 0.f, 0.f}, 0.85f, 0.3f}
	};
	for (const auto& c : hueCases) {
		ChromaKeyerParams p;
		p.frontBus = front.id();
		p.backBus = back.id();
		p.wantedOutputs = 3;
		p.mode = ChromaKeyMode::Hue;
		p.hue = c.target;
		p.tolerance = c.tolerance;
		p.softness = 0.f;
		p.minSaturation = 0.f;
		check(renderMatte(p, c.rgb) == 1.f, "hard hue boundary selects an exact decimal match");
		p.tolerance = c.tolerance - 0.001f;
		check(renderMatte(p, c.rgb) == 0.f, "hard hue rejects a colour just past the boundary");
	}
}

void bandNeutralBoundaries() {
	VideoBusOwner mono, rgb, sepMono, sepRgb;
	VideoOutputTaps monoTaps, rgbTaps;
	const int monoDark = static_cast<int>(monoTaps.publish(1, sepMono.id(), true));
	const int monoLight = static_cast<int>(monoTaps.publish(2, sepMono.id(), true));
	const int rgbDark = static_cast<int>(rgbTaps.publish(1, sepRgb.id(), true));
	const int rgbLight = static_cast<int>(rgbTaps.publish(2, sepRgb.id(), true));
	VideoGraphRenderer renderer;

	auto checkBoundary = [&](float level, float low, float high) {
		batchConstant(mono.id(), level);
		ColorComponentsParams cp;
		cp.source = ComponentSource::RGB;
		cp.rgbBus[0] = cp.rgbBus[1] = cp.rgbBus[2] = mono.id();
		videoBusPublishColorComponents(rgb.id(), cp);

		BandSeparatorParams bm;
		bm.inputBus = mono.id();
		bm.wantedOutputs = 7;
		bm.low = low;
		bm.high = high;
		bm.softness = 0.f;
		bm.output = BandOutput::Mask;
		videoBusPublishBandSeparator(sepMono.id(), bm);

		auto br = bm;
		br.inputBus = rgb.id();
		videoBusPublishBandSeparator(sepRgb.id(), br);

		renderer.beginPass();
		const auto md = batchSample(renderer, monoDark).rgb[0];
		const auto mm = batchSample(renderer, sepMono.id()).rgb[0];
		const auto ml = batchSample(renderer, monoLight).rgb[0];
		const auto rd = batchSample(renderer, rgbDark).rgb[0];
		const auto rm = batchSample(renderer, sepRgb.id()).rgb[0];
		const auto rl = batchSample(renderer, rgbLight).rgb[0];
		return md == rd && mm == rm && ml == rl;
	};

	bool allMatch = true;
	for (float level : {0.1f, 0.25f, 1.f / 3.f, 0.3f, 0.6f, 2.f / 3.f, 0.7f, 0.75f, 0.9f, 1.f}) {
		allMatch &= checkBoundary(level, level, std::min(1.f, level + 0.1f));
		allMatch &= checkBoundary(level, std::max(0.f, level - 0.1f), level);
	}
	for (int i = 1; i <= 255; ++i) {
		const float level = i / 255.f;
		allMatch &= checkBoundary(level, level, 1.f);
		allMatch &= checkBoundary(level, 0.f, level);
	}
	check(allMatch, "equal mono and neutral RGB levels land in the same hard band at both boundaries under release flags");
}

void batchNonFiniteInputs() {
	const float nan = std::numeric_limits<float>::quiet_NaN();
	const float inf = std::numeric_limits<float>::infinity();
	const int slotA = frameRingAllocateSlot();
	const int slotB = frameRingAllocateSlot();
	const int slotC = frameRingAllocateSlot();
	frameRingSetCapacity(slotA, 2);
	frameRingSetCapacity(slotB, 2);
	frameRingSetCapacity(slotC, 2);
	VideoBusOwner delayA, delayB, delayC, dummy, back;
	videoBusPublishShapes(dummy.id(), {});

	auto publishFloatCard = [&](int slot, int bus, int tick, const std::array<float, 3>& rgb) {
		std::vector<float> rgba(8 * 8 * 4, 255.f);
		for (size_t i = 0; i < 64; ++i) {
			rgba[i * 4 + 0] = rgb[0] * 255.f;
			rgba[i * 4 + 1] = rgb[1] * 255.f;
			rgba[i * 4 + 2] = rgb[2] * 255.f;
		}
		frameRingPushFloatOnly(slot, tick, rgba, 8, 8);
		videoBusPublishFrameDelay(bus, dummy.id(), {slot, tick + 1, 0, 1});
	};

	VideoGraphRenderer renderer;
	renderer.setFullPrecision(true);
	int tick = 1;

	// 1. Chroma Keyer: NaN and Inf channels in FRONT.
	{
		VideoBusOwner key;
		VideoOutputTaps taps;
		const int matte = static_cast<int>(taps.publish(1, key.id(), true));
		std::array<VideoBusOwner, 3> backCh;
		ColorComponentsParams backRgb;
		backRgb.source = ComponentSource::RGB;
		const std::array<float, 3> backVals {0.2f, 0.4f, 0.8f};
		for (int i = 0; i < 3; ++i) {
			batchConstant(backCh[i].id(), backVals[i]);
			backRgb.rgbBus[i] = backCh[i].id();
		}
		videoBusPublishColorComponents(back.id(), backRgb);

		ChromaKeyerParams p;
		p.frontBus = delayA.id();
		p.backBus = back.id();
		p.wantedOutputs = 3;

		// FRONT = (NaN, 1, 0): non-finite key channel treated as 0 -> pure green -> matte 1, BUS = back.
		publishFloatCard(slotA, delayA.id(), tick, {nan, 1.f, 0.f});
		tick += 2;
		p.invert = false;
		videoBusPublishChromaKeyer(key.id(), p);
		renderer.beginPass();
		auto m = batchSample(renderer, matte);
		auto bus = batchSample(renderer, key.id());
		check(m.rgb[0] == 1.f && near(bus.rgb[0], backVals[0]) && near(bus.rgb[1], backVals[1]) &&
			near(bus.rgb[2], backVals[2]), "Chroma Keyer treats NaN key channel as 0 and replaces pure green with BACK");

		p.invert = true;
		videoBusPublishChromaKeyer(key.id(), p);
		renderer.beginPass();
		m = batchSample(renderer, matte);
		bus = batchSample(renderer, key.id());
		check(m.rgb[0] == 0.f && bus.rgb[0] == 0.f && bus.rgb[1] == 1.f && bus.rgb[2] == 0.f,
			"Chroma Keyer inverted NaN-green keeps finite FRONT channels and matte 0");

		// FRONT = (NaN, 0.2, 0.3): treated as (0, 0.2, 0.3) -> blue dominant -> Green mode rejects (matte 0).
		publishFloatCard(slotA, delayA.id(), tick, {nan, 0.2f, 0.3f});
		tick += 2;
		p.invert = false;
		videoBusPublishChromaKeyer(key.id(), p);
		renderer.beginPass();
		m = batchSample(renderer, matte);
		bus = batchSample(renderer, key.id());
		check(m.rgb[0] == 0.f && bus.rgb[0] == 0.f && near(bus.rgb[1], 0.2f) && near(bus.rgb[2], 0.3f),
			"Chroma Keyer unselected NaN FRONT does not black out finite channels");

		p.invert = true;
		videoBusPublishChromaKeyer(key.id(), p);
		renderer.beginPass();
		m = batchSample(renderer, matte);
		bus = batchSample(renderer, key.id());
		check(m.rgb[0] == 1.f && near(bus.rgb[0], backVals[0]) && near(bus.rgb[1], backVals[1]) &&
			near(bus.rgb[2], backVals[2]), "Chroma Keyer inverted unselected NaN FRONT gives matte 1 and BACK");

		// +Inf and -Inf channels in Hue mode as well.
		publishFloatCard(slotA, delayA.id(), tick, {inf, 1.f, -inf});
		tick += 2;
		p.mode = ChromaKeyMode::Hue;
		p.hue = 1.f / 3.f;
		p.invert = false;
		videoBusPublishChromaKeyer(key.id(), p);
		renderer.beginPass();
		m = batchSample(renderer, matte);
		bus = batchSample(renderer, key.id());
		check(m.rgb[0] == 1.f && near(bus.rgb[0], backVals[0]) && near(bus.rgb[1], backVals[1]) &&
			near(bus.rgb[2], backVals[2]), "Chroma Keyer Hue mode treats Inf key channels as 0 and agrees between matte and BUS");
	}

	// 2. Color Components: non-finite inputs in Luma mode (Signed & Axes) and Picture/RGB modes.
	{
		VideoBusOwner cc;
		VideoOutputTaps taps;
		std::array<int, 7> out {cc.id()};
		for (int i = 1; i < 7; ++i) out[i] = static_cast<int>(taps.publish(i, cc.id(), true));

		publishFloatCard(slotA, delayA.id(), tick, {0.5f, 0.5f, 0.5f});
		publishFloatCard(slotB, delayB.id(), tick, {nan, nan, nan});
		publishFloatCard(slotC, delayC.id(), tick, {0.2f, 0.2f, 0.2f});
		tick += 2;
		for (auto format : {ChromaFormat::Signed, ChromaFormat::Axes}) {
			ColorComponentsParams p;
			p.wantedOutputs = 0x7fu;
			p.source = ComponentSource::Luma;
			p.chroma = format;
			p.componentBus[0] = delayA.id();
			p.componentBus[1] = delayB.id();
			p.componentBus[2] = delayC.id();
			videoBusPublishColorComponents(cc.id(), p);
			renderer.beginPass();
			const auto bus = batchSample(renderer, out[0]);
			const auto yOut = batchSample(renderer, out[4]).rgb[0];
			const auto cbOut = batchSample(renderer, out[5]).rgb[0];
			const auto crOut = batchSample(renderer, out[6]).rgb[0];
			auto expected = colorDifferences(bus.rgb);
			if (format == ChromaFormat::Axes) expected = ChromaAxes(1.f).encode(expected);
			check(std::isfinite(bus.rgb[0]) && std::isfinite(bus.rgb[1]) && std::isfinite(bus.rgb[2]) &&
				near(yOut, expected.luma, 1e-5f) && near(cbOut, expected.blue, 1e-5f) &&
				near(crOut, expected.red, 1e-5f),
				"Color Components Luma mode recomputes luma and difference taps when non-finite reconstruction is sanitized");
		}
		publishFloatCard(slotA, delayA.id(), tick, {nan, inf, -inf});
		tick += 2;
		ColorComponentsParams pp;
		pp.wantedOutputs = 0x7fu;
		pp.source = ComponentSource::Picture;
		pp.pictureBus = delayA.id();
		videoBusPublishColorComponents(cc.id(), pp);
		renderer.beginPass();
		auto bus = batchSample(renderer, out[0]);
		auto expected = colorDifferences(bus.rgb);
		check(bus.rgb[0] == 0.f && bus.rgb[1] == 0.f && bus.rgb[2] == 0.f &&
			near(batchSample(renderer, out[4]).rgb[0], expected.luma, 1e-5f) &&
			near(batchSample(renderer, out[5]).rgb[0], expected.blue, 1e-5f) &&
			near(batchSample(renderer, out[6]).rgb[0], expected.red, 1e-5f),
			"Color Components Picture mode maps non-finite float picture channels to zero and derives matching taps");
		publishFloatCard(slotA, delayA.id(), tick, {0.f, 2000.f, -2000.f});
		tick += 2;
		renderer.beginPass();
		bus = batchSample(renderer, out[0]);
		expected = colorDifferences(bus.rgb);
		check(bus.rgb[0] == 0.f && bus.rgb[1] == kSignalLimit && bus.rgb[2] == -kSignalLimit &&
			near(batchSample(renderer, out[4]).rgb[0], expected.luma, 1e-3f) &&
			near(batchSample(renderer, out[5]).rgb[0], expected.blue, 1e-3f) &&
			near(batchSample(renderer, out[6]).rgb[0], expected.red, 1e-3f),
			"Color Components Picture mode rails finite overflow channels and derives matching taps");
	}

	// 3. Band Separator: non-finite float picture samples become 0 at conversion and agree across SOFT 0 and SOFT > 0.
	{
		VideoBusOwner sep;
		VideoOutputTaps taps;
		const int dark = static_cast<int>(taps.publish(1, sep.id(), true));
		const int light = static_cast<int>(taps.publish(2, sep.id(), true));

		for (float bad : {nan, inf, -inf}) {
			publishFloatCard(slotA, delayA.id(), tick, {bad, bad, bad});
			publishFloatCard(slotB, delayB.id(), tick, {bad, 0.5f, 0.5f});
			tick += 2;
			for (float soft : {0.f, 0.08f}) {
				BandSeparatorParams p;
				p.wantedOutputs = 7;
				p.inputBus = delayA.id();
				p.low = 1.f / 3.f;
				p.high = 2.f / 3.f;
				p.softness = soft;
				p.output = BandOutput::Mask;
				videoBusPublishBandSeparator(sep.id(), p);
				renderer.beginPass();
				auto d = batchSample(renderer, dark).rgb[0];
				auto m = batchSample(renderer, sep.id()).rgb[0];
				auto l = batchSample(renderer, light).rgb[0];
				check(d == 1.f && m == 0.f && l == 0.f,
					"Band Separator Mask treats all-non-finite pixel as 0 at both hard and soft settings");

				p.output = BandOutput::Picture;
				videoBusPublishBandSeparator(sep.id(), p);
				renderer.beginPass();
				auto dp = batchSample(renderer, dark);
				auto mp = batchSample(renderer, sep.id());
				auto lp = batchSample(renderer, light);
				check(dp.rgb == std::array<float, 3>{0.f, 0.f, 0.f} &&
					mp.rgb == std::array<float, 3>{0.f, 0.f, 0.f} && lp.rgb == std::array<float, 3>{0.f, 0.f, 0.f},
					"Band Separator Picture contains all-non-finite pixel as 0 across softness");

				// Single non-finite channel becomes 0, preserving finite channels (luma = 0.3937 -> middle).
				p.inputBus = delayB.id();
				p.output = BandOutput::Mask;
				videoBusPublishBandSeparator(sep.id(), p);
				renderer.beginPass();
				d = batchSample(renderer, dark).rgb[0];
				m = batchSample(renderer, sep.id()).rgb[0];
				l = batchSample(renderer, light).rgb[0];
				check(d == 0.f && m == 1.f && l == 0.f,
					"Band Separator Mask substitutes 0 for a single non-finite channel without poisoning finite luma");

				p.output = BandOutput::Picture;
				videoBusPublishBandSeparator(sep.id(), p);
				renderer.beginPass();
				dp = batchSample(renderer, dark);
				mp = batchSample(renderer, sep.id());
				lp = batchSample(renderer, light);
				check(dp.rgb == std::array<float, 3>{0.f, 0.f, 0.f} &&
					mp.rgb[0] == 0.f && near(mp.rgb[1], 0.5f) && near(mp.rgb[2], 0.5f) &&
					lp.rgb == std::array<float, 3>{0.f, 0.f, 0.f},
					"Band Separator Picture substitutes 0 for a single non-finite channel cleanly across softness");
			}
		}
		BandSeparatorParams p;
		p.low = 0.f;
		p.high = 0.5f;
		p.softness = 0.f;
		const auto hardNan = bandWeights(nan, BandThresholds(p));
		const auto hardZero = bandWeights(0.f, BandThresholds(p));
		p.softness = 0.2f;
		const auto softNan = bandWeights(nan, BandThresholds(p));
		const auto softZero = bandWeights(0.f, BandThresholds(p));
		check(hardNan.dark == hardZero.dark && hardNan.middle == hardZero.middle && hardNan.light == hardZero.light &&
			softNan.dark == softZero.dark && softNan.middle == softZero.middle && softNan.light == softZero.light,
			"bandWeights point helper treats NaN luma identically to 0");
	}

	// 4. Matrix Mixer: non-finite inputs become 0 at conversion and finite overflow stays within the signal rail.
	{
		VideoBusOwner mix;
		VideoOutputTaps taps;
		const int out2 = static_cast<int>(taps.publish(1, mix.id(), true));
		const int out3 = static_cast<int>(taps.publish(2, mix.id(), true));
		publishFloatCard(slotA, delayA.id(), tick, {nan, inf, -inf});
		publishFloatCard(slotB, delayB.id(), tick, {0.25f, 0.5f, 0.75f});
		publishFloatCard(slotC, delayC.id(), tick, {0.f, 0.f, 0.f});
		tick += 2;
		MatrixMixerParams p;
		p.wantedOutputs = 7;
		p.inputBus[0] = delayA.id();
		p.inputBus[1] = delayB.id();
		p.inputBus[2] = delayC.id();
		p.weight[0][0] = 1.f; p.weight[0][1] = 1.f; p.weight[0][2] = 0.f;
		p.weight[1][0] = 0.f; p.weight[1][1] = 1.f; p.weight[1][2] = 0.f;
		p.weight[2][0] = -1.f; p.weight[2][1] = 0.f; p.weight[2][2] = 0.f;
		videoBusPublishMatrixMixer(mix.id(), p);
		renderer.beginPass();
		auto r1 = batchSample(renderer, mix.id());
		auto r2 = batchSample(renderer, out2);
		auto r3 = batchSample(renderer, out3);
		bool allFinite = true;
		for (const auto& s : {r1, r2, r3})
			for (float v : s.rgb) allFinite &= std::isfinite(v) && std::abs(v) <= kSignalLimit;
		check(allFinite && near(r1.rgb[0], 0.25f) && near(r1.rgb[1], 0.5f) && near(r1.rgb[2], 0.75f) &&
			r3.rgb[0] == 0.f && r3.rgb[1] == 0.f && r3.rgb[2] == 0.f,
			"Matrix Mixer receives zero for non-finite float picture channels without poisoning summed inputs");
		publishFloatCard(slotA, delayA.id(), tick, {0.f, 2000.f, -2000.f});
		tick += 2;
		renderer.beginPass();
		r1 = batchSample(renderer, mix.id());
		r3 = batchSample(renderer, out3);
		check(r1.rgb[1] == kSignalLimit && r1.rgb[2] == -kSignalLimit &&
			r3.rgb[1] == -kSignalLimit && r3.rgb[2] == kSignalLimit,
			"Matrix Mixer rails finite overflow within ±kSignalLimit");
	}

	// 5. Video Router: unit safety and non-finite CONTROL (Switch) and sources (Switch & Stack).
	{
		for (float bad : {nan, inf, -inf}) {
			for (double invSoft : {0.0, 2.0}) {
				const auto s = video_router::select(4, bad, invSoft);
				check(s.first == 0 && s.second == 0 && s.fade == 0.f,
					"video_router::select treats non-finite control as 0");
				check(video_router::opacity(bad, 0.1f, invSoft) == 0.f &&
					video_router::opacity(bad, 0.f, invSoft) == 0.f,
					"video_router::opacity treats non-finite level as transparent");
			}
		}

		VideoBusOwner router;
		std::array<VideoBusOwner, 4> src;
		const float levels[4] {0.15f, 0.4f, 0.65f, 0.9f};
		for (int i = 0; i < 4; ++i) batchConstant(src[i].id(), levels[i]);

		for (float bad : {nan, inf, -inf}) {
			publishFloatCard(slotA, delayA.id(), tick, {bad, bad, bad});
			tick += 2;
			for (float soft : {0.f, 0.5f}) {
				VideoRouterParams rp;
				rp.wantedOutputs = 1u;
				for (int i = 0; i < 4; ++i) rp.sourceBus[i] = src[i].id();
				rp.output[0].mode = RouterMode::Switch;
				rp.output[0].controlBus = delayA.id();
				rp.output[0].softness = soft;
				videoBusPublishRouter(router.id(), rp);
				renderer.beginPass();
				const auto out = batchSample(renderer, router.id());
				check(out.channels == 1 && near(out.rgb[0], levels[0]),
					"Video Router Switch treats non-finite CONTROL as 0 (hard and soft)");
			}

			// Pass-through (1 source, no control) and exact-winner with non-finite source.
			{
				VideoRouterParams rp;
				rp.wantedOutputs = 1u;
				rp.sourceBus[0] = delayA.id();
				rp.output[0].mode = RouterMode::Switch;
				videoBusPublishRouter(router.id(), rp);
				renderer.beginPass();
				auto out = batchSample(renderer, router.id());
				check(out.channels == 3 && std::isfinite(out.rgb[0]) && std::isfinite(out.rgb[1]) &&
					std::isfinite(out.rgb[2]) && out.rgb[0] == 0.f && out.rgb[1] == 0.f && out.rgb[2] == 0.f,
					"Video Router pass-through stores finite zero for non-finite float source");
				// Switch exact-winner on a finite control selecting the non-finite source.
				rp.sourceBus[1] = src[1].id();
				rp.output[0].controlBus = src[0].id(); // 0.15 -> source 0 exact winner
				rp.output[0].softness = 0.f;
				videoBusPublishRouter(router.id(), rp);
				renderer.beginPass();
				out = batchSample(renderer, router.id());
				check(out.channels == 3 && out.rgb[0] == 0.f && out.rgb[1] == 0.f && out.rgb[2] == 0.f,
					"Video Router Switch exact-winner stores finite zero for non-finite float source");
			}

			// Stack: non-finite top source is transparent and reveals bottom source.
			for (float soft : {0.f, 0.2f}) {
				VideoRouterParams rp;
				rp.wantedOutputs = 1u;
				rp.sourceBus[0] = delayA.id();
				rp.sourceBus[1] = src[2].id();
				rp.output[0].mode = RouterMode::Stack;
				rp.output[0].key = 0.1f;
				rp.output[0].softness = soft;
				videoBusPublishRouter(router.id(), rp);
				renderer.beginPass();
				const auto out = batchSample(renderer, router.id());
				check(out.channels == 3 && near(out.rgb[0], levels[2]) && near(out.rgb[1], levels[2]) &&
					near(out.rgb[2], levels[2]),
					"Video Router Stack treats non-finite source as transparent (hard and soft)");
			}
		}
	}

	// 6. Video Filter: a picture with one NaN matches the same picture with that sample at 0
	// across every output and DIRECTION.
	{
		std::vector<float> withNan(8 * 8 * 4, 255.f);
		std::vector<float> withZero(8 * 8 * 4, 255.f);
		for (int y = 0; y < 8; ++y) {
			for (int x = 0; x < 8; ++x) {
				const size_t i = static_cast<size_t>(y * 8 + x) * 4;
				const float r = (x * 28.f + y * 5.f);
				const float g = (y * 30.f + (x >= 4 ? 80.f : 0.f));
				const float b = ((x + y) * 15.f);
				withNan[i + 0] = withZero[i + 0] = r;
				withNan[i + 1] = withZero[i + 1] = g;
				withNan[i + 2] = withZero[i + 2] = b;
			}
		}
		const size_t badPixel = static_cast<size_t>(2 * 8 + 3) * 4;
		withNan[badPixel + 0] = nan;
		withZero[badPixel + 0] = 0.f;
		frameRingPushFloatOnly(slotA, tick, withNan, 8, 8);
		frameRingPushFloatOnly(slotB, tick, withZero, 8, 8);
		videoBusPublishFrameDelay(delayA.id(), dummy.id(), {slotA, tick + 1, 0, 1});
		videoBusPublishFrameDelay(delayB.id(), dummy.id(), {slotB, tick + 1, 0, 1});
		tick += 2;

		VideoBusOwner filtNan, filtZero;
		VideoOutputTaps tapsNan, tapsZero;
		std::array<int, 4> outNan {filtNan.id()}, outZero {filtZero.id()};
		for (int i = 1; i < 4; ++i) {
			outNan[i] = static_cast<int>(tapsNan.publish(i, filtNan.id(), true));
			outZero[i] = static_cast<int>(tapsZero.publish(i, filtZero.id(), true));
		}
		for (const auto direction : {FilterDirection::Across, FilterDirection::Down, FilterDirection::Both}) {
			VideoFilterParams fp;
			fp.wantedOutputs = 15u;
			fp.fine = 0.35f;
			fp.broad = 0.7f;
			fp.edgeGain = 2.f;
			fp.direction = direction;
			fp.inputBus = delayA.id();
			videoBusPublishFilter(filtNan.id(), fp);
			fp.inputBus = delayB.id();
			videoBusPublishFilter(filtZero.id(), fp);
			renderer.beginPass();
			bool allExact = true;
			for (int o = 0; o < 4; ++o) {
				SignalView vn, vz;
				const bool ok = renderer.renderSignalInPass(outNan[o], SignalRead::Native, 8, 8, vn) == Status::Ok &&
					renderer.renderSignalInPass(outZero[o], SignalRead::Native, 8, 8, vz) == Status::Ok &&
					vn.channels == vz.channels && vn.pixels == vz.pixels;
				allExact &= ok;
				if (!ok) continue;
				for (int c = 0; c < vn.channels; ++c) {
					for (size_t p = 0; p < vn.pixels; ++p) {
						allExact &= std::isfinite(vn.c[c][p]) && vn.c[c][p] == vz.c[c][p];
					}
				}
			}
			check(allExact, "Video Filter matches zero-substituted picture for one NaN across all outputs and directions");
		}
	}

	frameRingReleaseSlot(slotA);
	frameRingReleaseSlot(slotB);
	frameRingReleaseSlot(slotC);
}

void batchNonFlatRampPixels() {
	constexpr int w = 193, h = 101;
	constexpr size_t count = static_cast<size_t>(w) * h;
	static_assert(count > 16384 && w != h);

	const int slotA = frameRingAllocateSlot();
	const int slotB = frameRingAllocateSlot();
	const int slotC = frameRingAllocateSlot();
	frameRingSetCapacity(slotA, 2);
	frameRingSetCapacity(slotB, 2);
	frameRingSetCapacity(slotC, 2);
	VideoBusOwner delayA, delayB, delayC, dummy;
	videoBusPublishShapes(dummy.id(), {});

	std::vector<float> rgbaA(count * 4, 255.f), rgbaB(count * 4, 255.f), rgbaC(count * 4, 255.f);
	for (int row = 0; row < h; ++row) {
		const float fy = (row + 0.5f) / h;
		for (int col = 0; col < w; ++col) {
			const float fx = (col + 0.5f) / w;
			const size_t idx = (static_cast<size_t>(row) * w + col) * 4u;
			rgbaA[idx + 0] = fx * 255.f;
			rgbaA[idx + 1] = fy * 255.f;
			rgbaA[idx + 2] = (1.f - 0.5f * (fx + fy)) * 255.f;

			rgbaB[idx + 0] = (0.2f + 0.6f * fy) * 255.f;
			rgbaB[idx + 1] = (0.9f - 0.7f * fx) * 255.f;
			rgbaB[idx + 2] = (-0.3f + 1.5f * fx) * 255.f;

			rgbaC[idx + 0] = (-0.4f + 0.8f * fx) * 255.f;
			rgbaC[idx + 1] = (0.1f + 0.5f * fy) * 255.f;
			rgbaC[idx + 2] = (0.7f - 0.9f * fy) * 255.f;
		}
	}
	frameRingPushFloatOnly(slotA, 1, rgbaA, w, h);
	frameRingPushFloatOnly(slotB, 1, rgbaB, w, h);
	frameRingPushFloatOnly(slotC, 1, rgbaC, w, h);
	videoBusPublishFrameDelay(delayA.id(), dummy.id(), {slotA, 2, 0, 1});
	videoBusPublishFrameDelay(delayB.id(), dummy.id(), {slotB, 2, 0, 1});
	videoBusPublishFrameDelay(delayC.id(), dummy.id(), {slotC, 2, 0, 1});

	auto sampleIn = [](const std::vector<float>& rgba, size_t i) -> std::array<float, 3> {
		return {rgba[i * 4 + 0] / 255.f, rgba[i * 4 + 1] / 255.f, rgba[i * 4 + 2] / 255.f};
	};

	VideoGraphRenderer renderer;
	renderer.setFullPrecision(true);

	// 1. Color Components: all 7 outputs on non-flat RGB ramp in Signed and Axes, plus Luma reassembly.
	{
		VideoBusOwner cc, join;
		VideoOutputTaps taps;
		std::array<int, 7> out {cc.id()};
		for (int i = 1; i < 7; ++i) out[i] = static_cast<int>(taps.publish(i, cc.id(), true));
		const ChromaAxes axes(static_cast<float>(w) / h);

		for (auto format : {ChromaFormat::Signed, ChromaFormat::Axes}) {
			ColorComponentsParams p;
			p.wantedOutputs = 0x7fu;
			p.source = ComponentSource::Picture;
			p.chroma = format;
			p.pictureBus = delayA.id();
			videoBusPublishColorComponents(cc.id(), p);

			ColorComponentsParams jp;
			jp.wantedOutputs = 1u;
			jp.source = ComponentSource::Luma;
			jp.chroma = format;
			jp.componentBus[0] = out[4];
			jp.componentBus[1] = out[5];
			jp.componentBus[2] = out[6];
			videoBusPublishColorComponents(join.id(), jp);

			renderer.beginPass();
			std::array<SignalView, 7> views;
			SignalView joined;
			bool ok = renderer.renderSignalInPass(join.id(), SignalRead::Native, w, h, joined) == Status::Ok;
			for (int k = 0; ok && k < 7; ++k)
				ok &= renderer.renderSignalInPass(out[k], SignalRead::Native, w, h, views[k]) == Status::Ok;
			for (size_t i = 0; ok && i < count; ++i) {
				const auto rgb = sampleIn(rgbaA, i);
				auto diff = colorDifferences(rgb);
				if (format == ChromaFormat::Axes) diff = axes.encode(diff);
				const auto rebuilt = colorFromDifferences(format == ChromaFormat::Axes ? axes.decode(diff) : diff);
				for (int c = 0; c < 3; ++c) {
					ok &= near(views[0].c[c][i], rgb[c], 1e-6f) &&
						near(views[1 + c].c[0][i], rgb[c], 1e-6f) &&
						near(joined.c[c][i], rebuilt[c], 2e-6f);
				}
				ok &= near(views[4].c[0][i], diff.luma, 1e-6f) &&
					near(views[5].c[0][i], diff.blue, 1e-6f) &&
					near(views[6].c[0][i], diff.red, 1e-6f);
			}
			check(ok, "Color Components matches point functions at every pixel on a >16384 non-square RGB ramp");
		}
	}

	// 2. Matrix Mixer: all 3 RGB outputs on three non-flat RGB ramps.
	{
		VideoBusOwner mix;
		VideoOutputTaps taps;
		const int out[] {mix.id(), static_cast<int>(taps.publish(1, mix.id(), true)),
			static_cast<int>(taps.publish(2, mix.id(), true))};
		MatrixMixerParams p;
		p.wantedOutputs = 7u;
		p.inputBus[0] = delayA.id();
		p.inputBus[1] = delayB.id();
		p.inputBus[2] = delayC.id();
		p.weight[0][0] = 0.8f; p.weight[0][1] = -0.5f; p.weight[0][2] = 0.3f; p.offset[0] = 0.1f;
		p.weight[1][0] = -0.2f; p.weight[1][1] = 1.1f; p.weight[1][2] = 0.4f; p.offset[1] = -0.25f;
		p.weight[2][0] = 0.6f; p.weight[2][1] = 0.2f; p.weight[2][2] = -0.9f; p.offset[2] = 0.35f;
		videoBusPublishMatrixMixer(mix.id(), p);
		renderer.beginPass();
		std::array<SignalView, 3> views;
		bool ok = true;
		for (int row = 0; ok && row < 3; ++row)
			ok &= renderer.renderSignalInPass(out[row], SignalRead::Native, w, h, views[row]) == Status::Ok &&
				views[row].channels == 3;
		for (size_t i = 0; ok && i < count; ++i) {
			const auto a = sampleIn(rgbaA, i), b = sampleIn(rgbaB, i), c = sampleIn(rgbaC, i);
			for (int row = 0; row < 3; ++row) {
				for (int ch = 0; ch < 3; ++ch) {
					const float expected = storeSignal(matrixMixerPoint(p.weight[row], p.offset[row], a[ch], b[ch], c[ch]));
					ok &= near(views[row].c[ch][i], expected, 1e-6f);
				}
			}
		}
		check(ok, "Matrix Mixer matches point functions at every pixel on >16384 non-square RGB ramps");
	}

	// 3. Chroma Keyer: dominance and Hue modes on non-flat RGB FRONT and signed BACK.
	{
		VideoBusOwner key;
		VideoOutputTaps taps;
		const int matte = static_cast<int>(taps.publish(1, key.id(), true));
		auto refHue = [](float r, float g, float b, float& h, float& s) {
			const float maxc = std::max({r, g, b});
			const float minc = std::min({r, g, b});
			const float delta = maxc - minc;
			s = maxc <= 0.f ? 0.f : delta / maxc;
			if (delta <= 1e-6f) h = 0.f;
			else if (maxc == r) {
				const float v = (g - b) / delta / 6.f;
				h = v - std::floor(v);
			}
			else if (maxc == g) h = ((b - r) / delta + 2.f) / 6.f;
			else h = ((r - g) / delta + 4.f) / 6.f;
		};
		for (auto mode : {ChromaKeyMode::Green, ChromaKeyMode::Hue}) {
			ChromaKeyerParams p;
			p.wantedOutputs = 3u;
			p.frontBus = delayA.id();
			p.backBus = delayB.id();
			p.mode = mode;
			p.hue = 0.35f;
			p.tolerance = 0.22f;
			p.softness = 0.12f;
			p.minSaturation = 0.15f;
			videoBusPublishChromaKeyer(key.id(), p);
			renderer.beginPass();
			SignalView bus, m;
			bool ok = renderer.renderSignalInPass(key.id(), SignalRead::Native, w, h, bus) == Status::Ok &&
				renderer.renderSignalInPass(matte, SignalRead::Native, w, h, m) == Status::Ok &&
				bus.channels == 3 && m.channels == 1;
			for (size_t i = 0; ok && i < count; ++i) {
				const auto f = sampleIn(rgbaA, i), b = sampleIn(rgbaB, i);
				const std::array<float, 3> clamped {std::clamp(f[0], 0.f, 1.f), std::clamp(f[1], 0.f, 1.f), std::clamp(f[2], 0.f, 1.f)};
				const float peak = std::max({clamped[0], clamped[1], clamped[2]});
				const float delta = peak - std::min({clamped[0], clamped[1], clamped[2]});
				float expectedW = 0.f;
				if (delta > 1e-6f) {
					if (mode == ChromaKeyMode::Hue) {
						float hVal, sVal;
						refHue(clamped[0], clamped[1], clamped[2], hVal, sVal);
						if (sVal >= p.minSaturation) expectedW = chromaSelection(chromaHueDistance(hVal, p.hue), p);
					}
					else if (delta / peak >= p.minSaturation) {
						const float dist = chromaDominance(clamped, peak, static_cast<int>(mode));
						if (dist <= 1.f) expectedW = chromaSelection(dist, p);
					}
				}
				ok &= near(m.c[0][i], expectedW, 2e-5f);
				for (int ch = 0; ch < 3; ++ch)
					ok &= near(bus.c[ch][i], storeSignal(chromaComposite(f[ch], b[ch], expectedW)), 2e-5f);
			}
			check(ok, "Chroma Keyer matches point functions at every pixel on a >16384 non-square RGB ramp");
		}
	}

	// 4. Band Separator: Picture and Mask modes on a non-flat RGB ramp.
	{
		VideoBusOwner sep;
		VideoOutputTaps taps;
		const int dark = static_cast<int>(taps.publish(1, sep.id(), true));
		const int light = static_cast<int>(taps.publish(2, sep.id(), true));
		for (auto outMode : {BandOutput::Picture, BandOutput::Mask}) {
			BandSeparatorParams p;
			p.wantedOutputs = 7u;
			p.inputBus = delayA.id();
			p.low = 0.28f;
			p.high = 0.67f;
			p.softness = 0.1f;
			p.output = outMode;
			videoBusPublishBandSeparator(sep.id(), p);
			renderer.beginPass();
			SignalView vd, vm, vl;
			bool ok = renderer.renderSignalInPass(dark, SignalRead::Native, w, h, vd) == Status::Ok &&
				renderer.renderSignalInPass(sep.id(), SignalRead::Native, w, h, vm) == Status::Ok &&
				renderer.renderSignalInPass(light, SignalRead::Native, w, h, vl) == Status::Ok;
			const int expectedCh = outMode == BandOutput::Mask ? 1 : 3;
			ok &= vd.channels == expectedCh && vm.channels == expectedCh && vl.channels == expectedCh;
			const BandThresholds thresholds(p);
			for (size_t i = 0; ok && i < count; ++i) {
				const auto rgb = sampleIn(rgbaA, i);
				const auto weights = bandWeights(componentLuma(rgb), thresholds);
				for (int ch = 0; ch < expectedCh; ++ch) {
					const float level = outMode == BandOutput::Mask ? 1.f : rgb[ch];
					ok &= near(vd.c[ch][i], storeSignal(level * weights.dark), 2e-6f) &&
						near(vm.c[ch][i], storeSignal(level * weights.middle), 2e-6f) &&
						near(vl.c[ch][i], storeSignal(level * weights.light), 2e-6f);
				}
			}
			check(ok, "Band Separator matches point functions at every pixel on a >16384 non-square RGB ramp");
		}
	}

	frameRingReleaseSlot(slotA);
	frameRingReleaseSlot(slotB);
	frameRingReleaseSlot(slotC);
}

void batchServiceModes() {
	auto& threaded = renderService();
	const auto* v1 = vruBusGetApi(1);
	const auto* v2 = reinterpret_cast<const VruBusApiV2*>(vruBusGetApi(2));
	threaded.setThreadAutoStart(false);
	constexpr BatchNode fields[] {
		{VideoBusNodeType::TextureGenerator, 3, 0},
		{VideoBusNodeType::VideoRouter, 2, 4},
		{VideoBusNodeType::VideoFilter, 4, 1},
	};
	std::vector<BatchNode> cases(std::begin(batchNodes), std::end(batchNodes));
	cases.insert(cases.end(), std::begin(fields), std::end(fields));
	for (const auto& spec : cases) {
		VideoBusOwner owner, uiDelay, threadDelay, srcA, srcB, srcC, rgbSrc, greenFront, bandSrc;
		std::array<VideoBusOwner, 3> greenCh;
		VideoOutputTaps taps;
		const int tapIndex = spec.type == VideoBusNodeType::VideoFilter ? 3 : 1;
		const int tap = static_cast<int>(taps.publish(tapIndex, owner.id(), true));
		const int uiSlot = frameRingAllocateSlot(), threadSlot = frameRingAllocateSlot();
		RenderService ui;

		batchConstant(srcA.id(), 0.621f);
		batchConstant(srcB.id(), 0.317f);
		batchConstant(srcC.id(), 0.813f);
		ColorComponentsParams rgbSetup;
		rgbSetup.source = ComponentSource::RGB;
		rgbSetup.rgbBus[0] = srcA.id();
		rgbSetup.rgbBus[1] = srcB.id();
		rgbSetup.rgbBus[2] = srcC.id();
		videoBusPublishColorComponents(rgbSrc.id(), rgbSetup);

		const std::array<float, 3> keyFrontVals {0.313f, 1.f, 0.1f};
		ColorComponentsParams keyFrontSetup;
		keyFrontSetup.source = ComponentSource::RGB;
		for (int c = 0; c < 3; ++c) {
			batchConstant(greenCh[c].id(), keyFrontVals[c]);
			keyFrontSetup.rgbBus[c] = greenCh[c].id();
		}
		videoBusPublishColorComponents(greenFront.id(), keyFrontSetup);
		batchConstant(bandSrc.id(), 0.213f);

		float expectedTap = 0.f;
		if (spec.type == VideoBusNodeType::ColorComponents) {
			if (spec.source == ComponentSource::Picture) {
				spec.publish(owner.id(), 3, {rgbSrc.id(), 0, 0});
				expectedTap = 0.621f;
			}
			else if (spec.source == ComponentSource::RGB) {
				spec.publish(owner.id(), 3, {srcA.id(), srcB.id(), srcC.id()});
				expectedTap = 0.621f;
			}
			else {
				batchConstant(srcA.id(), 0.517f);
				batchConstant(srcB.id(), 0.131f);
				batchConstant(srcC.id(), 0.067f);
				spec.publish(owner.id(), 3, {srcA.id(), srcB.id(), srcC.id()});
				expectedTap = colorFromDifferences({0.517f, 0.131f, 0.067f})[0];
			}
		}
		else if (spec.type == VideoBusNodeType::MatrixMixer) {
			spec.publish(owner.id(), 3, {srcA.id(), srcB.id(), srcC.id()});
			expectedTap = 0.317f;
		}
		else if (spec.type == VideoBusNodeType::BandSeparator) {
			spec.publish(owner.id(), 3, {bandSrc.id(), 0, 0});
			expectedTap = 0.213f;
		}
		else if (spec.type == VideoBusNodeType::ChromaKeyer) {
			spec.publish(owner.id(), 3, {greenFront.id(), srcB.id(), 0});
			expectedTap = chromaSelection(chromaDominance(keyFrontVals, 1.f, 1), ChromaKeyerParams{});
		}
		else if (spec.type == VideoBusNodeType::TextureGenerator) {
			TextureParams texture;
			texture.wantedOutputs = 3;
			texture.contrast = 0.f;
			texture.offset = expectedTap = 0.621f;
			videoBusPublishTexture(owner.id(), texture);
		}
		else if (spec.type == VideoBusNodeType::VideoRouter) {
			VideoRouterParams router;
			router.wantedOutputs = 3;
			router.sourceBus[0] = srcA.id();
			router.sourceBus[1] = srcB.id();
			expectedTap = 0.317f;
			videoBusPublishRouter(owner.id(), router);
		}
		else if (spec.type == VideoBusNodeType::VideoFilter) {
			videoBusPublishCoordinate(bandSrc.id(), {});
			VideoFilterParams filter;
			filter.wantedOutputs = 9;
			filter.inputBus = bandSrc.id();
			filter.fine = filter.broad = 0.f;
			filter.direction = FilterDirection::Across;
			filter.edgeGain = 1.f;
			expectedTap = 1.f / 96;
			videoBusPublishFilter(owner.id(), filter);
		}
		const uint8_t expectedByte = static_cast<uint8_t>(std::floor(expectedTap * 255.f + 0.5f));
		check(expectedTap > 0.f && expectedTap < 1.f && expectedByte > 0 &&
			std::abs(expectedTap * 255.f - expectedByte) > 0.1f,
			"batch service test tap is non-zero and non-integer-byte");

		for (const bool precise : {false, true}) {
			threaded.clear();
			threaded.setThreadMode(true);
			for (auto* service : {&ui, &threaded}) {
				service->setTickSource(testTick);
				service->setTimeSource(testTime);
				service->setFullPrecision(precise);
			}
			int large, small, probe, delayOnly;
			constexpr int width = 96, height = 64;
			std::vector<uint8_t> bytes(width * height * 4), derived(bytes.size() / 4);
			std::vector<float> floats(bytes.size());
			v2->readFrameF32(tap, width, height, floats.data(), width * 4);
			const auto initialDerived = threaded.derivedTotal();
			for (int frame = 1; frame <= 2; ++frame) {
				++serviceTick;
				const int epoch = precise ? 2 : 1;
				videoBusPublishFrameDelay(uiDelay.id(), owner.id(), {uiSlot, frame, epoch, 1});
				videoBusPublishFrameDelay(threadDelay.id(), owner.id(), {threadSlot, frame, epoch, 1});
				threaded.touch(&large, tap, width, height);
				threaded.touch(&small, tap, 61, 47);
				threaded.touch(&probe, tap, width / 2, height / 2, true);
				threaded.touch(&delayOnly, threadDelay.id(), width, height);
				threaded.runTickForTest();
				for (const auto& [token, bus, w, h] : {std::tuple<const void*, int, int, int>{&large, tap, width, height},
					{&small, tap, 61, 47}, {&delayOnly, threadDelay.id(), width, height}}) {
					const auto a = ui.frame(bus == threadDelay.id() ? uiDelay.id() : bus, w, h);
					const auto b = threaded.frame(token, bus, w, h);
					check(a.signal && b.signal && *a.pixels == *b.pixels,
						"batch tap and delay-only root agree across service modes and sizes");
				}
				const auto base = threaded.frame(&large, tap, width, height);
				const auto scaled = threaded.touch(&probe, tap, width / 2, height / 2, true);
				if (base.signal) frame_downsample::box(base.pixels->data(), width, height, derived.data(), width / 2, height / 2);
				check(base.signal && scaled.signal && *scaled.pixels == derived &&
					threaded.derivedTotal() == initialDerived + static_cast<uint64_t>(frame),
					"batch tap supplies the derived Probe image");
				check(v1->readFrame(tap, width, height, bytes.data(), width * 4) == VRU_BUS_OK &&
					base.signal && bytes == *base.pixels && bytes[0] == expectedByte,
					"batch tap supplies the expected non-zero public byte picture");
				const float expectedFloat = precise ? expectedTap : bytes[0] / 255.f;
				check(v2->readFrameF32(tap, width, height, floats.data(), width * 4) == VRU_BUS_OK &&
					near(floats[0], expectedFloat, 1e-6f) && floats[3] == 1.f &&
					(!precise || std::abs(floats[0] - bytes[0] / 255.f) > 0.1f / 255.f),
					"batch tap supplies the exact public float picture and alpha");
			}
			threaded.setThreadMode(false);
			threaded.clear();
			++serviceTick;
			const auto a = ui.frame(tap, width, height);
			const float expectedFloat = precise ? expectedTap : expectedByte / 255.f;
			check(v1->readFrame(tap, width, height, bytes.data(), width * 4) == VRU_BUS_OK &&
				a.signal && bytes == *a.pixels && bytes[0] == expectedByte &&
				v2->readFrameF32(tap, width, height, floats.data(), width * 4) == VRU_BUS_OK &&
				near(floats[0], expectedFloat, 1e-6f) &&
				(!precise || std::abs(floats[0] - bytes[0] / 255.f) > 0.1f / 255.f),
				"batch public reads also agree on the UI tick with exact float precision");
		}
		threaded.clear();
		frameRingReleaseSlot(uiSlot);
		frameRingReleaseSlot(threadSlot);
	}
	threaded.setTickSource(nullptr);
	threaded.setTimeSource(nullptr);
	threaded.setFullPrecision(false);
	threaded.setThreadAutoStart(true);
}

void concurrentBatchTaps() {
	constexpr VideoBusNodeType moduleTypes[] {
		VideoBusNodeType::ColorComponents,
		VideoBusNodeType::MatrixMixer,
		VideoBusNodeType::BandSeparator,
		VideoBusNodeType::ChromaKeyer,
		VideoBusNodeType::VideoRouter
	};
	for (const auto type : moduleTypes) {
		const std::array<float, 8> colorVals {0.213f, 0.317f, 0.419f, 0.523f, 0.621f, 0.727f, 0.813f, 0.917f};
		std::array<VideoBusOwner, 8> colorSources;
		for (size_t i = 0; i < colorVals.size(); ++i) batchConstant(colorSources[i].id(), colorVals[i]);

		VideoBusOwner halfSource, keyFront;
		std::array<VideoBusOwner, 3> keyCh;
		batchConstant(halfSource.id(), 0.5f);
		ColorComponentsParams kf;
		kf.source = ComponentSource::RGB;
		const std::array<float, 3> kfVals {0.5f, 1.f, 0.f};
		for (int c = 0; c < 3; ++c) {
			batchConstant(keyCh[c].id(), kfVals[c]);
			kf.rgbBus[c] = keyCh[c].id();
		}
		videoBusPublishColorComponents(keyFront.id(), kf);

		const float phase1Expected = 0.213f;
		const float phase2Expected = type == VideoBusNodeType::ColorComponents ||
			type == VideoBusNodeType::MatrixMixer || type == VideoBusNodeType::VideoRouter
			? 0.917f : 0.813f;
		check(phase1Expected != phase2Expected &&
			std::abs(phase1Expected * 255.f - std::round(phase1Expected * 255.f)) > 0.1f &&
			std::abs(phase2Expected * 255.f - std::round(phase2Expected * 255.f)) > 0.1f,
			"concurrent batch tap phases use distinct non-zero non-integer-byte expectations");

		std::atomic<int> published {0}, observed {0};
		std::thread writer([&] {
			auto publishValue = [&](const VideoBusOwner& owner, VideoOutputTaps& taps, int seq, float val) {
				if (type == VideoBusNodeType::ColorComponents) {
					ColorComponentsParams p;
					p.wantedOutputs = 3u;
					p.source = ComponentSource::Picture;
					const size_t idx = seq < 0 ? (seq == -1 ? 0u : 7u) : (1u + static_cast<size_t>(seq % 6));
					p.pictureBus = colorSources[idx].id();
					videoBusPublishColorComponents(owner.id(), p);
				}
				else if (type == VideoBusNodeType::MatrixMixer) {
					MatrixMixerParams p;
					p.wantedOutputs = 3u;
					p.weight[1][0] = p.weight[1][1] = p.weight[1][2] = 0.f;
					p.offset[1] = val;
					videoBusPublishMatrixMixer(owner.id(), p);
				}
				else if (type == VideoBusNodeType::BandSeparator) {
					BandSeparatorParams p;
					p.wantedOutputs = 3u;
					p.inputBus = halfSource.id();
					p.output = BandOutput::Mask;
					p.low = val;
					p.high = 1.f;
					p.softness = 1.f;
					videoBusPublishBandSeparator(owner.id(), p);
				}
				else if (type == VideoBusNodeType::VideoRouter) {
					VideoRouterParams p;
					p.wantedOutputs = 3u;
					const size_t idx = seq < 0 ? (seq == -1 ? 0u : 7u) : (1u + static_cast<size_t>(seq % 6));
					p.sourceBus[0] = colorSources[0].id();
					p.sourceBus[1] = colorSources[idx].id();
					p.output[0].from = 0;
					p.output[1].from = 1;
					videoBusPublishRouter(owner.id(), p);
				}
				else {
					ChromaKeyerParams p;
					p.wantedOutputs = 3u;
					p.frontBus = keyFront.id();
					p.mode = ChromaKeyMode::Green;
					p.tolerance = 0.5f * val;
					p.softness = 0.5f;
					p.minSaturation = 0.15f;
					videoBusPublishChromaKeyer(owner.id(), p);
				}
				taps.publish(1, owner.id(), true);
			};
			auto stablePublication = [&](int phase, int preferred, int seq, float val) {
				VideoBusOwner owner;
				VideoOutputTaps taps;
				if (preferred) owner.claimPreferred(preferred);
				publishValue(owner, taps, seq, val);
				published.store(phase);
				while (observed.load() < phase) std::this_thread::yield();
			};
			stablePublication(1, 0, -1, phase1Expected);
			for (int i = 0; i < 1200; ++i) {
				VideoBusOwner owner;
				VideoOutputTaps taps;
				const float firstVal = 0.301f + static_cast<float>((2 * i) % 500) * 0.001f;
				const float secondVal = 0.301f + static_cast<float>((2 * i + 1) % 500) * 0.001f;
				publishValue(owner, taps, 2 * i, firstVal);
				std::this_thread::yield();
				taps.clear();
				owner.claimPreferred(16 + (i % 2));
				publishValue(owner, taps, 2 * i + 1, secondVal);
				std::this_thread::yield();
			}
			stablePublication(2, 16, -2, phase2Expected);
		});

		VideoGraphRenderer r;
		bool complete = true;
		auto readCheck = [&](float expectedExact) {
			r.beginPass();
			SignalView view;
			const auto status = r.renderSignalInPass(64, SignalRead::Native, 8, 8, view);
			if (status == Status::Ok) {
				const float v0 = view.c[0][0];
				const float vLast = view.c[0][63];
				complete &= view.pixels == 64 && v0 == vLast && v0 > 0.2f && v0 < 0.95f;
				if (expectedExact > 0.f) complete &= near(v0, expectedExact, 1e-6f);
			}
			else complete &= status == Status::Empty || status == Status::Contended;
			return status;
		};
		while (published.load() < 1) std::this_thread::yield();
		const bool initial = readCheck(phase1Expected) == Status::Ok;
		observed.store(1);
		do {
			readCheck(0.f);
		} while (published.load() < 2);
		const bool relocated = readCheck(phase2Expected) == Status::Ok;
		observed.store(2);
		writer.join();
		check(complete && initial && relocated && !videoBusIsActive(64),
			"concurrent batch tap reads survive creation, relocation and deletion with distinctive non-zero values");
	}

	// Video Filter concurrent tap publication across creation, relocation and deletion.
	{
		VideoBusOwner ramp;
		videoBusPublishCoordinate(ramp.id(), {});
		std::atomic<int> published {0}, observed {0};
		std::thread writer([&] {
			auto publishFilter = [&](const VideoBusOwner& owner, VideoOutputTaps& taps, float edgeGain) {
				VideoFilterParams p;
				p.wantedOutputs = 15u;
				p.inputBus = ramp.id();
				p.fine = 0.f;
				p.broad = 0.5f;
				p.edgeGain = edgeGain;
				p.direction = FilterDirection::Across;
				videoBusPublishFilter(owner.id(), p);
				taps.publish(3, owner.id(), true);
			};
			auto stable = [&](int phase, int preferred, float gain) {
				VideoBusOwner owner;
				VideoOutputTaps taps;
				if (preferred) owner.claimPreferred(preferred);
				publishFilter(owner, taps, gain);
				published.store(phase);
				while (observed.load() < phase) std::this_thread::yield();
			};
			stable(1, 0, 1.5f);
			for (int i = 0; i < 800; ++i) {
				VideoBusOwner owner;
				VideoOutputTaps taps;
				publishFilter(owner, taps, 1.f + static_cast<float>(i % 5));
				std::this_thread::yield();
				taps.clear();
				owner.claimPreferred(16 + (i % 2));
				publishFilter(owner, taps, 2.f + static_cast<float>(i % 4));
				std::this_thread::yield();
			}
			stable(2, 16, 3.5f);
		});
		VideoGraphRenderer r;
		bool complete = true;
		auto readCheck = [&](float expectedGain) {
			r.beginPass();
			SignalView view;
			const auto status = r.renderSignalInPass(64, SignalRead::Native, 8, 8, view);
			if (status == Status::Ok) {
				const float center = view.c[0][4];
				complete &= view.channels == 1 && view.pixels == 64 && std::isfinite(center) && center > 0.f;
				if (expectedGain > 0.f) complete &= near(center, expectedGain * 0.25f, 1e-5f);
			}
			else complete &= status == Status::Empty || status == Status::Contended;
			return status;
		};
		while (published.load() < 1) std::this_thread::yield();
		const bool initial = readCheck(1.5f) == Status::Ok;
		observed.store(1);
		do {
			readCheck(0.f);
		} while (published.load() < 2);
		const bool relocated = readCheck(3.5f) == Status::Ok;
		observed.store(2);
		writer.join();
		check(complete && initial && relocated && !videoBusIsActive(64),
			"concurrent Video Filter tap reads survive creation, relocation and deletion");
	}
}

void serviceModes() {
	VideoBusOwner coordinate, arithmeticBus;
	VideoOutputTaps taps;
	CoordinateParams coords;
	coords.wantedOutputs = 3;
	coords.rotate = 0.25f;
	videoBusPublishCoordinate(coordinate.id(), coords);
	const int y = static_cast<int>(taps.publish(1, coordinate.id(), true));
	VideoArithmeticParams p;
	p.mode = VideoArithmeticMode::Difference;
	p.aBus = coordinate.id();
	p.bBus = y;
	videoBusPublishArithmetic(arithmeticBus.id(), p);
	RenderService& threaded = renderService();
	const auto* v1 = vruBusGetApi(1);
	const auto* v2 = reinterpret_cast<const VruBusApiV2*>(vruBusGetApi(2));
	for (bool precise : {false, true}) {
		threaded.clear();
		RenderService ui;
		for (auto* service : {&ui, &threaded}) {
			service->setFullPrecision(precise);
			service->setTickSource(testTick);
			service->setTimeSource(testTime);
		}
		threaded.setThreadAutoStart(false);
		threaded.setThreadMode(true);
		int large, otherSize, probe, arithmetic;
		std::vector<uint8_t> bytes(640 * 480 * 4), derived(320 * 240 * 4);
		std::vector<float> floats(bytes.size());
		// Ask for the API float plane so the next threaded tick will keep it.
		v2->readFrameF32(y, 640, 480, floats.data(), 640 * 4);
		const auto initialDerived = threaded.derivedTotal();
		for (int frame = 0; frame < 2; ++frame) {
			++serviceTick;
			threaded.touch(&large, y, 640, 480);
			threaded.touch(&otherSize, y, 517, 213);
			threaded.touch(&probe, y, 320, 240, true);
			threaded.touch(&arithmetic, arithmeticBus.id(), 640, 480);
			threaded.runTickForTest();

			for (const auto& [owner, bus, w, h] : {std::tuple<const void*, int, int, int>{&large, y, 640, 480},
				{&otherSize, y, 517, 213}, {&arithmetic, arithmeticBus.id(), 640, 480}}) {
				const auto expected = ui.frame(bus, w, h);
				const auto actual = threaded.frame(owner, bus, w, h);
				check(expected.signal && actual.signal && *expected.pixels == *actual.pixels,
					"UI and thread mode agree on the same tick for both tap sizes and the arithmetic root");
			}

			const auto big = threaded.frame(&large, y, 640, 480);
			const auto small = threaded.touch(&probe, y, 320, 240, true);
			if (big.signal) frame_downsample::box(big.pixels->data(), 640, 480, derived.data(), 320, 240);
			const bool gotDerived = threaded.derivedTotal() == initialDerived + static_cast<uint64_t>(frame + 1);
			const bool hasExpectedBytes = *small.pixels == derived;
			check(big.signal && small.fresh && small.signal && gotDerived, "the probe gets a derived 320 by 240 image of the tap");
			check(hasExpectedBytes, "the derived tap image is a box average of the actual large frame");
			check(v1->readFrame(y, 640, 480, bytes.data(), 640 * 4) == VRU_BUS_OK &&
				big.signal && bytes == *big.pixels, "the public byte API reads the same tap picture");
			const auto floatStatus = v2->readFrameF32(y, 640, 480, floats.data(), 640 * 4);
			const size_t i = 4u * 321u;
			const float expected = precise ? 0.5f + (321.5f - 320.f) / 480.f : bytes[i] / 255.f;
			check(floatStatus == VRU_BUS_OK && near(floats[i], expected) && floats[i + 3] == 1.f,
				"the public float API reads the tap, preserves fractions in precision mode and supplies alpha");
		}
		threaded.setThreadMode(false);
		threaded.clear();
		++serviceTick;
		const size_t sample = 4u * 321u;
		const auto floatStatus = v2->readFrameF32(y, 640, 480, floats.data(), 640 * 4);
		const auto byteStatus = v1->readFrame(y, 640, 480, bytes.data(), 640 * 4);
		const auto expectedPicture = ui.frame(y, 640, 480);
		const float expected = precise ? 0.5f + (321.5f - 320.f) / 480.f : bytes[sample] / 255.f;
		check(byteStatus == VRU_BUS_OK && expectedPicture.signal && bytes == *expectedPicture.pixels &&
			floatStatus == VRU_BUS_OK && near(floats[sample], expected),
			"both public tap reads also work on the fixed UI tick");
	}
	threaded.clear();
	threaded.setTickSource(nullptr);
	threaded.setTimeSource(nullptr);
	threaded.setFullPrecision(false);
	threaded.setThreadAutoStart(true);
}

void coordinateDelayServiceModes() {
	VideoBusOwner coord, ramps, uiArithmetic, threadedArithmetic, uiDelay, threadedDelay, uiShapes, threadedShapes;
	VideoOutputTaps coordTaps, rampTaps;
	const int y = static_cast<int>(coordTaps.publish(1, coord.id(), true));
	const int diff = static_cast<int>(rampTaps.publish(4, ramps.id(), true));
	RampsParams layers;
	layers.coordXBus = coord.id();
	layers.coordYBus = y;
	layers.freqA = 1.8f;
	layers.freqB = 2.2f;
	layers.waveA = 0.66f;
	layers.axisB = 2;
	layers.wantedOutputs = 1u << 4;
	videoBusPublishRamps(ramps.id(), layers);

	RenderService ui, threaded;
	threaded.setThreadAutoStart(false);
	threaded.setThreadMode(true);
	for (auto* service : {&ui, &threaded}) {
		service->setTickSource(testTick);
		service->setTimeSource(testTime);
	}

	const int uiSlot = frameRingAllocateSlot(), threadSlot = frameRingAllocateSlot();
	int large, small, taps;
	ShapesParams shape;
	shape.coordYBus = y;
	for (bool precise : {false, true}) {
		for (auto* service : {&ui, &threaded}) service->setFullPrecision(precise);
		const int epoch = precise ? 2 : 1;
		for (int tick = 1; tick <= 6; ++tick) {
			++serviceTick;
			CoordinateParams rotation;
			rotation.rotate = tick * 0.04f;
			rotation.wantedOutputs = 3;
			videoBusPublishCoordinate(coord.id(), rotation);
			videoBusPublishFrameDelay(uiDelay.id(), uiArithmetic.id(), {uiSlot, tick, epoch, 2});
			videoBusPublishFrameDelay(threadedDelay.id(), threadedArithmetic.id(), {threadSlot, tick, epoch, 2});
			VideoArithmeticParams loop;
			loop.aBus = diff;
			loop.gain = 0.75f;
			loop.bBus = uiDelay.id();
			videoBusPublishArithmetic(uiArithmetic.id(), loop);
			loop.bBus = threadedDelay.id();
			videoBusPublishArithmetic(threadedArithmetic.id(), loop);
			shape.coordXBus = uiDelay.id();
			videoBusPublishShapes(uiShapes.id(), shape);
			shape.coordXBus = threadedDelay.id();
			videoBusPublishShapes(threadedShapes.id(), shape);

			const auto a = ui.frame(uiShapes.id(), 48, 36);
			const auto b = ui.frame(uiShapes.id(), 32, 24);
			const auto c = ui.frame(diff, 48, 36);
			threaded.touch(&large, threadedShapes.id(), 48, 36);
			threaded.touch(&small, threadedShapes.id(), 32, 24);
			threaded.touch(&taps, diff, 48, 36);
			threaded.runTickForTest();
			const auto x = threaded.frame(&large, threadedShapes.id(), 48, 36);
			const auto z = threaded.frame(&small, threadedShapes.id(), 32, 24);
			const auto d = threaded.frame(&taps, diff, 48, 36);
			check(a.signal && b.signal && c.signal && x.signal && z.signal && d.signal &&
				*a.pixels == *x.pixels && *b.pixels == *z.pixels && *c.pixels == *d.pixels,
				"UI and thread mode agree for a signed loop feeding coordinate Shapes at two sizes");
			const auto stored = frameRingReadShared(threadSlot, 0);
			check(stored && stored->width == 48 && stored->signal.channels == 1 && stored->frameCounter == tick,
				"the first size stores the signed source once per audio tick");
		}
	}
	frameRingReleaseSlot(uiSlot);
	frameRingReleaseSlot(threadSlot);
}

void delayBusReuseInPass() {
	VideoBusOwner source1, source2;
	VideoArithmeticParams p1, p2;
	p1.offset = -0.75f;
	p2.offset = 1.25f;
	videoBusPublishArithmetic(source1.id(), p1);
	videoBusPublishArithmetic(source2.id(), p2);
	const int otherSlot = frameRingAllocateSlot();
	frameRingSetCapacity(otherSlot, 2);
	std::array<float, 16> junk;
	auto churnPool = [&](float fill, int baseTick) {
		junk.fill(fill);
		SignalView v {{junk.data(), junk.data(), junk.data()}, 1, true, 16};
		for (int i = 0; i < 4; ++i) frameRingPushDelaySignal(otherSlot, 0, baseTick + i, 1, v, 4, 4);
	};
	auto seedSlot = [](int slot, float value) {
		std::array<float, 16> data;
		data.fill(value);
		SignalView v {{data.data(), data.data(), data.data()}, 1, true, 16};
		frameRingSetCapacity(slot, 2);
		frameRingPushDelaySignal(slot, 0, 1, 1, v, 4, 4);
	};
	VideoGraphRenderer r;
	SignalView view1, view2;

	// Case A: bus reused within a pass before drawDelaySources runs.
	{
		const int bus = videoBusAllocate();
		const int slot1 = frameRingAllocateSlot();
		const int slot2 = frameRingAllocateSlot();
		seedSlot(slot1, -0.75f);
		seedSlot(slot2, 2.5f);
		videoBusPublishFrameDelay(bus, source1.id(), {slot1, 2, 0, 1});
		r.beginPass();
		check(r.renderSignal(bus, SignalRead::Native, 4, 4, 0, view1) == Status::Ok && view1.c[0][0] == -0.75f,
			"delay reuse (before drawDelaySources): first delay returns its stored signed frame");
		frameRingReleaseSlot(slot1);
		videoBusRelease(bus);
		const int reused = videoBusAllocate(bus);
		videoBusPublishFrameDelay(reused, source2.id(), {slot2, 2, 0, 1});
		check(reused == bus && r.renderSignalInPass(reused, SignalRead::Native, 4, 4, view2) == Status::Ok &&
			view2.c[0][0] == 2.5f, "delay reuse (before drawDelaySources): replacement delay reads its own stored frame");
		churnPool(99.f, 10);
		const bool view1Intact = std::all_of(view1.c[0], view1.c[0] + 16, [](float x) { return x == -0.75f; });
		const auto stored2 = frameRingReadShared(slot2, 0);
		check(view1Intact, "delay reuse (before drawDelaySources): earlier SignalView survives pool reuse");
		check(stored2 && stored2->frameCounter == 2 && stored2->signal.channels == 1 && stored2->signal.v[0] == 1.25f,
			"delay reuse (before drawDelaySources): replacement delay stores its source in the same pass");
		frameRingReleaseSlot(slot2);
		videoBusRelease(reused);
	}

	// Case B: bus reused between two roots of one pass after drawDelaySources already ran.
	{
		const int bus = videoBusAllocate();
		const int slot1 = frameRingAllocateSlot();
		const int slot2 = frameRingAllocateSlot();
		seedSlot(slot1, -0.25f);
		seedSlot(slot2, 3.5f);
		videoBusPublishFrameDelay(bus, source1.id(), {slot1, 2, 0, 1});
		r.beginPass();
		check(r.renderSignalInPass(bus, SignalRead::Native, 4, 4, view1) == Status::Ok && view1.c[0][0] == -0.25f,
			"delay reuse (after drawDelaySources): first root reads and drains delay queue");
		frameRingReleaseSlot(slot1);
		videoBusRelease(bus);
		const int reused = videoBusAllocate(bus);
		videoBusPublishFrameDelay(reused, source2.id(), {slot2, 2, 0, 1});
		check(reused == bus && r.renderSignalInPass(reused, SignalRead::Native, 4, 4, view2) == Status::Ok &&
			view2.c[0][0] == 3.5f, "delay reuse (after drawDelaySources): second root reads replacement delay");
		churnPool(-77.f, 20);
		const bool view1Intact = std::all_of(view1.c[0], view1.c[0] + 16, [](float x) { return x == -0.25f; });
		const auto stored2 = frameRingReadShared(slot2, 0);
		check(view1Intact, "delay reuse (after drawDelaySources): first root SignalView survives pool reuse");
		check(stored2 && stored2->frameCounter == 2 && stored2->signal.channels == 1 && stored2->signal.v[0] == 1.25f,
			"delay reuse (after drawDelaySources): replacement delay queues and stores its source in the same pass");
		frameRingReleaseSlot(slot2);
		videoBusRelease(reused);
	}

	// Case C: signed delay borrowed as a Coordinate Processor operand (SignalStore::operands) reused by sibling tap.
	{
		VideoBusOwner consumer;
		VideoOutputTaps consumerTaps;
		const int yTap = static_cast<int>(consumerTaps.publish(1, consumer.id(), true));
		const int bus = videoBusAllocate();
		const int slot1 = frameRingAllocateSlot();
		const int slot2 = frameRingAllocateSlot();
		seedSlot(slot1, 0.25f);
		seedSlot(slot2, 0.875f);
		videoBusPublishFrameDelay(bus, source1.id(), {slot1, 2, 0, 1});
		CoordinateParams cp;
		cp.xBus = bus;
		cp.rotate = 0.25f;
		cp.wantedOutputs = 1;  // only X computed first; Y will reuse SignalStore::operands[0] later in pass
		videoBusPublishCoordinate(consumer.id(), cp);
		r.beginPass();
		SignalView cx, cy;
		check(r.renderSignalInPass(consumer.id(), SignalRead::Native, 4, 4, cx) == Status::Ok,
			"delay operand reuse: consumer X reads first delay");
		frameRingReleaseSlot(slot1);
		videoBusRelease(bus);
		const int reused = videoBusAllocate(bus);
		videoBusPublishFrameDelay(reused, source2.id(), {slot2, 2, 0, 1});
		check(reused == bus && r.renderSignalInPass(reused, SignalRead::Native, 4, 4, view2) == Status::Ok &&
			view2.c[0][0] == 0.875f, "delay operand reuse: replacement delay read in same pass");
		churnPool(-55.f, 30);
		check(r.renderSignalInPass(yTap, SignalRead::Native, 4, 4, cy) == Status::Ok &&
			near(cy.c[0][0], 0.25f), "delay operand reuse: sibling tap reusing stored operand sees original delay value");
		const auto stored2 = frameRingReadShared(slot2, 0);
		check(stored2 && stored2->frameCounter == 2 && stored2->signal.v[0] == 1.25f,
			"delay operand reuse: replacement delay still stores its source");
		frameRingReleaseSlot(slot2);
		videoBusRelease(reused);
	}
	frameRingReleaseSlot(otherSlot);
}

void rampsLateTapOperands() {
	constexpr int w = 16, h = 8;
	VideoBusOwner ramps, coordInput, modInput;
	VideoOutputTaps taps;
	const int aBus = static_cast<int>(taps.publish(1, ramps.id(), true));
	VideoGraphRenderer r;
	VideoFrame busPic;
	SignalView view;

	// Order 1: BUS rendered with wantedOutputs == 0 and inactive X IN; X IN publishes; A OUT read in same pass.
	videoBusClear(coordInput.id());
	RampsParams p;
	p.coordXBus = coordInput.id();
	p.wantedOutputs = 0;
	videoBusPublishRamps(ramps.id(), p);
	r.beginPass();
	check(r.renderBusInPass(ramps.id(), w, h, busPic) == Status::Ok, "late tap order 1: BUS renders with absent X");
	VideoArithmeticParams constant;
	constant.offset = 0.75f;
	videoBusPublishArithmetic(coordInput.id(), constant);
	p.wantedOutputs = 1u << 1;
	videoBusPublishRamps(ramps.id(), p);
	check(r.renderSignalInPass(aBus, SignalRead::Native, w, h, view) == Status::Ok &&
		near(view.c[0][0], 0.5f / w) && near(view.c[0][w - 1], (w - 0.5f) / w),
		"late tap order 1: A OUT keeps the absent X from the BUS read");

	// Order 2: A OUT rendered first with wantedOutputs == 0 and inactive X IN; X IN publishes and wantedOutputs becomes nonzero; BUS read in same pass.
	videoBusClear(coordInput.id());
	p.wantedOutputs = 0;
	videoBusPublishRamps(ramps.id(), p);
	r.beginPass();
	check(r.renderSignalInPass(aBus, SignalRead::Native, w, h, view) == Status::Ok && near(view.c[0][0], 0.5f / w),
		"late tap order 2: A OUT renders with absent X");
	videoBusPublishArithmetic(coordInput.id(), constant);
	p.wantedOutputs = 1u << 1;
	videoBusPublishRamps(ramps.id(), p);
	check(r.renderBusInPass(ramps.id(), w, h, busPic) == Status::Ok && busPic[0] < 16 && busPic[(w - 1) * 4] > 220,
		"late tap order 2: BUS keeps the absent X from the A OUT read");

	// MOD IN becoming available between BUS (wantedOutputs == 0) and late A OUT read.
	videoBusClear(modInput.id());
	RampsParams pm;
	pm.modBusId = modInput.id();
	pm.modAmount = 0.5f;
	pm.wantedOutputs = 0;
	videoBusPublishRamps(ramps.id(), pm);
	r.beginPass();
	check(r.renderBusInPass(ramps.id(), w, h, busPic) == Status::Ok, "late tap MOD: BUS renders with absent MOD IN");
	constant.offset = 1.f;
	videoBusPublishArithmetic(modInput.id(), constant);
	pm.wantedOutputs = 1u << 1;
	videoBusPublishRamps(ramps.id(), pm);
	check(r.renderSignalInPass(aBus, SignalRead::Native, w, h, view) == Status::Ok &&
		near(view.c[0][0], 0.5f / w), "late tap MOD: A OUT keeps absent MOD IN from the BUS read");
}

void rampsSelfPatchAndCycles() {
	constexpr int w = 32, h = 16;
	VideoBusOwner ramps, middle, src;
	VideoOutputTaps taps;
	std::array<int, 4> tapBus;
	for (int i = 0; i < 4; ++i) tapBus[i] = static_cast<int>(taps.publish(i + 1, ramps.id(), true));
	VideoGraphRenderer r;
	VideoFrame reference, picture;
	RampsParams base;
	base.mix = 1;
	base.wantedOutputs = 0x1e;
	videoBusPublishRamps(ramps.id(), base);
	r.beginPass();
	check(r.renderBusInPass(ramps.id(), w, h, reference) == Status::Ok, "unpatched Ramps reference renders");

	for (const auto& [cx, cy, label] : {
		std::tuple{tapBus[0], 0, "A OUT -> X IN matches unpatched Ramps byte for byte"},
		std::tuple{0, tapBus[1], "B OUT -> Y IN matches unpatched Ramps byte for byte"},
		std::tuple{tapBus[2], 0, "SUM -> X IN with Y open matches unpatched Ramps byte for byte"}}) {
		auto p = base;
		p.coordXBus = cx;
		p.coordYBus = cy;
		videoBusPublishRamps(ramps.id(), p);
		r.beginPass();
		check(r.renderBusInPass(ramps.id(), w, h, picture) == Status::Ok && picture == reference, label);
	}

	for (uint32_t wanted : {0u, 0x1eu}) {
		auto p = base;
		p.wantedOutputs = wanted;
		p.modBusId = tapBus[0];
		p.modAmount = 1.f;
		videoBusPublishRamps(ramps.id(), p);
		r.beginPass();
		SignalView view;
		check(r.renderBusInPass(ramps.id(), w, h, picture) == Status::Ok && picture == reference &&
			r.renderSignalInPass(tapBus[0], SignalRead::Native, w, h, view) == Status::Ok &&
			near(view.c[0][0], 0.5f / w),
			"Ramps tap into own MOD IN is absent and matches unpatched Ramps");
	}

	// Loop through another module: Ramps A OUT -> Video Arithmetic -> Ramps X IN and MOD IN.
	VideoArithmeticParams pass;
	pass.aBus = tapBus[0];
	videoBusPublishArithmetic(middle.id(), pass);
	for (bool viaMod : {false, true}) {
		VideoGraphRenderer fallbackRenderer;
		videoBusPublishRamps(ramps.id(), base);
		const VideoFrame good = fallbackRenderer.renderBus(ramps.id(), w, h);
		auto loop = base;
		if (viaMod) {
			loop.modBusId = middle.id();
			loop.modAmount = 0.5f;
		}
		else {
			loop.coordXBus = middle.id();
		}
		videoBusPublishRamps(ramps.id(), loop);
		const VideoFrame held = fallbackRenderer.renderBus(ramps.id(), w, h);
		check(fallbackRenderer.hasCycle() && fallbackRenderer.hasSignal() && held == good,
			viaMod ? "Ramps A OUT -> Arithmetic -> Ramps MOD IN is a cycle with last-good fallback"
				: "Ramps A OUT -> Arithmetic -> Ramps X IN is a cycle with last-good fallback");
	}

	// Depth 16 / 17 through Ramps taps.
	videoBusPublishShapes(src.id(), {});
	auto p = base;
	p.coordXBus = src.id();
	videoBusPublishRamps(ramps.id(), p);
	std::array<VideoBusOwner, 16> chain;
	int input = tapBus[0];
	for (const auto& node : chain) {
		videoBusPublishRotator(node.id(), input, {});
		input = node.id();
	}
	for (bool prefill : {false, true}) {
		r.beginPass();
		if (prefill) check(r.renderBusInPass(tapBus[0], 8, 8, picture) == Status::Ok, "pre-cache Ramps tap subtree");
		check(r.renderBusInPass(chain[14].id(), 8, 8, picture) == Status::Ok, "depth 16 through a Ramps tap succeeds");
		check(r.renderBusInPass(chain[15].id(), 8, 8, picture) == Status::Cycle, "depth 17 through a Ramps tap is a cycle");
	}
}

void rampsNanContainment() {
	VideoBusOwner ramps, mod;
	VideoOutputTaps taps;
	std::array<int, 4> tapBus;
	for (int i = 0; i < 4; ++i) tapBus[i] = static_cast<int>(taps.publish(i + 1, ramps.id(), true));
	videoBusPublishShapes(mod.id(), {});
	const float nan = std::numeric_limits<float>::quiet_NaN();
	const float inf = std::numeric_limits<float>::infinity();
	VideoGraphRenderer r;
	for (float bad : {nan, inf, -inf}) {
		for (int axis = 0; axis < 4; ++axis) {
			RampsParams p;
			p.axisA = p.axisB = axis;
			p.freqA = p.freqB = bad;
			p.phaseA = p.phaseB = bad;
			p.waveA = p.waveB = bad;
			p.modBusId = mod.id();
			p.modAmount = bad;
			p.wantedOutputs = 0x1e;
			videoBusPublishRamps(ramps.id(), p);
			r.beginPass();
			bool ok = true;
			for (int i = 0; i < 4; ++i) {
				SignalView v;
				ok &= r.renderSignalInPass(tapBus[i], SignalRead::Native, 8, 8, v) == Status::Ok;
				for (size_t k = 0; ok && k < 64; ++k) ok &= std::isfinite(v.c[0][k]) && std::abs(v.c[0][k]) <= kSignalLimit;
			}
			check(ok, "Ramps taps contain nonfinite params within +-1024");
		}
	}
}

void rampsUnreadTapNoStoreChurn() {
	VideoBusOwner ramps, coord, mod;
	VideoOutputTaps taps;
	const int aBus = static_cast<int>(taps.publish(1, ramps.id(), true));
	videoBusPublishCoordinate(coord.id(), {});
	videoBusPublishShapes(mod.id(), {});
	VideoGraphRenderer r;
	VideoFrame pic;
	RampsParams p;
	p.wantedOutputs = 0x1e;
	videoBusPublishRamps(ramps.id(), p);
	for (int pass = 0; pass < 3; ++pass) {
		r.beginPass();
		check(r.renderBusInPass(ramps.id(), 16, 8, pic) == Status::Ok &&
			!VideoGraphRendererTestAccess::hasStore(r, ramps.id()),
			"Ramps BUS with unread connected taps creates no SignalStore");
	}
	p.coordXBus = coord.id();
	p.modBusId = mod.id();
	p.modAmount = 0.25f;
	videoBusPublishRamps(ramps.id(), p);
	for (int pass = 0; pass < 3; ++pass) {
		r.beginPass();
		check(r.renderBusInPass(ramps.id(), 16, 8, pic) == Status::Ok &&
			!VideoGraphRendererTestAccess::hasStore(r, ramps.id()),
			"coordinate+MOD Ramps BUS with unread connected taps creates no SignalStore");
	}
	SignalView view;
	check(r.renderSignalInPass(aBus, SignalRead::Native, 16, 8, view) == Status::Ok &&
		VideoGraphRendererTestAccess::hasStore(r, ramps.id()),
		"reading a tap creates the SignalStore on demand");
}

void threadModeLargestSizeStoresDelay() {
	VideoBusOwner src, delay, ramps;
	videoBusPublishCoordinate(src.id(), {});
	RampsParams rp;
	rp.coordXBus = delay.id();
	videoBusPublishRamps(ramps.id(), rp);
	for (bool smallFirst : {true, false}) {
		const int slot = frameRingAllocateSlot();
		videoBusPublishFrameDelay(delay.id(), src.id(), {slot, 1, 0, 1});
		RenderService svc;
		svc.setThreadAutoStart(false);
		svc.setThreadMode(true);
		svc.setTickSource(testTick);
		svc.setTimeSource(testTime);
		int previewOwner = 0, displayOwner = 0;
		++serviceTick;
		if (smallFirst) {
			svc.touch(&previewOwner, ramps.id(), 128, 96);
			svc.touch(&displayOwner, ramps.id(), 640, 480);
		}
		else {
			svc.touch(&displayOwner, ramps.id(), 640, 480);
			svc.touch(&previewOwner, ramps.id(), 128, 96);
		}
		svc.runTickForTest();
		const auto stored = frameRingReadShared(slot, 0);
		check(stored && stored->width == 640 && stored->height == 480,
			smallFirst ? "thread mode stores 640x480 delay frame even when 128x96 registered first"
				: "thread mode stores 640x480 delay frame when 640x480 registered first");
		frameRingReleaseSlot(slot);
	}
}

void rampsLayerBAndPolarTaps() {
	constexpr int w = 40, h = 24;
	VideoBusOwner ramps, coord;
	VideoOutputTaps taps, coordTaps;
	std::array<int, 4> tapBus;
	for (int i = 0; i < 4; ++i) tapBus[i] = static_cast<int>(taps.publish(i + 1, ramps.id(), true));
	const int yBus = static_cast<int>(coordTaps.publish(1, coord.id(), true));
	CoordinateParams identity;
	identity.wantedOutputs = 3;
	videoBusPublishCoordinate(coord.id(), identity);
	VideoGraphRenderer r;
	r.setFullPrecision(true);

	constexpr double tau = 6.2831853071795864769;
	auto axisCoord = [&](int axis, int col, int row) {
		const double x = (col + 0.5) / w;
		const double y = (row + 0.5) / h;
		if (axis == 0) return x;
		if (axis == 1) return y;
		const double dx = (x - 0.5) * w;
		const double dy = (y - 0.5) * h;
		if (axis == 2) return std::hypot(dx, dy) / (std::min(w, h) * 0.5);
		const double turn = std::atan2(dy, dx) / tau;
		return turn - std::floor(turn);
	};

	for (int axisA : {0, 2, 3}) {
		for (int axisB : {1, 2, 3}) {
			for (int mix : {1, 2, 3}) {
				RampsParams p;
				p.axisA = axisA;
				p.freqA = 1.6f;
				p.phaseA = 0.21f;
				p.waveA = 0.25f;
				p.axisB = axisB;
				p.freqB = 2.75f;
				p.phaseB = 0.37f;
				p.waveB = 0.6f;
				p.mix = mix;
				p.coordXBus = coord.id();
				p.coordYBus = yBus;
				p.wantedOutputs = 0x1e;
				videoBusPublishRamps(ramps.id(), p);
				r.beginPass();
				std::array<SignalView, 4> out;
				VideoFrame pic;
				bool ok = r.renderBusInPass(ramps.id(), w, h, pic, true) == Status::Ok && pic.precise.size() == w * h * 4u;
				for (int i = 0; i < 4; ++i) ok &= r.renderSignalInPass(tapBus[i], SignalRead::Native, w, h, out[i]) == Status::Ok;
				for (int row = 0; ok && row < h; ++row) {
					for (int col = 0; ok && col < w; ++col) {
						const size_t i = static_cast<size_t>(row) * w + col;
						const double aRef = waveReference(axisCoord(axisA, col, row) * p.freqA + p.phaseA, p.waveA);
						const double bRef = waveReference(axisCoord(axisB, col, row) * p.freqB + p.phaseB, p.waveB);
						double busRef = aRef;
						if (mix == 1) busRef = 0.5 * (aRef + bRef);
						else if (mix == 2) busRef = 0.5 + 0.5 * (aRef - bRef);
						else if (mix == 3) busRef = aRef * bRef;
						ok &= near(out[0].c[0][i], static_cast<float>(aRef), 2e-5f) &&
							near(out[1].c[0][i], static_cast<float>(bRef), 2e-5f) &&
							near(out[2].c[0][i], static_cast<float>(aRef + bRef), 2e-5f) &&
							near(out[3].c[0][i], static_cast<float>(aRef - bRef), 2e-5f) &&
							near(pic.precise[i * 4] / 255.f, static_cast<float>(busRef), 2e-5f);
					}
				}
				check(ok, "Layer B non-default FREQ/PHASE and radial/angle axes match BUS maths and reference on all taps");
			}
		}
	}
}

void texturePictures() {
	using namespace texture_math;
	check(timeKey(1, 0, 0) == 0x5a8b8151u && timeKey(1, 0, uint32_t(-1)) == 0x91e04bd7u &&
		timeKey(1, 1, 0) == 0x11fc26fcu && timeKey(2, 0, 0) == 0x5dc73b2fu, "texture time keys");
	check(near(latticeValue(0, 0, timeKey(1, 0, 0)), 0.27532977f) &&
		near(latticeValue(1, 0, timeKey(1, 0, 0)), 0.47350985f) &&
		near(latticeValue(0, 1, timeKey(1, 0, 0)), 0.17353278f) &&
		near(latticeValue(-1, -1, timeKey(1, 0, 0)), 0.49418336f) &&
		near(latticeValue(0, 0, timeKey(1, 1, 0)), 0.33851951f), "texture lattice samples");
	const auto start = weights(0.0, 1.0), middle = weights(0.5, 1.0);
	check(near(start[0], 0.707107f) && near(start[1], 0.707107f) && start[2] == 0.f &&
		near(middle[0], 0.162221f) && near(middle[1], 0.973329f) && near(middle[2], 0.162221f),
		"texture normalized spline weights");

	VideoBusOwner owner;
	VideoOutputTaps taps;
	const int a = static_cast<int>(taps.publish(1, owner.id(), true));
	const int b = static_cast<int>(taps.publish(2, owner.id(), true));
	VideoGraphRenderer renderer, big;
	SignalView view;
	TextureParams p;
	p.offset = 0.f;
	p.width = p.height = static_cast<float>(std::log(270.0) / std::log(4320.0));
	const auto render = [&](int bus, int width, int height) {
		videoBusPublishTexture(owner.id(), p);
		renderer.beginPass();
		return renderer.renderSignalInPass(bus, SignalRead::Native, width, height, view) == Status::Ok;
	};
	p.soft = 0.f;
	check(render(owner.id(), 8, 6) && near(view.c[0][28], 0.190914f, 1e-5f), "texture hard-block picture sample");
	p.soft = 1.f;
	check(render(owner.id(), 8, 6) && near(view.c[0][28], -0.008940f, 1e-5f) &&
		near(view.c[0][0], -0.308153f, 1e-5f) && near(view.c[0][47], 0.249494f, 1e-5f),
		"texture soft picture samples");
	check(render(b, 8, 6) && near(view.c[0][28], -0.036124f, 1e-5f), "texture second field picture sample");
	p.timeCell = 1;
	p.timePart = 0x80000000u;
	check(render(owner.id(), 8, 6) && near(view.c[0][28], -0.225124f, 1e-5f), "texture fractional time sample");

	p.color = 1.f;
	p.wantedOutputs = 0;
	check(render(owner.id(), 320, 240) && view.channels == 3, "texture BUS uses three planes in colour");
	const SignalView small = view;
	check(VideoGraphRendererTestAccess::capacity(renderer, owner.id(), 1) == 0,
		"texture unrequested tap has no plane");
	big.beginPass();
	SignalView large;
	check(big.renderSignalInPass(owner.id(), SignalRead::Native, 960, 720, large) == Status::Ok,
		"texture renders at a second size");
	float error = 0.f;
	for (int y = 0; y < 240; ++y)
		for (int x = 0; x < 320; ++x)
			for (int c = 0; c < 3; ++c)
				error = std::max(error, std::abs(small.c[c][y * 320 + x] - large.c[c][(3 * y + 1) * 960 + 3 * x + 1]));
	check(error < 1e-4f, "same texture at coincident centres of two sizes");
	p.seed = 211;
	videoBusPublishTexture(owner.id(), p);
	for (const auto& [bus, channel] : {std::pair{a, 0}, std::pair{b, 1}}) {
		check(renderer.renderSignalInPass(bus, SignalRead::Native, 320, 240, view) == Status::Ok && view.channels == 1 &&
			std::equal(view.c[0], view.c[0] + view.pixels, small.c[channel]), "late texture tap holds original BUS snapshot");
	}
	p.wantedOutputs = 7u;
	check(render(b, 23, 17) && renderer.renderSignalInPass(a, SignalRead::Native, 23, 17, view) == Status::Ok &&
		renderer.renderSignalInPass(owner.id(), SignalRead::Native, 23, 17, view) == Status::Ok &&
		renderer.busRenderCount(owner.id()) == 1 && renderer.busRenderCount(a) == 0 && renderer.busRenderCount(b) == 0,
		"texture connected outputs share one owner evaluation when a tap leads");
	for (int i = 0; i < 120; ++i) renderer.beginPass();
	check(!VideoGraphRendererTestAccess::hasStore(renderer, owner.id()), "texture unused planes expire");

	p = {};
	p.width = p.height = static_cast<float>(std::log(270.0) / std::log(4320.0));
	check(render(owner.id(), 8, 8), "texture repeatable drift reference");
	std::vector<float> reference(view.c[0], view.c[0] + view.pixels);
	p.driftXCell = 1;
	check(render(owner.id(), 8, 8), "texture whole-grain drift");
	for (int y = 0; y < 8; ++y)
		for (int x = 2; x < 8; ++x)
			check(near(reference[y * 8 + x - 2], view.c[0][y * 8 + x]), "texture drift tracks grain coordinates");
	p.driftXCell = uint32_t(-1);
	p.driftXPart = uint32_t(-1);
	p.timeCell = uint32_t(-1);
	p.timePart = uint32_t(-1);
	check(render(owner.id(), 8, 8) && std::equal(reference.begin(), reference.end(), view.c[0],
		[](float left, float right) { return near(left, right); }), "texture stays continuous at wrapped drift and time");

	p = {};
	p.width = p.height = 0.12f;
	p.offset = 0.f;
	check(render(owner.id(), 320, 240), "texture renders the first field for correlation");
	const std::vector<float> previous(view.c[0], view.c[0] + view.pixels);
	p.timeCell = 4;
	check(render(owner.id(), 320, 240), "texture renders the next field at full RATE");
	double product = 0.0, energyA = 0.0, energyB = 0.0;
	for (size_t i = 0; i < view.pixels; ++i) {
		product += previous[i] * view.c[0][i];
		energyA += previous[i] * previous[i];
		energyB += view.c[0][i] * view.c[0][i];
	}
	check(std::abs(product) / std::sqrt(energyA * energyB) < 0.02, "texture successive full-RATE fields are uncorrelated");
	p.offset = 0.5f;
	for (float softness : {0.f, 0.5f, 1.f}) {
		p.soft = softness;
		check(render(owner.id(), 640, 480), "texture renders variance sample");
		double mean = 0.0, sumSquares = 0.0;
		for (size_t i = 0; i < view.pixels; ++i) {
			const double sample = view.c[0][i];
			mean += sample;
			sumSquares += sample * sample;
		}
		mean /= view.pixels;
		check(std::abs(mean - p.offset) < 0.01 && std::abs(std::sqrt(sumSquares / view.pixels - mean * mean) - 0.289) < 0.01,
			"texture offset and deviation are consistent at each softness");
	}
	for (bool horizontal : {false, true}) {
		p.width = horizontal ? 0.8f : 0.12f;
		p.height = horizontal ? 0.12f : 0.8f;
		check(render(owner.id(), 320, 240), "texture renders directional grain sample");
		double dx = 0.0, dy = 0.0;
		for (int y = 1; y < 240; ++y)
			for (int x = 1; x < 320; ++x) {
				const size_t i = static_cast<size_t>(y) * 320 + x;
				dx += std::abs(view.c[0][i] - view.c[0][i - 1]);
				dy += std::abs(view.c[0][i] - view.c[0][i - 320]);
			}
		check(horizontal ? dx < dy * 0.1 : dy < dx * 0.1, "texture adjusts grain separately in each direction");
	}
}

void textureServiceModes() {
	VideoBusOwner owner;
	VideoOutputTaps taps;
	const int b = static_cast<int>(taps.publish(2, owner.id(), true));
	RenderService ui, thread;
	thread.setThreadAutoStart(false);
	thread.setThreadMode(true);
	ui.setTickSource(testTick);
	thread.setTickSource(testTick);
	thread.setTimeSource(testTime);
	TextureParams p;
	p.wantedOutputs = 7u;
	p.color = 1.f;
	p.offset = 0.15f;
	for (bool precise : {false, true}) {
		ui.setFullPrecision(precise);
		thread.setFullPrecision(precise);
		for (int field = 0; field < 3; ++field) {
			p.timeCell = static_cast<uint32_t>(field) * 4u;
			videoBusPublishTexture(owner.id(), p);
			++serviceTick;
			int large, small;
			thread.touch(&large, owner.id(), 96, 72);
			thread.touch(&small, b, 32, 24);
			thread.runTickForTest();
			for (const auto& [token, bus, width, height] : {std::tuple<const void*, int, int, int>{&large, owner.id(), 96, 72},
				{&small, b, 32, 24}}) {
				const auto a = ui.frame(bus, width, height);
				const auto t = thread.frame(token, bus, width, height);
				check(a.signal && t.signal && *a.pixels == *t.pixels, "texture service mode parity at a fixed field");
			}
			thread.forget(&large);
			thread.forget(&small);
		}
	}
}

void routerPictures() {
	using namespace video_router;
	struct SwitchPoint { int count; float soft, control; std::array<float, 4> weight; };
	const SwitchPoint points[] {
		{4, 0.f, 0.2f, {1, 0, 0, 0}}, {4, 0.f, 0.25f, {0, 1, 0, 0}},
		{4, 0.f, 1.f, {0, 0, 0, 1}}, {4, 0.5f, 0.2f, {0.9f, 0.1f, 0, 0}},
		{4, 0.5f, 0.25f, {0.5f, 0.5f, 0, 0}}, {4, 1.f, 0.3125f, {0.25f, 0.75f, 0, 0}},
		{3, 0.f, 0.34f, {0, 1, 0, 0}}, {2, 0.f, 0.5f, {0, 1, 0, 0}}
	};
	for (const auto& p : points) {
		const auto selection = select(p.count, p.control, p.soft > 0.f ? 1.0 / p.soft : 0.0);
		std::array<float, 4> weights {};
		weights[selection.first] = 1.f - selection.fade;
		weights[selection.second] += selection.fade;
		check(std::equal(weights.begin(), weights.end(), p.weight.begin(),
			[](float a, float b) { return near(a, b); }), "router control division and soft weights");
	}

	VideoBusOwner owner, control;
	VideoOutputTaps taps;
	const int tap = static_cast<int>(taps.publish(1, owner.id(), true));
	std::array<VideoBusOwner, 4> source, levels;
	videoBusPublishCoordinate(control.id(), {});
	for (int i = 0; i < 4; ++i) batchConstant(levels[i].id(), 0.25f * i);
	VideoRouterParams p;
	p.wantedOutputs = 3u;
	for (int i = 0; i < 4; ++i) {
		ColorComponentsParams color;
		color.source = ComponentSource::RGB;
		for (int c = 0; c < 3; ++c) color.rgbBus[c] = levels[(i + c) % 4].id();
		videoBusPublishColorComponents(source[i].id(), color);
		p.sourceBus[i] = source[i].id();
	}
	for (auto& out : p.output) {
		out.controlBus = control.id();
		out.softness = 0.f;
	}
	VideoGraphRenderer render;
	SignalView picture;
	const auto read = [&](int bus, int depth = 0) {
		return render.renderSignal(bus, SignalRead::Native, 8, 4, depth, picture);
	};
	const auto publish = [&] {
		videoBusPublishRouter(owner.id(), p);
		render.beginPass();
	};
	publish();
	for (const auto& [bus, shift] : {std::pair{tap, 1}, std::pair{owner.id(), 0}}) {
		check(read(bus) == Status::Ok && picture.channels == 3, "router both arrangements have RGB pictures");
		for (int x = 0; x < 8; ++x)
			for (int c = 0; c < 3; ++c)
				check(picture.c[c][x] == 0.25f * ((x / 2 + shift + c) % 4), "router's two maps rotate the same four columns");
	}
	check(render.busRenderCount(owner.id()) == 1 && render.busRenderCount(tap) == 0 &&
		render.busRenderCount(control.id()) == 1, "router resolves one shared control and owner evaluation");
	for (const auto& bus : source) check(render.busRenderCount(bus.id()) == 1, "router draws each shared source once");

	for (int i = 0; i < 4; ++i) p.sourceBus[i] = source[i].id();
	p.output[1].controlBus = 0;
	p.wantedOutputs = 1;
	p.output[0].controlBus = 0;
	publish();
	check(read(owner.id()) == Status::Ok && render.busRenderCount(source[0].id()) == 1 &&
		render.busRenderCount(source[1].id()) == 0 && render.busRenderCount(source[2].id()) == 0 &&
		render.busRenderCount(source[3].id()) == 0, "router Switch without control draws only FROM");

	p.sourceBus[1] = p.sourceBus[3] = 0;
	p.output[0].from = 1;
	p.output[0].controlBus = control.id();
	publish();
	check(read(owner.id()) == Status::Ok && picture.c[0][0] == 0.5f && picture.c[0][7] == 0.f,
		"router with only A and C starts from C when FROM B");
	p.output[0].controlBus = 0;
	publish();
	check(read(owner.id()) == Status::Ok && picture.channels == 1 && picture.c[0][0] == 0.f, "router empty FROM is mono black");
	p.output[0].controlBus = levels[0].id();
	p.output[0].from = 0;
	videoBusClear(levels[0].id());
	publish();
	check(read(owner.id()) == Status::Ok && render.busRenderCount(source[2].id()) == 0,
		"router a control without a picture falls back to FROM");

	struct StackPoint { std::array<float, 4> level; float soft, result; };
	const StackPoint stacks[] {
		{{0.8f, 0.6f, 0.4f, 0.2f}, 0.f, 0.8f}, {{0.05f, 0.6f, 0.4f, 0.2f}, 0.f, 0.6f},
		{{0.05f, 0.1f, 0.4f, 0.2f}, 0.f, 0.4f}, {{0.f, 0.f, 0.f, -0.5f}, 0.f, -0.5f},
		{{0.2f, 0.6f, 0.4f, 0.2f}, 0.2f, 0.4f}, {{0.2f, 0.2f, 0.2f, 0.8f}, 0.2f, 0.275f},
		{{1.5f, 0.6f, 0.4f, 0.2f}, 0.2f, 1.5f}
	};
	p.output[0].mode = RouterMode::Stack;
	p.output[0].controlBus = owner.id();
	for (const auto& values : stacks) {
		p.output[0].softness = values.soft;
		for (int i = 0; i < 4; ++i) {
			batchConstant(source[i].id(), values.level[i]);
			p.sourceBus[i] = source[i].id();
		}
		publish();
		check(read(owner.id()) == Status::Ok && picture.channels == 1 && near(picture.c[0][0], values.result),
			"router stack weights, signed solid background and exact winner");
		for (const auto& bus : source) check(render.busRenderCount(bus.id()) == 1, "router Stack draws every patched source");
	}

	p = {};
	p.wantedOutputs = 3;
	p.sourceBus[0] = levels[1].id();
	ColorComponentsParams rgb;
	rgb.source = ComponentSource::RGB;
	rgb.rgbBus[0] = levels[2].id();
	videoBusPublishColorComponents(source[1].id(), rgb);
	p.sourceBus[1] = source[1].id();
	publish();
	check(read(owner.id()) == Status::Ok && picture.channels == 1 && read(tap) == Status::Ok && picture.channels == 3,
		"router outputs may have different channel counts");
	p.sourceBus[0] = owner.id();
	p.sourceBus[1] = tap;
	publish();
	check(read(tap) == Status::Ok && picture.c[0][0] == 0.f && read(owner.id()) == Status::Ok && picture.c[0][0] == 0.f,
		"router direct primary and tap self-patches each give black");
	p.wantedOutputs = 1;
	p.sourceBus[0] = levels[1].id();
	p.sourceBus[3] = source[3].id();
	VideoArithmeticParams loop;
	loop.aBus = owner.id();
	videoBusPublishArithmetic(source[3].id(), loop);
	publish();
	check(read(owner.id()) == Status::Ok && render.busRenderCount(source[3].id()) == 0, "router skips an unselected cycle");
	p.output[0].from = 3;
	publish();
	check(read(owner.id()) == Status::Cycle, "router reports the cycle when its source is selected");
	VideoBusOwner delay;
	const int delaySlot = frameRingAllocateSlot();
	videoBusPublishFrameDelay(delay.id(), owner.id(), {delaySlot, 1, 0, 1});
	p.sourceBus[3] = delay.id();
	publish();
	check(render.renderSignalInPass(owner.id(), SignalRead::Native, 8, 4, picture) == Status::Ok,
		"router's corresponding loop renders through Frame Delay");
	frameRingReleaseSlot(delaySlot);

	std::array<VideoBusOwner, 15> chain;
	int last = levels[1].id();
	for (const auto& stage : chain) {
		VideoArithmeticParams copy;
		copy.aBus = last;
		videoBusPublishArithmetic(stage.id(), copy);
		last = stage.id();
	}
	p.wantedOutputs = 3u;
	p.output[0].from = 0;
	p.sourceBus[1] = last;
	publish();
	check(read(owner.id()) == Status::Ok && read(tap) == Status::Ok && near(picture.c[0][0], 0.25f) &&
		render.busRenderCount(source[3].id()) == 0 && render.busRenderCount(levels[1].id()) == 1,
		"router depth-16 source on wanted OUT 2 shares its leaf source with OUT 1");
	check(read(tap, 1) == Status::Cycle, "router retains depth-16 subtree limit on repeated read");
	VideoBusOwner ordinary;
	videoBusPublishRotator(ordinary.id(), owner.id(), {});
	VideoFrame cached;
	publish();
	check(render.renderBusInPass(owner.id(), 8, 4, cached) == Status::Ok && read(tap) == Status::Ok &&
		render.renderBusInPass(ordinary.id(), 8, 4, cached) == Status::Cycle,
		"router depth-16 limit also counts through a previously memoized ordinary picture");
	publish();
	check(read(tap, 1) == Status::Cycle && read(tap) == Status::Ok, "router depth 17 rejects fresh and shallow retry succeeds");
}

void routerStackNeutralBoundaries() {
	VideoBusOwner mono, rgb, bg, rMono, rRgb;
	batchConstant(bg.id(), -0.5f);
	VideoGraphRenderer renderer;

	auto checkBoundary = [&](float level, float key) {
		batchConstant(mono.id(), level);
		ColorComponentsParams cp;
		cp.source = ComponentSource::RGB;
		cp.rgbBus[0] = cp.rgbBus[1] = cp.rgbBus[2] = mono.id();
		videoBusPublishColorComponents(rgb.id(), cp);

		VideoRouterParams pm;
		pm.wantedOutputs = 1u;
		pm.sourceBus[0] = mono.id();
		pm.sourceBus[1] = bg.id();
		pm.output[0].mode = RouterMode::Stack;
		pm.output[0].from = 0;
		pm.output[0].key = key;
		pm.output[0].softness = 0.f;
		videoBusPublishRouter(rMono.id(), pm);

		auto pr = pm;
		pr.sourceBus[0] = rgb.id();
		videoBusPublishRouter(rRgb.id(), pr);

		renderer.beginPass();
		const auto m = batchSample(renderer, rMono.id()).rgb[0];
		const auto r = batchSample(renderer, rRgb.id()).rgb[0];
		return m == r;
	};

	bool allMatch = true;
	for (float level : {0.1f, 0.25f, 1.f / 3.f, 0.3f, 0.6f, 2.f / 3.f, 0.7f, 0.75f, 0.9f, 1.f}) {
		allMatch &= checkBoundary(level, level);
		allMatch &= checkBoundary(level, std::nextafter(level, 0.f));
	}
	for (int i = 1; i <= 255; ++i) {
		const float level = i / 255.f;
		allMatch &= checkBoundary(level, level);
		allMatch &= checkBoundary(level, std::nextafter(level, 0.f));
	}
	check(allMatch, "Video Router Stack keys neutral RGB identically to mono at hard KEY boundaries under release flags");
}

void routerNoLateExpansion() {
	// 1. Reviewer's cycle scenario: Rotator fed by OUT 2 and returning to A,
	// OUT 1 selecting A with no cable (wantedOutputs = 2), OUT 2 selecting valid B.
	// Both read orders must report Status::Cycle.
	{
		VideoBusOwner owner, rotator, validB;
		VideoOutputTaps taps;
		const int out2 = static_cast<int>(taps.publish(1, owner.id(), true));
		batchConstant(validB.id(), 0.5f);
		videoBusPublishRotator(rotator.id(), out2, {});

		VideoRouterParams p;
		p.wantedOutputs = 2u; // OUT 1 has no cable; only OUT 2 is cabled.
		p.sourceBus[0] = rotator.id();
		p.sourceBus[1] = validB.id();
		p.output[0].from = 0;
		p.output[1].from = 1;
		videoBusPublishRouter(owner.id(), p);

		VideoGraphRenderer r;
		VideoFrame picA, picB;
		// Order 1: Rotator first, then OUT 1.
		r.beginPass();
		const auto rotFirst = r.renderBusInPass(rotator.id(), 8, 8, picA);
		const auto out1After = r.renderBusInPass(owner.id(), 8, 8, picB);
		check(rotFirst == Status::Cycle && out1After == Status::Cycle,
			"router loop on uncabled OUT 1 reports Cycle when Rotator is read first");

		// Order 2: OUT 1 first, then Rotator.
		r.beginPass();
		const auto out1First = r.renderBusInPass(owner.id(), 8, 8, picA);
		const auto rotAfter = r.renderBusInPass(rotator.id(), 8, 8, picB);
		check(out1First == Status::Cycle && rotAfter == Status::Cycle,
			"router loop on uncabled OUT 1 reports Cycle when OUT 1 is read first");

		// Same scenario through RenderService + public API in one tick.
		RenderService& svc = renderService();
		svc.clear();
		svc.setTickSource(testTick);
		svc.setTimeSource(testTime);
		const auto* api = vruBusGetApi(1);
		std::vector<uint8_t> apiBuf(8 * 8 * 4);
		++serviceTick;
		const auto rotSvc = svc.frame(rotator.id(), 8, 8);
		const int apiRead1 = api->readFrame(owner.id(), 8, 8, apiBuf.data(), 8 * 4);
		++serviceTick;
		const int apiRead2 = api->readFrame(owner.id(), 8, 8, apiBuf.data(), 8 * 4);
		const auto rotSvc2 = svc.frame(rotator.id(), 8, 8);
		check(!rotSvc.signal && apiRead1 == VRU_BUS_ERR_NO_SIGNAL && apiRead2 == VRU_BUS_ERR_NO_SIGNAL && !rotSvc2.signal,
			"router loop on uncabled OUT 1 gives identical failure via RenderService and public API in both orders");
		svc.clear();
	}

	// 2. Depth 16/17 variant: Rotator fed by OUT 2, OUT 1 uncabled selecting a chain on A.
	{
		VideoBusOwner owner, rotator, validB;
		VideoOutputTaps taps;
		const int out2 = static_cast<int>(taps.publish(1, owner.id(), true));
		batchConstant(validB.id(), 0.25f);
		videoBusPublishRotator(rotator.id(), out2, {});

		for (int stages : {14, 15}) {
			std::vector<VideoBusOwner> chain(static_cast<size_t>(stages));
			int last = validB.id();
			for (const auto& stage : chain) {
				VideoArithmeticParams copy;
				copy.aBus = last;
				videoBusPublishArithmetic(stage.id(), copy);
				last = stage.id();
			}
			VideoRouterParams p;
			p.wantedOutputs = 2u;
			p.sourceBus[0] = last;
			p.sourceBus[1] = validB.id();
			p.output[0].from = 0;
			p.output[1].from = 1;
			videoBusPublishRouter(owner.id(), p);

			const Status expected = stages == 14 ? Status::Ok : Status::Cycle;
			VideoGraphRenderer r;
			VideoFrame picA, picB;
			// Order 1: Rotator first, then OUT 1.
			r.beginPass();
			const auto rotFirst = r.renderBusInPass(rotator.id(), 8, 8, picA);
			const auto out1After = r.renderBusInPass(owner.id(), 8, 8, picB);
			// Order 2: OUT 1 first, then Rotator.
			r.beginPass();
			const auto out1First = r.renderBusInPass(owner.id(), 8, 8, picA);
			const auto rotAfter = r.renderBusInPass(rotator.id(), 8, 8, picB);
			check(rotFirst == expected && rotAfter == expected && out1First == Status::Ok &&
				(stages == 14 ? out1After == Status::Ok : out1After == Status::Ok),
				"router depth 16/17 through uncabled OUT 1 agrees in both read orders");
		}
	}

	// 3. A source absent at the first read stays absent on a later sibling read in the same pass,
	// and OUT 1 plane allocation stays lazy until OUT 1 is actually requested.
	{
		VideoBusOwner owner, srcA, srcB;
		VideoOutputTaps taps;
		const int out2 = static_cast<int>(taps.publish(1, owner.id(), true));
		videoBusClear(srcA.id());
		batchConstant(srcB.id(), 0.5f);

		VideoRouterParams p;
		p.wantedOutputs = 2u;
		p.sourceBus[0] = srcA.id();
		p.sourceBus[1] = srcB.id();
		p.output[0].from = 0;
		p.output[1].from = 1;
		videoBusPublishRouter(owner.id(), p);

		VideoGraphRenderer r;
		SignalView v1, v2;
		r.beginPass();
		check(r.renderSignalInPass(out2, SignalRead::Native, 8, 8, v2) == Status::Ok &&
			near(v2.c[0][0], 0.5f) && VideoGraphRendererTestAccess::capacity(r, owner.id(), 0) == 0,
			"router OUT 2 renders without allocating uncabled OUT 1 plane");
		batchConstant(srcA.id(), 0.8f);
		check(r.renderSignalInPass(owner.id(), SignalRead::Native, 8, 8, v1) == Status::Ok &&
			v1.channels == 1 && v1.c[0][0] == 0.f && r.busRenderCount(srcA.id()) == 0,
			"router source absent at first read stays absent on late OUT 1 read in same pass");
	}

	// 4. A second evaluation in a pass resolves nothing new.
	{
		VideoBusOwner owner, srcA, srcB;
		VideoOutputTaps taps;
		const int out2 = static_cast<int>(taps.publish(1, owner.id(), true));
		batchConstant(srcA.id(), 0.25f);
		batchConstant(srcB.id(), 0.75f);

		VideoRouterParams p;
		p.wantedOutputs = 1u; // Only OUT 1 wanted; OUT 2 not wanted.
		p.sourceBus[0] = srcA.id();
		p.sourceBus[1] = srcB.id();
		p.output[0].from = 0;
		p.output[1].from = 1;
		videoBusPublishRouter(owner.id(), p);

		VideoGraphRenderer r;
		SignalView v1, v2;
		r.beginPass();
		check(r.renderSignalInPass(owner.id(), SignalRead::Native, 8, 8, v1) == Status::Ok &&
			near(v1.c[0][0], 0.25f) && r.busRenderCount(srcA.id()) == 1 && r.busRenderCount(srcB.id()) == 0,
			"router first evaluation resolves only OUT 1 when OUT 2 is not wanted");
		check(r.renderSignalInPass(out2, SignalRead::Native, 8, 8, v2) == Status::Ok &&
			r.busRenderCount(srcB.id()) == 0,
			"router second evaluation in the same pass resolves nothing new");
	}

	// 5. Failed first resolution (cycle) followed by a retry in the same pass succeeds.
	{
		VideoBusOwner owner, srcA, srcB;
		VideoArithmeticParams loop;
		loop.aBus = owner.id();
		videoBusPublishArithmetic(srcA.id(), loop);
		batchConstant(srcB.id(), 0.6f);

		VideoRouterParams p;
		p.wantedOutputs = 1u;
		p.sourceBus[0] = srcA.id();
		p.output[0].from = 0;
		videoBusPublishRouter(owner.id(), p);

		VideoGraphRenderer r;
		SignalView v;
		r.beginPass();
		check(r.renderSignal(owner.id(), SignalRead::Native, 8, 8, 0, v) == Status::Cycle,
			"router first attempt fails with Cycle when selected source loops");
		batchConstant(srcA.id(), 0.6f);
		check(r.renderSignal(owner.id(), SignalRead::Native, 8, 8, 0, v) == Status::Ok && near(v.c[0][0], 0.6f),
			"router retry in the same pass succeeds after cycle clears");
	}
}

void routerExtendedCoverage() {
	VideoGraphRenderer r;
	SignalView v;

	// 1. Picture-level soft Switch on an RGB ramp with hand-calculated blends.
	// Swapping any two blended sources changes every transition pixel.
	{
		VideoBusOwner owner, control;
		videoBusPublishCoordinate(control.id(), {}); // x = (col + 0.5) / 20
		std::array<VideoBusOwner, 4> src;
		std::array<VideoBusOwner, 12> ch;
		const std::array<std::array<float, 3>, 4> colors {{
			{1.0f, 0.2f, 0.0f},
			{0.0f, 0.8f, 0.4f},
			{0.2f, 0.1f, 0.9f},
			{0.9f, 0.9f, 0.1f}
		}};
		for (int i = 0; i < 4; ++i) {
			ColorComponentsParams cp;
			cp.source = ComponentSource::RGB;
			for (int c = 0; c < 3; ++c) {
				batchConstant(ch[i * 3 + c].id(), colors[i][c]);
				cp.rgbBus[c] = ch[i * 3 + c].id();
			}
			videoBusPublishColorComponents(src[i].id(), cp);
		}
		VideoRouterParams p;
		p.wantedOutputs = 1u;
		for (int i = 0; i < 4; ++i) p.sourceBus[i] = src[i].id();
		p.output[0].mode = RouterMode::Switch;
		p.output[0].controlBus = control.id();
		p.output[0].softness = 0.5f;
		videoBusPublishRouter(owner.id(), p);
		r.beginPass();
		check(r.renderSignalInPass(owner.id(), SignalRead::Native, 20, 4, v) == Status::Ok && v.channels == 3,
			"router soft Switch renders RGB ramp");
		struct Case { int x; std::array<float, 3> expected; };
		const Case cases[] {
			{0,  {1.0f, 0.2f, 0.0f}},
			{4,  {0.7f, 0.38f, 0.12f}},  // 0.7 * S0 + 0.3 * S1
			{5,  {0.3f, 0.62f, 0.28f}},  // 0.3 * S0 + 0.7 * S1
			{9,  {0.06f, 0.59f, 0.55f}}, // 0.7 * S1 + 0.3 * S2
			{14, {0.41f, 0.34f, 0.66f}}, // 0.7 * S2 + 0.3 * S3
			{19, {0.9f, 0.9f, 0.1f}}
		};
		bool softOk = true;
		for (const auto& c : cases) {
			for (int chIdx = 0; chIdx < 3; ++chIdx)
				softOk &= near(v.c[chIdx][c.x], c.expected[chIdx], 1e-5f);
		}
		check(softOk, "router picture-level soft Switch matches hand-calculated RGB blends");
	}

	// 2. Two-layer RGB Stack with hand-calculated values where Rec. 709 luma weights matter.
	{
		VideoBusOwner owner, top, bottom;
		std::array<VideoBusOwner, 6> ch;
		const std::array<float, 3> bg {0.8f, 0.2f, 0.6f};
		ColorComponentsParams bgCp;
		bgCp.source = ComponentSource::RGB;
		for (int c = 0; c < 3; ++c) {
			batchConstant(ch[3 + c].id(), bg[c]);
			bgCp.rgbBus[c] = ch[3 + c].id();
		}
		videoBusPublishColorComponents(bottom.id(), bgCp);

		struct StackCase { std::array<float, 3> fg; std::array<float, 3> expected; };
		const StackCase cases[] {
			// Green: Y = 0.7152 * 0.5 = 0.3576, alpha = (0.3576 - 0.1) / 0.5 = 0.5152.
			{{0.0f, 0.5f, 0.0f}, {0.38784f, 0.35456f, 0.29088f}},
			// Blue: Y = 0.0722 * 0.5 = 0.0361 <= 0.1 -> alpha = 0 (equal weights 0.1667 would blend).
			{{0.0f, 0.0f, 0.5f}, {0.8f, 0.2f, 0.6f}},
			// Red: Y = 0.2126 * 0.5 = 0.1063, alpha = (0.1063 - 0.1) / 0.5 = 0.0126.
			{{0.5f, 0.0f, 0.0f}, {0.79622f, 0.19748f, 0.59244f}}
		};
		for (const auto& sc : cases) {
			ColorComponentsParams fgCp;
			fgCp.source = ComponentSource::RGB;
			for (int c = 0; c < 3; ++c) {
				batchConstant(ch[c].id(), sc.fg[c]);
				fgCp.rgbBus[c] = ch[c].id();
			}
			videoBusPublishColorComponents(top.id(), fgCp);
			VideoRouterParams p;
			p.wantedOutputs = 1u;
			p.sourceBus[0] = top.id();
			p.sourceBus[1] = bottom.id();
			p.output[0].mode = RouterMode::Stack;
			p.output[0].key = 0.1f;
			p.output[0].softness = 0.5f;
			videoBusPublishRouter(owner.id(), p);
			r.beginPass();
			check(r.renderSignalInPass(owner.id(), SignalRead::Native, 8, 4, v) == Status::Ok && v.channels == 3 &&
				near(v.c[0][0], sc.expected[0], 1e-5f) && near(v.c[1][0], sc.expected[1], 1e-5f) &&
				near(v.c[2][0], sc.expected[2], 1e-5f),
				"router two-layer RGB Stack matches hand-calculated Rec. 709 luma blend");
		}
	}

	// 3. Correctness (not only worker parity) at >16,384 pixels with four non-flat RGB sources.
	{
		const int w = 193, h = 101;
		const size_t pixels = static_cast<size_t>(w) * h;
		VideoBusOwner owner, control, dummy;
		VideoOutputTaps taps;
		const int out2 = static_cast<int>(taps.publish(1, owner.id(), true));
		videoBusPublishShapes(dummy.id(), {});
		videoBusPublishCoordinate(control.id(), {});

		std::array<int, 4> slots;
		std::array<VideoBusOwner, 4> src;
		std::array<std::vector<float>, 4> cards;
		for (int s = 0; s < 4; ++s) {
			slots[s] = frameRingAllocateSlot();
			frameRingSetCapacity(slots[s], 2);
			cards[s].resize(pixels * 4, 255.f);
			for (int y = 0; y < h; ++y) {
				for (int x = 0; x < w; ++x) {
					const size_t i = static_cast<size_t>(y * w + x) * 4;
					cards[s][i + 0] = static_cast<float>((x * (3 + s) + y * (1 + s) + s * 41) % 256);
					cards[s][i + 1] = static_cast<float>((x * (2 + s) + y * (5 - s) + s * 67) % 256);
					cards[s][i + 2] = static_cast<float>((x * (5 - s) + y * (2 + s) + s * 29) % 256);
				}
			}
			frameRingPushFloatOnly(slots[s], 1, cards[s], w, h);
			videoBusPublishFrameDelay(src[s].id(), dummy.id(), {slots[s], 2, 0, 1});
		}

		VideoRouterParams p;
		p.wantedOutputs = 3u;
		for (int s = 0; s < 4; ++s) p.sourceBus[s] = src[s].id();
		p.output[0].mode = RouterMode::Switch;
		p.output[0].from = 0;
		p.output[0].controlBus = control.id();
		p.output[0].softness = 0.4f;
		p.output[1].mode = RouterMode::Stack;
		p.output[1].from = 1;
		p.output[1].key = 0.2f;
		p.output[1].softness = 0.3f;
		videoBusPublishRouter(owner.id(), p);

		VideoGraphRenderer large;
		large.setFullPrecision(true);
		large.beginPass();
		SignalView v1, v2;
		bool ok = large.renderSignalInPass(owner.id(), SignalRead::Native, w, h, v1) == Status::Ok &&
			large.renderSignalInPass(out2, SignalRead::Native, w, h, v2) == Status::Ok &&
			v1.channels == 3 && v2.channels == 3;
		const double invSoft1 = 1.0 / p.output[0].softness;
		const double invSoft2 = 1.0 / p.output[1].softness;
		auto srcSample = [&](int s, int c, size_t i) { return cards[s][i * 4 + c] / 255.f; };
		for (size_t i = 0; ok && i < pixels; ++i) {
			const int x = static_cast<int>(i % w);
			const float ctrl = (static_cast<float>(x) + 0.5f) / w;
			const auto sel = video_router::select(4, ctrl, invSoft1);
			for (int c = 0; c < 3; ++c) {
				const float a = srcSample(sel.first, c, i);
				const float b = srcSample(sel.second, c, i);
				const float exp1 = sel.fade == 0.f ? a : (sel.fade == 1.f ? b : (1.f - sel.fade) * a + sel.fade * b);
				ok &= near(v1.c[c][i], storeSignal(exp1), 2e-6f);
			}
			float acc[3] {};
			float clear = 1.f;
			for (int layer = 0; layer < 4 && clear > 0.f; ++layer) {
				const int s = (1 + layer) % 4;
				const float y = componentLuma({srcSample(s, 0, i), srcSample(s, 1, i), srcSample(s, 2, i)});
				const float alpha = layer == 3 ? 1.f : video_router::opacity(y, p.output[1].key, invSoft2);
				const float weight = clear * alpha;
				if (weight == 1.f) {
					for (int c = 0; c < 3; ++c) acc[c] = srcSample(s, c, i);
				}
				else if (weight > 0.f) {
					for (int c = 0; c < 3; ++c) acc[c] += weight * srcSample(s, c, i);
				}
				clear *= 1.f - alpha;
			}
			for (int c = 0; c < 3; ++c) ok &= near(v2.c[c][i], storeSignal(acc[c]), 2e-6f);
		}
		check(ok, "router Switch and Stack match point functions at every pixel on >16384 picture with four sources");
		for (int slot : slots) frameRingReleaseSlot(slot);
	}
}

void filterPictures() {
	VideoBusOwner source, filter, second, signedSource, mixer, focus;
	VideoOutputTaps taps;
	const int band = static_cast<int>(taps.publish(1, filter.id(), true));
	const int high = static_cast<int>(taps.publish(2, filter.id(), true));
	const int edge = static_cast<int>(taps.publish(3, filter.id(), true));
	const int external = videoExternalFrameAllocate();
	videoBusPublishExternalFrame(source.id(), external);
	VideoFilterParams p;
	p.inputBus = source.id();
	p.wantedOutputs = 15;
	p.edgeGain = 1.f;
	p.direction = FilterDirection::Across;
	auto knob = [](float radius, int width) { return std::sqrt(radius / (0.12f * width)); };
	const auto input = [&](const std::vector<unsigned char>& pixels, int w, int h) {
		videoExternalFramePublish(external, pixels.data(), w, h, 0.0);
	};
	VideoGraphRenderer renderer;
	using Layers = std::array<SignalView, 4>;
	auto render = [&](int w, int h, std::array<int, 4> order = {0, 1, 2, 3}) {
		videoBusPublishFilter(filter.id(), p);
		renderer.beginPass();
		const int outputs[] {filter.id(), band, high, edge};
		Layers view;
		for (int i : order)
			check(renderer.renderSignalInPass(outputs[i], SignalRead::Native, w, h, view[i]) == Status::Ok, "filter output renders");
		return view;
	};
	check(near(video_filter::edgeNormalization(0.f), 1.f) && near(video_filter::edgeNormalization(1.f), 0.625f) &&
		near(video_filter::edgeNormalization(2.f), 0.555556f) &&
		near(video_filter::edgeNormalization(3.888f), 0.362886f), "filter edge normalization");

	std::vector<unsigned char> line(12 * 4, 255);
	for (int x = 0; x < 12; ++x)
		for (int c = 0; c < 3; ++c) line[x * 4 + c] = x >= 6 ? 255 : 0;
	input(line, 12, 1);
	p.fine = knob(1.f, 12);
	p.broad = knob(2.f, 12);
	auto view = render(12, 1, {3, 1, 2, 0});
	const float expected[4][6] {
		{0, 1.f / 9, 1.f / 3, 2.f / 3, 8.f / 9, 1},
		{0, -0.0486111f, -0.0208333f, 0.0208333f, 0.0486111f, 0},
		{0, -0.0625f, -0.3125f, 0.3125f, 0.0625f, 0},
		{0.1f, 0.5f, 1, 1, 0.5f, 0.1f}
	};
	for (int j = 0; j < 4; ++j)
		for (int x = 0; x < 6; ++x)
			check(near(view[j].c[0][x + 3], expected[j][x], 1e-5f), "filter unit step sample");
	check(view[3].channels == 1 && renderer.busRenderCount(filter.id()) == 1 &&
		renderer.busRenderCount(band) == 0 && renderer.busRenderCount(high) == 0 && renderer.busRenderCount(edge) == 0,
		"filter outputs share evaluation and EDGE is mono");

	for (int x = 0; x < 12; ++x)
		for (int c = 0; c < 3; ++c) line[x * 4 + c] = x == 6 ? 255 : 0;
	input(line, 12, 1);
	view = render(12, 1);
	const float impulse1[] {0.0625f, 0.25f, 0.375f, 0.25f, 0.0625f};
	const float impulse2[] {1.f / 9, 2.f / 9, 3.f / 9, 2.f / 9, 1.f / 9};
	for (int i = 0; i < 5; ++i) {
		check(near(view[0].c[0][i + 4], impulse2[i], 1e-5f), "filter R2 impulse");
		check(near(view[0].c[0][i + 4] + view[1].c[0][i + 4], impulse1[i], 1e-5f), "filter R1 impulse");
	}
	p.fine = 0.f;
	view = render(12, 1);
	check(std::all_of(view[2].c[0], view[2].c[0] + 12, [](float value) { return value == 0.f; }),
		"filter FINE zero gives exact zero HIGH");
	p.fine = p.broad;
	view = render(12, 1);
	check(std::all_of(view[1].c[0], view[1].c[0] + 12, [](float value) { return value == 0.f; }),
		"filter equal radii give exact zero BAND");

	const int w = 47, h = 5;
	std::vector<unsigned char> pixels(w * h * 4, 255);
	std::mt19937 rng(441);
	for (int i = 0; i < w * h; ++i)
		for (int c = 0; c < 3; ++c) pixels[i * 4 + c] = static_cast<unsigned char>(rng());
	input(pixels, w, h);
	VideoArithmeticParams signedInput;
	signedInput.aBus = source.id();
	signedInput.gain = 5.f;
	signedInput.offset = -2.f;
	videoBusPublishArithmetic(signedSource.id(), signedInput);
	for (const auto direction : {FilterDirection::Across, FilterDirection::Down, FilterDirection::Both}) {
		p.direction = direction;
		for (const auto [fine, broad] : {std::pair{0.f, 0.f}, {0.17f, 0.45f}, {0.5f, 0.5f}, {1.f, 0.3f}, {0.8f, 1.f}}) {
			p.fine = fine;
			p.broad = broad;
			for (bool signedLevels : {false, true}) {
				p.inputBus = signedLevels ? signedSource.id() : source.id();
				view = render(w, h);
				SignalView original;
				check(renderer.renderSignalInPass(p.inputBus, SignalRead::Native, w, h, original) == Status::Ok,
					"filter reconstruction has a source view");
				bool matches = true;
				for (int c = 0; c < 3; ++c)
					for (int i = 0; i < w * h; ++i) {
						const float sum = (view[0].c[c][i] + view[1].c[c][i]) + view[2].c[c][i];
						matches = matches && near(original.c[c][i], sum, 4e-7f);
						if (!signedLevels) matches = matches && std::lround(sum * 255.f) == pixels[i * 4 + c];
					}
				check(matches, "filter reconstructs random RGB bytes and signed levels in each direction");
			}
		}
	}

	// Compare the running sum against two explicitly summed fractional windows per axis.
	auto box = [&](const std::vector<double>& before, double half, bool across) {
		std::vector<double> after(before.size());
		const int whole = static_cast<int>(std::floor(half));
		const double fraction = half - whole;
		for (int y = 0; y < h; ++y)
			for (int x = 0; x < w; ++x) {
				double sum = 0.0;
				for (int k = -whole - 1; k <= whole + 1; ++k) {
					const int xx = across ? std::clamp(x + k, 0, w - 1) : x;
					const int yy = across ? y : std::clamp(y + k, 0, h - 1);
					sum += before[yy * w + xx] * (std::abs(k) > whole ? fraction : 1.0);
				}
				after[y * w + x] = sum / (2.0 * whole + 1.0 + 2.0 * fraction);
			}
		return after;
	};
	p.inputBus = source.id();
	p.fine = 0.9f;
	p.broad = 1.f;
	p.direction = FilterDirection::Both;
	view = render(w, h);
	std::vector<double> red(w * h);
	for (int i = 0; i < w * h; ++i) red[i] = pixels[i * 4] / 255.0;
	const double half = 0.5 * video_filter::radius(p.broad, w);
	const auto slow = box(box(box(box(red, half, true), half, true), half, false), half, false);
	check(std::equal(slow.begin(), slow.end(), view[0].c[0],
		[](double expected, float actual) { return std::abs(expected - actual) < 1e-4; }),
		"filter matches direct triangle on an odd image shorter than the radius");

	const int side = 19;
	std::vector<unsigned char> vertical(side * side * 4, 255), horizontal(vertical.size(), 255);
	for (int y = 0; y < side; ++y)
		for (int x = 0; x < side; ++x) {
			const auto value = static_cast<unsigned char>(y * 13);
			for (int c = 0; c < 3; ++c) vertical[(y * side + x) * 4 + c] = horizontal[(x * side + y) * 4 + c] = value;
		}
	p.direction = FilterDirection::Across;
	input(vertical, side, side);
	view = render(side, side);
	bool flat = true;
	for (int j = 1; j < 4; ++j)
		for (int i = 0; i < side * side; ++i) flat = flat && near(view[j].c[0][i], 0.f, 1e-5f);
	check(flat, "filter Across leaves a down-only ramp unchanged");
	input(horizontal, side, side);
	view = render(side, side);
	std::vector<float> across(view[0].c[0], view[0].c[0] + side * side);
	p.direction = FilterDirection::Down;
	input(vertical, side, side);
	view = render(side, side);
	bool transpose = true;
	for (int y = 0; y < side; ++y)
		for (int x = 0; x < side; ++x)
			transpose = transpose && near(view[0].c[0][y * side + x], across[x * side + y], 1e-5f);
	check(transpose, "filter transpose and direction swap agree");
	// Also transpose the EDGE plane across Across and Down.
	{
		p.fine = 0.35f;
		p.broad = 0.7f;
		p.edgeGain = 1.f;
		p.direction = FilterDirection::Across;
		input(horizontal, side, side);
		view = render(side, side);
		std::vector<float> edgeAcross(view[3].c[0], view[3].c[0] + side * side);
		p.direction = FilterDirection::Down;
		input(vertical, side, side);
		view = render(side, side);
		bool edgeTranspose = true;
		float maxEdge = 0.f;
		for (int y = 0; y < side; ++y) {
			for (int x = 0; x < side; ++x) {
				const float e = view[3].c[0][y * side + x];
				maxEdge = std::max(maxEdge, e);
				edgeTranspose &= near(e, edgeAcross[x * side + y], 1e-5f);
			}
		}
		check(edgeTranspose && maxEdge > 0.05f, "filter EDGE plane transposes identically when swapping Across and Down");
		p.fine = 0.9f;
		p.broad = 1.f;
	}
	input(horizontal, side, side);
	view = render(side, side);
	flat = true;
	for (int j = 1; j < 4; ++j)
		for (int i = 0; i < side * side; ++i) flat = flat && near(view[j].c[0][i], 0.f, 1e-5f);
	check(flat, "filter Down leaves an across-only ramp unchanged");

	for (int x = 0; x < 12; ++x) {
		line[x * 4] = x < 6 ? 255 : 0;
		line[x * 4 + 1] = x < 6 ? 0 : 76;
		line[x * 4 + 2] = 0;
	}
	input(line, 12, 1);
	p.fine = p.broad = 0.f;
	p.direction = FilterDirection::Across;
	view = render(12, 1);
	check(near(view[3].c[0][5], 1.f) && near(view[3].c[0][6], 1.f), "filter draws equally bright red-to-green edges");

	input(pixels, w, h);
	p.fine = 0.45f;
	p.broad = 0.81f;
	p.direction = FilterDirection::Both;
	p.wantedOutputs = 1u;
	videoBusPublishFilter(filter.id(), p);
	VideoGraphRenderer onlyLow;
	SignalView low;
	onlyLow.beginPass();
	check(onlyLow.renderSignalInPass(filter.id(), SignalRead::Native, w, h, low) == Status::Ok &&
		VideoGraphRendererTestAccess::capacity(onlyLow, filter.id(), 1) == 0 &&
		VideoGraphRendererTestAccess::capacity(onlyLow, filter.id(), 2) == 0 &&
		VideoGraphRendererTestAccess::capacity(onlyLow, filter.id(), 3) == 0, "filter LOW-only never allocates unrequested output planes");
	VideoFilterParams nested = p;
	nested.inputBus = filter.id();
	videoBusPublishFilter(second.id(), nested);
	renderer.beginPass();
	SignalView result;
	check(renderer.renderSignalInPass(second.id(), SignalRead::Native, w, h, result) == Status::Ok,
		"filter warms shared scratch in a nested walk");
	std::vector<float> nestedPicture(result.c[0], result.c[0] + result.pixels);
	VideoGraphRenderer separately;
	separately.beginPass();
	check(separately.renderSignalInPass(filter.id(), SignalRead::Native, w, h, low) == Status::Ok &&
		separately.renderSignalInPass(second.id(), SignalRead::Native, w, h, result) == Status::Ok &&
		std::equal(nestedPicture.begin(), nestedPicture.end(), result.c[0]), "nested filters match separate draws");
	MatrixMixerParams matrix;
	matrix.inputBus[0] = filter.id();
	matrix.inputBus[1] = second.id();
	matrix.weight[0][1] = 1.f;
	videoBusPublishMatrixMixer(mixer.id(), matrix);
	renderer.beginPass();
	check(renderer.renderSignalInPass(mixer.id(), SignalRead::Native, w, h, result) == Status::Ok, "filter siblings sum through Matrix Mixer");
	bool siblings = true;
	for (size_t i = 0; i < result.pixels; ++i)
		siblings = siblings && near(nestedPicture[i] + low.c[0][i], result.c[0][i]);
	check(siblings, "filter shared scratch keeps sibling pictures");

	FocusParams f;
	f.focus = 0.66f;
	videoBusPublishFocus(focus.id(), source.id(), f);
	VideoFrame oldFocus, sharedFocus;
	onlyLow.beginPass();
	check(onlyLow.renderBusInPass(focus.id(), w, h, oldFocus) == Status::Ok &&
		renderer.renderBusInPass(focus.id(), w, h, sharedFocus) == Status::Ok && oldFocus == sharedFocus,
		"Focus picture agrees alone and in the filter pass");
	for (int i = 0; i < 120; ++i) renderer.beginPass();
	check(!VideoGraphRendererTestAccess::hasStore(renderer, filter.id()) &&
		VideoGraphRendererTestAccess::filterScratch(renderer) == 0, "filter scratch and stores expire after 120 idle passes");
	videoExternalFrameRelease(external);
}

void filterExtendedCoverage() {
	VideoBusOwner source, filter;
	VideoOutputTaps taps;
	const int band = static_cast<int>(taps.publish(1, filter.id(), true));
	const int high = static_cast<int>(taps.publish(2, filter.id(), true));
	const int edge = static_cast<int>(taps.publish(3, filter.id(), true));
	const int external = videoExternalFrameAllocate();
	videoBusPublishExternalFrame(source.id(), external);
	auto knob = [](float radius, int width) { return std::sqrt(radius / (0.12f * width)); };
	VideoGraphRenderer renderer;

	auto slowBox = [](const std::vector<double>& before, int w, int h, double half, bool across) {
		if (half < 1e-4) return before;
		std::vector<double> after(before.size());
		const int whole = static_cast<int>(std::floor(half));
		const double fraction = half - whole;
		const double denom = 2.0 * whole + 1.0 + 2.0 * fraction;
		for (int y = 0; y < h; ++y) {
			for (int x = 0; x < w; ++x) {
				double sum = 0.0;
				for (int k = -whole - 1; k <= whole + 1; ++k) {
					const int xx = across ? std::clamp(x + k, 0, w - 1) : x;
					const int yy = across ? y : std::clamp(y + k, 0, h - 1);
					sum += before[static_cast<size_t>(yy) * w + xx] * (std::abs(k) > whole ? fraction : 1.0);
				}
				after[static_cast<size_t>(y) * w + x] = sum / denom;
			}
		}
		return after;
	};
	auto slowBlur = [&](const std::vector<double>& in, int w, int h, double half, FilterDirection dir) {
		std::vector<double> cur = in;
		if (dir != FilterDirection::Down) cur = slowBox(slowBox(cur, w, h, half, true), w, h, half, true);
		if (dir != FilterDirection::Across) cur = slowBox(slowBox(cur, w, h, half, false), w, h, half, false);
		return cur;
	};

	// 1. LOW and BAND against independent slow blur at 151x71 and 197x103 (>16384, non-multiple of 64/32)
	// in Across, Down and Both, including the last partial strip and columns 63/64.
	for (const auto& [w, h, fKnob, bKnob] : {std::tuple{151, 71, 0.25f, 0.55f}, std::tuple{197, 103, 0.22f, 0.48f}}) {
		std::vector<unsigned char> px(static_cast<size_t>(w) * h * 4, 255);
		std::mt19937 rng(static_cast<uint32_t>(w * 31 + h));
		for (int i = 0; i < w * h; ++i)
			for (int c = 0; c < 3; ++c) px[static_cast<size_t>(i) * 4 + c] = static_cast<unsigned char>(rng());
		videoExternalFramePublish(external, px.data(), w, h, 0.0);
		std::vector<double> red(static_cast<size_t>(w) * h);
		for (int i = 0; i < w * h; ++i) red[i] = px[static_cast<size_t>(i) * 4] / 255.0;
		const double fineHalf = 0.5 * video_filter::radius(fKnob, w);
		const double broadHalf = 0.5 * video_filter::radius(bKnob, w);

		for (const auto dir : {FilterDirection::Across, FilterDirection::Down, FilterDirection::Both}) {
			VideoFilterParams p;
			p.inputBus = source.id();
			p.wantedOutputs = 15u;
			p.fine = fKnob;
			p.broad = bKnob;
			p.direction = dir;
			videoBusPublishFilter(filter.id(), p);
			renderer.beginPass();
			SignalView low, mid, hi;
			bool ok = renderer.renderSignalInPass(filter.id(), SignalRead::Native, w, h, low) == Status::Ok &&
				renderer.renderSignalInPass(band, SignalRead::Native, w, h, mid) == Status::Ok &&
				renderer.renderSignalInPass(high, SignalRead::Native, w, h, hi) == Status::Ok;
			const auto l1 = slowBlur(red, w, h, fineHalf, dir);
			const auto l2 = slowBlur(red, w, h, broadHalf, dir);
			for (size_t i = 0; ok && i < red.size(); ++i) {
				ok &= std::abs(l2[i] - low.c[0][i]) < 1e-4 &&
					std::abs((l1[i] - l2[i]) - mid.c[0][i]) < 1e-4 &&
					std::abs((red[i] - l1[i]) - hi.c[0][i]) < 1e-4;
			}
			// Explicitly verify columns 63/64 and the final partial column/row strips.
			if (ok && w > 64) {
				for (int y : {0, h / 2, h - 1}) {
					for (int x : {63, 64, w - 1}) {
						const size_t i = static_cast<size_t>(y) * w + x;
						ok &= std::abs(l2[i] - low.c[0][i]) < 1e-4 &&
							std::abs((l1[i] - l2[i]) - mid.c[0][i]) < 1e-4;
					}
				}
			}
			check(ok, "filter LOW, BAND and HIGH match independent slow blur across partial strips and 63/64 seam");
		}
	}

	// 2. Degenerate sizes: 1x1, width 1 (1x17) and height 1 (17x1) in Across, Down and Both.
	for (const auto& [w, h] : {std::pair{1, 1}, std::pair{1, 17}, std::pair{17, 1}}) {
		std::vector<unsigned char> px(static_cast<size_t>(w) * h * 4, 255);
		for (int i = 0; i < w * h; ++i) {
			px[i * 4 + 0] = static_cast<unsigned char>((i * 37 + 15) % 256);
			px[i * 4 + 1] = static_cast<unsigned char>((i * 61 + 40) % 256);
			px[i * 4 + 2] = static_cast<unsigned char>((i * 97 + 90) % 256);
		}
		videoExternalFramePublish(external, px.data(), w, h, 0.0);
		for (const auto dir : {FilterDirection::Across, FilterDirection::Down, FilterDirection::Both}) {
			VideoFilterParams p;
			p.inputBus = source.id();
			p.wantedOutputs = 15u;
			p.fine = 0.35f;
			p.broad = 0.8f;
			p.direction = dir;
			videoBusPublishFilter(filter.id(), p);
			renderer.beginPass();
			SignalView v[4];
			bool ok = true;
			const int outs[] {filter.id(), band, high, edge};
			for (int o = 0; o < 4; ++o) ok &= renderer.renderSignalInPass(outs[o], SignalRead::Native, w, h, v[o]) == Status::Ok;
			for (int i = 0; ok && i < w * h; ++i) {
				for (int c = 0; c < 3; ++c) {
					const float orig = px[i * 4 + c] / 255.f;
					const float sum = (v[0].c[c][i] + v[1].c[c][i]) + v[2].c[c][i];
					ok &= std::isfinite(sum) && near(sum, orig, 2e-6f);
					if (w == 1 && h == 1)
						ok &= near(v[0].c[c][0], orig, 1e-5f) && std::abs(v[1].c[c][0]) < 1e-5f && std::abs(v[2].c[c][0]) < 1e-5f;
				}
				ok &= std::isfinite(v[3].c[0][i]);
				if (w == 1 && h == 1) ok &= v[3].c[0][0] == 0.f;
			}
			check(ok, "filter handles 1x1, 1xH and Wx1 cleanly in every direction");
		}
	}

	// 3. Absent input gives 1-channel zero on every output.
	{
		VideoBusOwner empty;
		videoBusClear(empty.id());
		for (int absentBus : {0, empty.id()}) {
			VideoFilterParams p;
			p.inputBus = absentBus;
			p.wantedOutputs = 15u;
			videoBusPublishFilter(filter.id(), p);
			renderer.beginPass();
			bool ok = true;
			for (int bus : {filter.id(), band, high, edge}) {
				SignalView v;
				ok &= renderer.renderSignalInPass(bus, SignalRead::Native, 13, 9, v) == Status::Ok && v.channels == 1;
				for (size_t i = 0; ok && i < v.pixels; ++i) ok &= v.c[0][i] == 0.f;
			}
			check(ok, "filter absent input gives mono zero on every output");
		}
	}

	// 4. Mono input stays one channel on LOW, BAND, HIGH and EDGE.
	{
		VideoBusOwner monoRamp;
		videoBusPublishCoordinate(monoRamp.id(), {});
		VideoFilterParams p;
		p.inputBus = monoRamp.id();
		p.wantedOutputs = 15u;
		videoBusPublishFilter(filter.id(), p);
		renderer.beginPass();
		bool monoOk = true;
		for (int bus : {filter.id(), band, high, edge}) {
			SignalView v;
			monoOk &= renderer.renderSignalInPass(bus, SignalRead::Native, 16, 12, v) == Status::Ok && v.channels == 1;
		}
		check(monoOk, "filter mono input stays one channel on every output");
	}

	// 5. Constant picture gives HIGH and BAND below 1e-5 in every direction.
	{
		std::vector<unsigned char> flat(47 * 35 * 4, 255);
		for (int i = 0; i < 47 * 35; ++i) {
			flat[i * 4 + 0] = 95;
			flat[i * 4 + 1] = 155;
			flat[i * 4 + 2] = 211;
		}
		videoExternalFramePublish(external, flat.data(), 47, 35, 0.0);
		for (const auto dir : {FilterDirection::Across, FilterDirection::Down, FilterDirection::Both}) {
			VideoFilterParams p;
			p.inputBus = source.id();
			p.wantedOutputs = 15u;
			p.fine = 0.4f;
			p.broad = 0.85f;
			p.direction = dir;
			videoBusPublishFilter(filter.id(), p);
			renderer.beginPass();
			SignalView mid, hi, ed;
			bool ok = renderer.renderSignalInPass(band, SignalRead::Native, 47, 35, mid) == Status::Ok &&
				renderer.renderSignalInPass(high, SignalRead::Native, 47, 35, hi) == Status::Ok &&
				renderer.renderSignalInPass(edge, SignalRead::Native, 47, 35, ed) == Status::Ok;
			for (int c = 0; ok && c < 3; ++c) {
				for (size_t i = 0; i < mid.pixels; ++i)
					ok &= std::abs(mid.c[c][i]) < 1e-5f && std::abs(hi.c[c][i]) < 1e-5f;
			}
			for (size_t i = 0; ok && i < ed.pixels; ++i) ok &= std::abs(ed.c[0][i]) < 1e-5f;
			check(ok, "filter constant picture gives HIGH, BAND and EDGE below 1e-5 in every direction");
		}
	}

	// 6. EDGE against hand-calculated nonzero values in Down and for a diagonal step in Both.
	{
		// Down: 12x12 vertical unit step (y >= 6 is 1), R1 = 1 -> rows 3..8 are {0.1, 0.5, 1, 1, 0.5, 0.1}.
		std::vector<unsigned char> vstep(12 * 12 * 4, 255);
		for (int y = 0; y < 12; ++y)
			for (int x = 0; x < 12; ++x)
				for (int c = 0; c < 3; ++c) vstep[(y * 12 + x) * 4 + c] = y >= 6 ? 255 : 0;
		videoExternalFramePublish(external, vstep.data(), 12, 12, 0.0);
		VideoFilterParams p;
		p.inputBus = source.id();
		p.wantedOutputs = 15u;
		p.fine = knob(1.f, 12);
		p.broad = knob(2.f, 12);
		p.edgeGain = 1.f;
		p.direction = FilterDirection::Down;
		videoBusPublishFilter(filter.id(), p);
		renderer.beginPass();
		SignalView ed;
		const float expectedDown[] {0.1f, 0.5f, 1.f, 1.f, 0.5f, 0.1f};
		bool downOk = renderer.renderSignalInPass(edge, SignalRead::Native, 12, 12, ed) == Status::Ok;
		for (int y = 0; downOk && y < 6; ++y) downOk &= near(ed.c[0][(y + 3) * 12 + 5], expectedDown[y], 1e-5f);
		check(downOk, "filter EDGE matches hand-calculated nonzero values in Down");

		// Both diagonal step: 16x16 with x + y >= 15 set to 1.
		// At R1 = 0, EDGE at (7, 7) and (7, 8) is sqrt(2).
		// At R1 = 1, 2D triangle convolution gives gx = gy = 63/128, N = 0.625 -> EDGE = sqrt(2) * 63 / 80.
		std::vector<unsigned char> diag(16 * 16 * 4, 255);
		for (int y = 0; y < 16; ++y)
			for (int x = 0; x < 16; ++x)
				for (int c = 0; c < 3; ++c) diag[(y * 16 + x) * 4 + c] = (x + y >= 15) ? 255 : 0;
		videoExternalFramePublish(external, diag.data(), 16, 16, 0.0);
		p.direction = FilterDirection::Both;
		p.fine = 0.f;
		p.broad = 0.f;
		videoBusPublishFilter(filter.id(), p);
		renderer.beginPass();
		check(renderer.renderSignalInPass(edge, SignalRead::Native, 16, 16, ed) == Status::Ok &&
			near(ed.c[0][7 * 16 + 7], std::sqrt(2.f), 1e-5f) &&
			near(ed.c[0][8 * 16 + 7], std::sqrt(2.f), 1e-5f) &&
			near(ed.c[0][6 * 16 + 7], 0.f, 1e-5f),
			"filter EDGE matches hand-calculated sqrt(2) on an unblurred diagonal step in Both");
		p.fine = knob(1.f, 16);
		p.broad = knob(2.f, 16);
		videoBusPublishFilter(filter.id(), p);
		renderer.beginPass();
		const float expectedDiag = std::sqrt(2.f) * 63.f / 80.f;
		check(renderer.renderSignalInPass(edge, SignalRead::Native, 16, 16, ed) == Status::Ok &&
			near(ed.c[0][7 * 16 + 7], expectedDiag, 1e-4f) &&
			near(ed.c[0][8 * 16 + 7], expectedDiag, 1e-4f),
			"filter EDGE matches hand-calculated blurred diagonal step in Both");
	}

	// 7. Late sibling output in one pass retains original operand snapshot and reconstructs it.
	{
		VideoBusOwner srcBus;
		CoordinateParams cp;
		cp.offsetX = 0.f;
		videoBusPublishCoordinate(srcBus.id(), cp);
		VideoFilterParams p;
		p.inputBus = srcBus.id();
		p.wantedOutputs = 1u; // Only LOW initially wanted.
		p.fine = 0.3f;
		p.broad = 0.6f;
		p.direction = FilterDirection::Across;
		videoBusPublishFilter(filter.id(), p);
		VideoGraphRenderer lazy;
		lazy.beginPass();
		SignalView low, mid, hi, ed;
		check(lazy.renderSignalInPass(filter.id(), SignalRead::Native, 32, 16, low) == Status::Ok &&
			VideoGraphRendererTestAccess::capacity(lazy, filter.id(), 1) == 0 &&
			VideoGraphRendererTestAccess::capacity(lazy, filter.id(), 2) == 0 &&
			VideoGraphRendererTestAccess::capacity(lazy, filter.id(), 3) == 0,
			"filter LOW-only leaves sibling planes unallocated before late read");
		// Mutate the input source mid-pass before requesting late siblings.
		batchConstant(srcBus.id(), 0.9f);
		bool lateOk = lazy.renderSignalInPass(band, SignalRead::Native, 32, 16, mid) == Status::Ok &&
			lazy.renderSignalInPass(high, SignalRead::Native, 32, 16, hi) == Status::Ok &&
			lazy.renderSignalInPass(edge, SignalRead::Native, 32, 16, ed) == Status::Ok;
		for (int x = 0; lateOk && x < 32; ++x) {
			const float orig = (x + 0.5f) / 32.f;
			const float sum = (low.c[0][x] + mid.c[0][x]) + hi.c[0][x];
			lateOk &= near(sum, orig, 2e-6f);
		}
		check(lateOk && ed.c[0][16] > 0.f,
			"filter late sibling outputs in one pass reuse original operand snapshot and reconstruct it");
	}

	// 8. Same picture at two render sizes filtered alike (proportional reach in picture width).
	{
		VideoBusOwner shape;
		ShapesParams sp;
		sp.matte = false;
		sp.size = 0.5f;
		sp.spread = 0.25f;
		videoBusPublishShapes(shape.id(), sp);
		VideoFilterParams p;
		p.inputBus = shape.id();
		p.wantedOutputs = 15u;
		p.fine = 0.25f;
		p.broad = 0.6f;
		p.edgeGain = 1.f;
		p.direction = FilterDirection::Both;
		videoBusPublishFilter(filter.id(), p);
		VideoGraphRenderer rSmall, rLarge;
		rSmall.beginPass();
		rLarge.beginPass();
		SignalView sLow, lLow, sBand, lBand, sHigh, lHigh;
		bool ok = rSmall.renderSignalInPass(filter.id(), SignalRead::Native, 160, 120, sLow) == Status::Ok &&
			rLarge.renderSignalInPass(filter.id(), SignalRead::Native, 480, 360, lLow) == Status::Ok &&
			rSmall.renderSignalInPass(band, SignalRead::Native, 160, 120, sBand) == Status::Ok &&
			rLarge.renderSignalInPass(band, SignalRead::Native, 480, 360, lBand) == Status::Ok &&
			rSmall.renderSignalInPass(high, SignalRead::Native, 160, 120, sHigh) == Status::Ok &&
			rLarge.renderSignalInPass(high, SignalRead::Native, 480, 360, lHigh) == Status::Ok;
		float maxLowDiff = 0.f, maxBandDiff = 0.f, maxHighDiff = 0.f;
		for (int y = 0; ok && y < 120; ++y) {
			for (int x = 0; x < 160; ++x) {
				const size_t si = static_cast<size_t>(y) * 160 + x;
				const size_t li = static_cast<size_t>(3 * y + 1) * 480 + (3 * x + 1);
				maxLowDiff = std::max(maxLowDiff, std::abs(sLow.c[0][si] - lLow.c[0][li]));
				maxBandDiff = std::max(maxBandDiff, std::abs(sBand.c[0][si] - lBand.c[0][li]));
				maxHighDiff = std::max(maxHighDiff, std::abs(sHigh.c[0][si] - lHigh.c[0][li]));
			}
		}
		check(ok && maxLowDiff < 0.01f && maxBandDiff < 0.02f && maxHighDiff < 0.02f,
			"filter renders the same picture alike at 160x120 and 480x360");
	}

	videoExternalFrameRelease(external);
}

void batchBWorkerParity() {
	VideoBusOwner texture, router, filter;
	VideoOutputTaps tt, rt, ft;
	const int texTap = static_cast<int>(tt.publish(2, texture.id(), true));
	const int routeTap = static_cast<int>(rt.publish(1, router.id(), true));
	const int filterTap = static_cast<int>(ft.publish(3, filter.id(), true));
	TextureParams tex;
	tex.color = 0.6f;
	tex.timeCell = 47;
	tex.driftYCell = 3;
	tex.wantedOutputs = 7;
	videoBusPublishTexture(texture.id(), tex);
	VideoRouterParams route;
	route.sourceBus[0] = texture.id();
	route.sourceBus[1] = texTap;
	route.output[0].controlBus = texTap;
	route.output[1].mode = RouterMode::Stack;
	route.wantedOutputs = 3;
	videoBusPublishRouter(router.id(), route);
	VideoFilterParams split;
	split.inputBus = router.id();
	split.wantedOutputs = 15;
	videoBusPublishFilter(filter.id(), split);

	const auto draw = [&] {
		VideoGraphRenderer renderer;
		renderer.beginPass();
		std::vector<float> values;
		for (int bus : {texture.id(), texTap, router.id(), routeTap, filter.id(), filterTap}) {
			SignalView view;
			check(renderer.renderSignalInPass(bus, SignalRead::Native, 321, 241, view) == Status::Ok,
				"batch B worker parity graph renders");
			for (int c = 0; c < view.channels; ++c) values.insert(values.end(), view.c[c], view.c[c] + view.pixels);
		}
		return values;
	};
	const auto parallel = draw();
	std::atomic<bool> busy{false}, release{false};
	std::thread blocker([&] {
		render_pool::parallelChunks(1, [&](int) {
			busy.store(true, std::memory_order_release);
			while (!release.load(std::memory_order_acquire)) std::this_thread::yield();
		});
	});
	while (!busy.load(std::memory_order_acquire)) std::this_thread::yield();
	const auto serial = draw();
	release.store(true, std::memory_order_release);
	blocker.join();
	check(parallel == serial, "all three batch B modules give identical floats with one worker and the pool");
}

void waveformPictures() {
	using namespace waveform_sampler;
	check(captureSamples(0.f, 48000.f) == 24 && captureSamples(0.5f, 48000.f) == 480 &&
		captureSamples(1.f, 48000.f) == 9600 && captureSamples(1.f, 96000.f) == 19200 &&
		captureSamples(1.f, 192000.f) == 32768, "waveform length follows the logarithmic time scale and capture limit");
	check(scaleMultiplier(-2.f) == 0.25f && scaleMultiplier(-1.f) == 0.5f &&
		scaleMultiplier(0.f) == 1.f && scaleMultiplier(1.f) == 2.f && scaleMultiplier(3.f) == 8.f,
		"waveform scale is exponential in octaves");
	const float samples[]{0.f, 1.f, 0.f, -1.f};
	struct Lookup { WaveformEdge edge; bool step; float u; float expected; };
	using Edge = WaveformEdge;
	for (auto row : {Lookup{Edge::Wrap, false, 0.f, 0.f}, {Edge::Wrap, false, 0.125f, 0.5f},
		{Edge::Wrap, false, 0.25f, 1.f}, {Edge::Wrap, false, 0.75f, -1.f}, {Edge::Wrap, false, 0.875f, -0.5f},
		{Edge::Wrap, true, 0.3f, 1.f}, {Edge::Clamp, false, -0.5f, 0.f},
		{Edge::Clamp, false, 1.f / 3.f, 1.f}, {Edge::Clamp, false, 1.5f, -1.f},
		{Edge::Mirror, false, 1.f, -1.f}, {Edge::Mirror, false, 1.25f, -0.25f}}) {
		check(near(lookup(samples, 4, row.u, row.edge, row.step), row.expected),
			"waveform lookup applies the edge and interpolation rules");
	}

	VideoBusOwner legacy, sampler, coord, chain;
	VideoOutputTaps taps, coordTaps;
	WaveformBank bank;
	videoBusPublishArithmetic(legacy.id(), {});
	const int contourBus = videoBusIdFromVoltage(taps.publish(1, sampler.id(), true));
	const int yBus = videoBusIdFromVoltage(coordTaps.publish(1, coord.id(), true));
	CoordinateParams axesInput;
	axesInput.wantedOutputs = 3;
	videoBusPublishCoordinate(coord.id(), axesInput);
	WaveformSamplerParams p;
	p.ownerId = bank.owner();
	p.storeSlotId = bank.slot();
	p.wantedOutputs = 0;
	videoBusPublishWaveformSampler(sampler.id(), p);

	VideoGraphRenderer renderer;
	SignalView view;
	auto read = [&](int bus, int width, int height) {
		const auto status = renderer.renderSignal(bus, SignalRead::Native, width, height, 0, view);
		check(status == Status::Ok && view.channels == 1, "waveform output is one signal plane");
		return view.c[0];
	};
	renderer.beginPass();
	const float* initial = read(sampler.id(), 8, 8);
	check(initial && initial[0] == 0.f && initial[63] == 0.f &&
		VideoGraphRendererTestAccess::capacity(renderer, sampler.id(), 1) == 0,
		"cold waveform is exact zero and a primary read leaves the unused contour plane unallocated");
	const auto* coldContour = read(contourBus, 8, 8);
	check(coldContour && std::all_of(coldContour, coldContour + 64, [](float level) { return level == 0.f; }),
		"the cold contour plane is also exact zero");

	bank.start(4, 48000.f);
	for (float s : samples) bank.push(s);
	p.captureId = bank.capture();
	p.wantedOutputs = 3;
	p.gain = 1.f;
	p.offset = 0.f;
	videoBusPublishWaveformSampler(sampler.id(), p);
	renderer.beginPass();
	const float* shaped = read(contourBus, 8, 8);
	const float* profile = read(sampler.id(), 8, 8);
	check(profile && shaped && near(profile[0], 0.25f) && near(profile[4], -0.25f) &&
		renderer.busRenderCount(sampler.id()) == 1 && renderer.busRenderCount(contourBus) == 0,
		"reading the contour first shares one evaluation with the signed waveform bus");

	for (auto axis : {WaveformAxis::Across, WaveformAxis::Down, WaveformAxis::Radial, WaveformAxis::Angle}) {
		p.axis = axis;
		p.coordXBus = p.coordYBus = 0;
		videoBusPublishWaveformSampler(sampler.id(), p);
		constexpr int w = 177, h = 113;
		renderer.beginPass();
		const auto* fast = read(sampler.id(), w, h);
		if (!fast) continue;
		const std::vector<float> identity(fast, fast + w * h);
		p.coordXBus = coord.id();
		p.coordYBus = yBus;
		videoBusPublishWaveformSampler(sampler.id(), p);
		renderer.beginPass();
		const auto* general = read(sampler.id(), w, h);
		check(general && std::equal(identity.begin(), identity.end(), general, [](float a, float b) {
			return near(a, b, 1e-6f);
		}), "identity coordinates agree with the raster path at every pixel in each axis");
	}

	p.axis = WaveformAxis::Across;
	p.coordXBus = p.coordYBus = 0;
	p.gain = 0.f;
	p.offset = 0.5f;
	for (int mode = 0; mode < 3; ++mode) {
		p.contour = static_cast<WaveformContour>(mode);
		videoBusPublishWaveformSampler(sampler.id(), p);
		renderer.beginPass();
		const auto* image = read(contourBus, 8, 8);
		const float expected[3][4]{{0.f, 1.f / 6.f, 5.f / 6.f, 1.f}, {0.f, 2.f / 3.f, 2.f / 3.f, 0.f},
			{-0.4375f, -0.0625f, 0.0625f, 0.4375f}};
		check(image && near(image[0], expected[mode][0]) && near(image[24], expected[mode][1]) &&
			near(image[32], expected[mode][2]) && near(image[56], expected[mode][3]),
			"contour fill, line and signed outputs have the specified orientation and edge widths");
	}
	p.wantedOutputs = 0;
	p.offset = -0.25f;
	p.coordXBus = sampler.id();
	p.coordYBus = contourBus;
	videoBusPublishWaveformSampler(sampler.id(), p);
	renderer.beginPass();
	const auto* self = read(sampler.id(), 8, 8);
	check(self && self[0] == -0.25f, "direct primary and tap self patches are absent");
	p.offset = 1.f;
	videoBusPublishWaveformSampler(sampler.id(), p);
	const auto* late = read(contourBus, 8, 8);
	check(late && late[0] == -1.1875f, "late sibling keeps the earlier controls");
	renderer.beginPass();
	p.coordXBus = chain.id();
	videoBusPublishWaveformSampler(sampler.id(), p);
	VideoArithmeticParams feedback;
	feedback.aBus = contourBus;
	videoBusPublishArithmetic(chain.id(), feedback);
	check(renderer.renderSignal(sampler.id(), SignalRead::Native, 8, 8, 0, view) == Status::Cycle,
		"an indirect contour-to-coordinate cycle is rejected");

	VideoBusOwner delay;
	const int historySlot = frameRingAllocateSlot();
	p.coordXBus = delay.id();
	p.contour = WaveformContour::Signed;
	p.offset = -0.25f;
	videoBusPublishWaveformSampler(sampler.id(), p);
	videoBusPublishFrameDelay(delay.id(), chain.id(), {historySlot, 1, 0, 1});
	renderer.beginPass();
	check(renderer.renderSignalInPass(contourBus, SignalRead::Native, 8, 8, view) == Status::Ok,
		"a Frame Delay breaks the waveform coordinate cycle");
	videoBusPublishFrameDelay(delay.id(), chain.id(), {historySlot, 2, 0, 1});
	renderer.beginPass();
	check(renderer.renderSignalInPass(delay.id(), SignalRead::Native, 8, 8, view) == Status::Ok &&
		view.c[0][0] < 0.f, "the delayed waveform loop retains its signed history");
	frameRingReleaseSlot(historySlot);

	p.coordXBus = p.coordYBus = 0;
	videoBusPublishWaveformSampler(sampler.id(), p);
	std::array<VideoBusOwner, 17> links;
	for (size_t i = 0; i < links.size(); ++i) {
		feedback.aBus = i ? links[i - 1].id() : contourBus;
		videoBusPublishArithmetic(links[i].id(), feedback);
	}
	for (bool cached : {false, true}) {
		for (int depth : {16, 17}) {
			renderer.beginPass();
			if (cached) read(contourBus, 8, 8);
			const auto result = renderer.renderSignalInPass(links[depth - 1].id(), SignalRead::Native, 8, 8, view);
			check(result == (depth == 16 ? Status::Ok : Status::Cycle),
				"waveform tap depth is the same for cached and fresh routes");
		}
	}

	p.coordXBus = p.coordYBus = 0;
	p.offset = -0.25f;
	videoBusPublishWaveformSampler(sampler.id(), p);
	for (bool full : {false, true}) {
		renderer.setFullPrecision(full);
		renderer.beginPass();
		VideoFrame picture;
		check(renderer.renderBusInPass(sampler.id(), 8, 8, picture) == Status::Ok && picture.data()[0] == 0,
			"ordinary picture reads clip the signed waveform");
		const auto* signedRead = read(sampler.id(), 8, 8);
		check(signedRead && signedRead[0] == -0.25f, "an ordinary read leaves the waveform signal signed");
	}

	for (int i = 0; i < 120; ++i) renderer.beginPass();
	check(!VideoGraphRendererTestAccess::hasStore(renderer, sampler.id()), "idle waveform cache and planes expire after 120 passes");
}

struct WaveformOverwriteHook {
	static WaveformBank* bankPtr;
	static int targetBus;
	static int fired;
	static void sink(int bus, VideoBusNodeType, int, int, double, size_t) {
		if (bus == targetBus && bankPtr && !fired) {
			fired = 1;
			for (int k = 0; k < 5; ++k) {
				bankPtr->start(4, 48000.f);
				for (int i = 0; i < 4; ++i) bankPtr->push(0.2f * (k + 1));
			}
		}
	}
};
WaveformBank* WaveformOverwriteHook::bankPtr = nullptr;
int WaveformOverwriteHook::targetBus = 0;
int WaveformOverwriteHook::fired = 0;

void waveformOverwriteRecovery() {
	using namespace waveform_sampler;
	const float samples[]{0.375f, 1.f, -0.5f, -1.f};
	const float nonFinite[]{std::numeric_limits<float>::quiet_NaN(),
		std::numeric_limits<float>::infinity(), -std::numeric_limits<float>::infinity()};
	for (float pos : nonFinite) {
		for (auto edge : {WaveformEdge::Wrap, WaveformEdge::Clamp, WaveformEdge::Mirror}) {
			for (bool step : {false, true}) {
				check(lookup(samples, 4, pos, edge, step) == samples[0],
					"waveform lookup treats nonfinite position as zero");
			}
		}
	}

	VideoBusOwner sampler, coordX;
	VideoOutputTaps taps;
	const int contourBus = static_cast<int>(taps.publish(1, sampler.id(), true));
	WaveformBank bank;
	auto pushConstant = [&](float v) {
		bank.start(4, 48000.f);
		for (int i = 0; i < 4; ++i) bank.push(v);
		return bank.capture();
	};
	const uint64_t cap1 = pushConstant(0.1f);
	WaveformSamplerParams p;
	p.storeSlotId = bank.slot();
	p.ownerId = bank.owner();
	p.captureId = cap1;
	p.wantedOutputs = 3;
	p.gain = 1.f;
	p.offset = 0.f;
	videoBusPublishWaveformSampler(sampler.id(), p);
	// Advance 5 more captures before the renderer reads, overwriting cap1 in the 4-buffer ring.
	uint64_t latest = cap1;
	for (int k = 2; k <= 6; ++k) latest = pushConstant(0.1f * k);

	VideoGraphRenderer renderer;
	SignalView view;
	renderer.beginPass();
	const auto s1 = renderer.renderSignalInPass(sampler.id(), SignalRead::Native, 8, 8, view);
	check(s1 == Status::Ok && view.channels == 1 && near(view.c[0][0], 0.6f),
		"overwritten snapshot capture falls back to the newest complete capture of the same owner");
	// Next capture progresses normally.
	p.captureId = pushConstant(0.7f);
	videoBusPublishWaveformSampler(sampler.id(), p);
	renderer.beginPass();
	const auto s2 = renderer.renderSignalInPass(sampler.id(), SignalRead::Native, 8, 8, view);
	check(s2 == Status::Ok && view.channels == 1 && near(view.c[0][0], 0.7f),
		"captures keep progressing after fallback recovery");

	// Overwrite capture DURING operand resolution (copy must happen before operands).
	VideoArithmeticParams xSrc;
	xSrc.offset = 0.5f;
	videoBusPublishArithmetic(coordX.id(), xSrc);
	p.coordXBus = coordX.id();
	p.wantedOutputs = 1; // Leave contour as a late sibling.
	p.captureId = pushConstant(0.75f);
	videoBusPublishWaveformSampler(sampler.id(), p);

	WaveformOverwriteHook::bankPtr = &bank;
	WaveformOverwriteHook::targetBus = coordX.id();
	WaveformOverwriteHook::fired = 0;
	VideoGraphRenderer::setProfileSink(&WaveformOverwriteHook::sink);
	renderer.beginPass();
	SignalView busView, contourView;
	const auto sBus = renderer.renderSignalInPass(sampler.id(), SignalRead::Native, 8, 8, busView);
	const auto sContour = renderer.renderSignalInPass(contourBus, SignalRead::Native, 8, 8, contourView);
	VideoGraphRenderer::setProfileSink(nullptr);
	WaveformOverwriteHook::bankPtr = nullptr;
	check(WaveformOverwriteHook::fired == 1 && sBus == Status::Ok && sContour == Status::Ok &&
		busView.channels == 1 && contourView.channels == 1 && near(busView.c[0][0], 0.75f),
		"capture is copied before operand resolution so both outputs agree even if the bank wraps during operands");
	// Next pass progresses to the newest capture pushed during operand resolution (1.0f).
	p.coordXBus = 0;
	p.captureId = bank.capture();
	videoBusPublishWaveformSampler(sampler.id(), p);
	renderer.beginPass();
	const auto sAfter = renderer.renderSignalInPass(sampler.id(), SignalRead::Native, 8, 8, view);
	check(sAfter == Status::Ok && view.channels == 1 && near(view.c[0][0], 1.f),
		"pictures progress to the newer capture on the pass after operand-time wrap");

	// Failed read must preserve a valid cached waveform; only an empty cache returns Contended.
	p.storeSlotId = 0; // Guaranteed read failure for this owner.
	p.captureId = bank.capture() + 1;
	videoBusPublishWaveformSampler(sampler.id(), p);
	renderer.beginPass();
	const auto sCached = renderer.renderSignalInPass(sampler.id(), SignalRead::Native, 8, 8, view);
	check(sCached == Status::Ok && view.channels == 1 && near(view.c[0][0], 1.f),
		"a failed read keeps the renderer's previously cached waveform instead of returning Contended");
	VideoGraphRenderer coldRenderer;
	coldRenderer.beginPass();
	const auto sCold = coldRenderer.renderSignalInPass(sampler.id(), SignalRead::Native, 8, 8, view);
	check(sCold == Status::Contended, "a failed read returns Contended only when no cached waveform exists");
}

void waveformExtendedCoverage() {
	using namespace waveform_sampler;
	VideoBusOwner sampler, coord, xBusOwner, yBusOwner;
	VideoOutputTaps taps, coordTaps;
	const int contourBus = static_cast<int>(taps.publish(1, sampler.id(), true));
	const int yBus = static_cast<int>(coordTaps.publish(1, coord.id(), true));
	CoordinateParams identityCoord;
	identityCoord.wantedOutputs = 3;
	videoBusPublishCoordinate(coord.id(), identityCoord);
	WaveformBank bank;
	VideoGraphRenderer renderer;
	SignalView view;

	auto readPlane = [&](int bus, int w, int h) {
		const auto st = renderer.renderSignalInPass(bus, SignalRead::Native, w, h, view);
		check(st == Status::Ok && view.channels == 1, "extended waveform read succeeds");
		return view.c[0];
	};

	// 1) CONTOUR values in Down, Radial, Angle (including exact r = 0, 0.5, 1), all 3 contour modes.
	{
		// Down at 8x8 with constant value 0.5f.
		bank.start(4, 48000.f);
		for (int i = 0; i < 4; ++i) bank.push(0.5f);
		WaveformSamplerParams p;
		p.storeSlotId = bank.slot();
		p.ownerId = bank.owner();
		p.captureId = bank.capture();
		p.wantedOutputs = 3;
		p.axis = WaveformAxis::Down;
		p.gain = 1.f;
		p.offset = 0.f;
		const float edge8 = 1.5f / 8.f;
		for (int mode = 0; mode < 3; ++mode) {
			p.contour = static_cast<WaveformContour>(mode);
			videoBusPublishWaveformSampler(sampler.id(), p);
			renderer.beginPass();
			const float* img = readPlane(contourBus, 8, 8);
			for (int x : {0, 3, 4, 7}) {
				const float dist = 0.5f - (x + 0.5f) / 8.f;
				const float expected = contour(p.contour, dist, edge8, std::max(edge8, 0.005f));
				check(img && near(img[x], expected), "Down contour matches expected distance for all modes");
			}
		}

		// Radial and Angle at exact r = 0, 0.5, 1 using a 100x100 grid with patched X and Y coordinates.
		// Capture is linear ramp 0 -> 1 with Clamp edge so Radial value(r) == r.
		bank.start(3, 48000.f);
		bank.push(0.f);
		bank.push(0.5f);
		bank.push(1.f);
		p.captureId = bank.capture();
		p.edge = WaveformEdge::Clamp;
		p.coordXBus = xBusOwner.id();
		p.coordYBus = yBusOwner.id();
		batchConstant(yBusOwner.id(), 0.5f);
		const float edge100 = 1.5f / 100.f;
		const float hw100 = std::max(edge100, 0.005f);
		for (auto axis : {WaveformAxis::Radial, WaveformAxis::Angle}) {
			p.axis = axis;
			for (float r : {0.f, 0.5f, 1.f}) {
				// With w=100, h=100, inverseRadius = 2/100: dx = (x - 0.5)*100 -> r = 2*(x - 0.5) -> x = 0.5 + 0.5*r.
				batchConstant(xBusOwner.id(), 0.5f + 0.5f * r);
				for (int mode = 0; mode < 3; ++mode) {
					p.contour = static_cast<WaveformContour>(mode);
					// For Angle at y=0.5, x>=0.5: along = 0 -> lookup(0) = 0; use offset=0.5 so value=0.5.
					p.offset = axis == WaveformAxis::Angle ? 0.5f : 0.f;
					videoBusPublishWaveformSampler(sampler.id(), p);
					renderer.beginPass();
					const float* img = readPlane(contourBus, 100, 100);
					const float expectedDist = axis == WaveformAxis::Radial ? (r - 0.5f) : (0.5f - r);
					const float expected = contour(p.contour, expectedDist, edge100, hw100);
					check(img && near(img[0], expected, 1e-5f),
						"Radial and Angle contours match exact r = 0, 0.5, 1 in Fill, Line and Signed");
				}
			}
		}
	}

	// 2) 1D fast path vs general path for BUS and CONTOUR with non-flat capture and non-default SCALE, PHASE, GAIN.
	{
		constexpr int n = 16;
		bank.start(n, 48000.f);
		for (int i = 0; i < n; ++i)
			bank.push(0.75f * std::sin(6.2831853f * i / n) + 0.25f * ((i % 3) - 1));
		WaveformSamplerParams p;
		p.storeSlotId = bank.slot();
		p.ownerId = bank.owner();
		p.captureId = bank.capture();
		p.wantedOutputs = 3;
		p.scale = 1.35f;
		p.phase = 0.27f;
		p.gain = -1.4f;
		p.offset = 0.3f;
		constexpr int w = 177, h = 113;

		// Build exact pixel-centre coordinate float frames (to verify exact zero diff when inputs are exact)
		// AND also compare against identity CoordinateProcessor (which has <= 1 ULP input rounding).
		const int slotX = frameRingAllocateSlot();
		const int slotY = frameRingAllocateSlot();
		std::vector<float> exactX(static_cast<size_t>(w) * h * 4), exactY(static_cast<size_t>(w) * h * 4);
		for (int y = 0; y < h; ++y) {
			for (int x = 0; x < w; ++x) {
				const size_t base = (static_cast<size_t>(y) * w + x) * 4;
				const float xv = ((x + 0.5f) / w) * 255.f;
				const float yv = ((y + 0.5f) / h) * 255.f;
				exactX[base] = exactX[base + 1] = exactX[base + 2] = xv;
				exactX[base + 3] = 255.f;
				exactY[base] = exactY[base + 1] = exactY[base + 2] = yv;
				exactY[base + 3] = 255.f;
			}
		}
		frameRingSetCapacity(slotX, 2);
		frameRingSetCapacity(slotY, 2);
		frameRingPushFloatOnly(slotX, 1, exactX, w, h);
		frameRingPushFloatOnly(slotY, 1, exactY, w, h);
		VideoBusOwner empty, delayX, delayY;
		videoBusPublishFrameDelay(delayX.id(), empty.id(), {slotX, 2, 0, 1});
		videoBusPublishFrameDelay(delayY.id(), empty.id(), {slotY, 2, 0, 1});
		renderer.setFullPrecision(true);

		for (auto axis : {WaveformAxis::Across, WaveformAxis::Down}) {
			for (int mode = 0; mode < 3; ++mode) {
				p.axis = axis;
				p.contour = static_cast<WaveformContour>(mode);
				p.coordXBus = p.coordYBus = 0;
				videoBusPublishWaveformSampler(sampler.id(), p);
				renderer.beginPass();
				const float* fastBusPtr = readPlane(sampler.id(), w, h);
				const float* fastContourPtr = readPlane(contourBus, w, h);
				const std::vector<float> fastBus(fastBusPtr, fastBusPtr + w * h);
				const std::vector<float> fastContour(fastContourPtr, fastContourPtr + w * h);

				p.coordXBus = coord.id();
				p.coordYBus = yBus;
				videoBusPublishWaveformSampler(sampler.id(), p);
				renderer.beginPass();
				const float* genBus = readPlane(sampler.id(), w, h);
				const float* genContour = readPlane(contourBus, w, h);
				float maxBusDiff = 0.f, maxContourDiff = 0.f;
				for (size_t i = 0; i < fastBus.size(); ++i) {
					maxBusDiff = std::max(maxBusDiff, std::abs(fastBus[i] - genBus[i]));
					maxContourDiff = std::max(maxContourDiff, std::abs(fastContour[i] - genContour[i]));
				}
				// Identity CoordinateProcessor computes (x - 0.5f) * 1.f + 0.5f, which can differ by up to 1 ULP
				// (~6e-8), amplified by scale*n*|gain| on BUS and divided by edge (1.5/113) on Fill/Line CONTOUR.
				check(maxBusDiff < 2e-5f && maxContourDiff < 5e-4f,
					"1D fast path matches identity CoordinateProcessor general path for BUS and CONTOUR");

				p.coordXBus = delayX.id();
				p.coordYBus = delayY.id();
				videoBusPublishWaveformSampler(sampler.id(), p);
				renderer.beginPass();
				const float* exactGenBus = readPlane(sampler.id(), w, h);
				const float* exactGenContour = readPlane(contourBus, w, h);
				float exactBusDiff = 0.f, exactContourDiff = 0.f;
				for (size_t i = 0; i < fastBus.size(); ++i) {
					exactBusDiff = std::max(exactBusDiff, std::abs(fastBus[i] - exactGenBus[i]));
					exactContourDiff = std::max(exactContourDiff, std::abs(fastContour[i] - exactGenContour[i]));
				}
				check(exactBusDiff < 5e-5f && exactContourDiff < 5e-4f,
					"1D fast path matches float-frame general path for BUS and CONTOUR");
			}
		}
		frameRingReleaseSlot(slotX);
		frameRingReleaseSlot(slotY);
	}

	// 3) Non-finite pictures on X IN and Y IN produce finite BUS and CONTOUR across all axes.
	{
		const int slot = frameRingAllocateSlot();
		constexpr int w = 16, h = 12;
		const float nan = std::numeric_limits<float>::quiet_NaN();
		const float inf = std::numeric_limits<float>::infinity();
		std::vector<float> bad(static_cast<size_t>(w) * h * 4);
		for (size_t i = 0; i < bad.size(); i += 4) {
			const float v = (i / 4) % 3 == 0 ? nan : ((i / 4) % 3 == 1 ? inf : -inf);
			bad[i] = bad[i + 1] = bad[i + 2] = v;
			bad[i + 3] = 255.f;
		}
		frameRingSetCapacity(slot, 2);
		frameRingPushFloatOnly(slot, 1, bad, w, h);
		VideoBusOwner empty, badDelay;
		videoBusPublishFrameDelay(badDelay.id(), empty.id(), {slot, 2, 0, 1});
		renderer.setFullPrecision(true);

		WaveformSamplerParams p;
		p.storeSlotId = bank.slot();
		p.ownerId = bank.owner();
		p.captureId = bank.capture();
		p.wantedOutputs = 3;
		p.coordXBus = badDelay.id();
		p.coordYBus = badDelay.id();
		p.contour = WaveformContour::Signed;
		for (auto axis : {WaveformAxis::Across, WaveformAxis::Down, WaveformAxis::Radial, WaveformAxis::Angle}) {
			p.axis = axis;
			videoBusPublishWaveformSampler(sampler.id(), p);
			renderer.beginPass();
			const float* b = readPlane(sampler.id(), w, h);
			const float* c = readPlane(contourBus, w, h);
			const bool allFinite = b && c &&
				std::all_of(b, b + w * h, [](float v) { return std::isfinite(v); }) &&
				std::all_of(c, c + w * h, [](float v) { return std::isfinite(v); });
			check(allFinite, "non-finite X IN and Y IN pictures produce finite waveform BUS and CONTOUR");
		}
		frameRingReleaseSlot(slot);
	}
}

void waveformPublicReads() {
	const auto* api = reinterpret_cast<const VruBusApiV2*>(vruBusGetApi(VRU_BUS_API_VERSION_2));
	auto& service = renderService();
	service.setTickSource(testTick);
	service.setTimeSource(testTime);
	service.setThreadAutoStart(false);
	VideoBusOwner sampler;
	VideoOutputTaps taps;
	const int contour = static_cast<int>(taps.publish(1, sampler.id(), true));
	WaveformBank bank;
	WaveformSamplerParams p;
	p.storeSlotId = bank.slot();
	p.ownerId = bank.owner();
	p.wantedOutputs = 3;
	p.gain = 1.f;
	p.offset = 0.f;
	p.contour = WaveformContour::Signed;
	bank.start(4, 48000.f);
	for (int i = 0; i < 4; ++i) bank.push(0.25f);
	p.captureId = bank.capture();
	videoBusPublishWaveformSampler(sampler.id(), p);
	for (bool threaded : {false, true}) {
		for (bool precise : {false, true}) {
			service.clear();
			service.setThreadMode(threaded);
			service.setFullPrecision(precise);
			for (int bus : {sampler.id(), contour}) {
				constexpr int w = 320, h = 240;
				std::vector<float> floats(w * h * 4);
				std::vector<uint8_t> bytes(w * h * 4);
				++serviceTick;
				// The first request registers interest and asks for a retained float plane.
				api->readFrameF32(bus, w, h, floats.data(), w * 4);
				if (threaded) service.runTickForTest();
				const auto root = service.frame(bus, w, h);
				VruBusReadInfo info{};
				info.structSize = sizeof(info);
				const bool v1Ok = api->v1.readFrame(bus, w, h, bytes.data(), w * 4) == VRU_BUS_OK;
				const auto v1Byte = bytes[(180 * w + 119) * 4];
				const bool byteOk = api->readFrameEx(bus, w, h, bytes.data(), w * 4, &info) == VRU_BUS_OK;
				const uint64_t tick = info.tick;
				const bool floatOk = api->readFrameF32Ex(bus, w, h, floats.data(), w * 4, &info) == VRU_BUS_OK;
				const size_t point = (180 * w + 119) * 4;
				const float value = bus == sampler.id() ? 0.25f : 0.25f - (1.f - 180.5f / h);
				const uint8_t byte = static_cast<uint8_t>(value * 255.f + 0.5f);
				check(root.signal && v1Ok && byteOk && floatOk && tick == info.tick && tick != 0 &&
					v1Byte == byte && bytes[point] == byte && near(floats[point], precise ? value : byte / 255.f) &&
					floats[point + 3] == 1.f, "waveform primary and contour agree through V1 bytes and V2 float modes");
			}
		}
	}
	service.clear();
	service.setThreadMode(false);
	service.setFullPrecision(false);
	service.setTickSource(nullptr);
	service.setTimeSource(nullptr);
}

void logicPictures() {
	VideoBusOwner owner, a, b, c;
	VideoOutputTaps taps;
	std::array<int, 4> outs{owner.id()};
	for (int i = 1; i < 4; ++i) outs[i] = static_cast<int>(taps.publish(i, owner.id(), true));
	auto renderer = std::make_unique<VideoGraphRenderer>();
	VideoLogicParams p;
	p.inputBus[0] = a.id();
	p.inputBus[1] = b.id();
	p.inputBus[2] = c.id();
	p.palette = LogicPalette::Grey;
	const auto read = [&](int output) {
		SignalView view;
		check(renderer->renderSignalInPass(outs[output], SignalRead::Native, 177, 113, view) == Status::Ok,
			"logic draw succeeds");
		return view.c[0] ? view.c[0][0] : -1.f;
	};
	const auto redraw = [&] {
		videoBusPublishVideoLogic(owner.id(), p);
		renderer->beginPass();
	};
	p.wantedOutputs = 15;
	for (auto [luma, code] : {std::pair<float, int>{-0.5f, 0}, {0.124f, 0}, {0.125f, 1}, {0.375f, 3},
		{0.5f, 4}, {0.875f, 7}, {1.5f, 7}}) {
		batchConstant(a.id(), luma);
		redraw();
		check(near(read(0), code / 7.f) && read(1) == ((code >> 2) & 1) && read(2) == ((code >> 1) & 1) &&
			read(3) == (code & 1) && renderer->busRenderCount(owner.id()) == 1, "quantisation and all three bit planes");
	}
	p.threshold = 0.75f;
	batchConstant(a.id(), 0.5f);
	redraw();
	check(near(read(0), 2.f / 7.f), "quantisation bias");
	p.threshold = 0.5f;
	struct Truth { float a, b; std::array<int, 5> expected; };
	for (const auto& row : {Truth{0.2f, 0.2f, {0, 0, 0, 1, 0}}, {0.8f, 0.2f, {0, 1, 1, 0, 1}},
		{0.2f, 0.8f, {0, 1, 1, 1, 0}}, {0.8f, 0.8f, {1, 1, 0, 0, 0}}}) {
		batchConstant(a.id(), row.a);
		batchConstant(b.id(), row.b);
		for (int i = 0; i < 5; ++i) {
			p.op = static_cast<LogicOp>(static_cast<int>(LogicOp::And) + i);
			redraw();
			check(read(0) == row.expected[i], "boolean and comparison truth table");
		}
	}
	batchConstant(a.id(), -0.2f);
	batchConstant(b.id(), -0.5f);
	p.op = LogicOp::Compare;
	redraw();
	check(read(0) == 1.f, "compare uses signed luma");

	p.op = LogicOp::Bits;
	p.threshold = 0.f;
	p.inputBus[0] = a.id();
	p.inputBus[1] = outs[1];
	p.inputBus[2] = owner.id();
	videoBusClear(a.id());
	p.wantedOutputs = 0;
	redraw();
	check(read(0) == 0.f && renderer->busRenderCount(owner.id()) == 1,
		"open inputs and direct self patches are low at zero threshold");
	batchConstant(a.id(), 1.f);
	check(read(1) == 0.f, "late bit retains the first operand snapshot");
	redraw();
	check(read(1) == 1.f, "the next pass sees the source");
	VideoArithmeticParams cycle;
	cycle.aBus = outs[1];
	videoBusPublishArithmetic(c.id(), cycle);
	p.inputBus[2] = c.id();
	redraw();
	SignalView view;
	check(renderer->renderSignalInPass(owner.id(), SignalRead::Native, 177, 113, view) == Status::Cycle,
		"an active operand catches an indirect cycle");
	p.op = LogicOp::Quant;
	redraw();
	check(read(0) == 1.f && renderer->busRenderCount(c.id()) == 0, "Quant ignores C even if its graph would cycle");

	batchConstant(a.id(), 0.5f);
	p.palette = LogicPalette::Rgb;
	p.hue = 1.f / 3.f;
	p.threshold = 0.5f;
	redraw();
	check(renderer->renderSignalInPass(owner.id(), SignalRead::Native, 177, 113, view) == Status::Ok &&
		view.channels == 3 && near(view.c[0][0], 0.f) && near(view.c[1][0], 1.f) && near(view.c[2][0], 0.f),
		"hue turns the red palette entry green");
	p.palette = LogicPalette::Custom;
	p.hue = 0.f;
	p.cycle = 1;
	p.customRgb[5][0] = 213;
	p.customRgb[5][1] = 57;
	p.customRgb[5][2] = 31;
	redraw();
	check(renderer->renderSignalInPass(owner.id(), SignalRead::Native, 177, 113, view) == Status::Ok &&
		near(view.c[0][0], 213.f / 255) && near(view.c[1][0], 57.f / 255) && near(view.c[2][0], 31.f / 255) &&
		read(1) == 1.f && read(2) == 0.f && read(3) == 0.f, "cycle shifts the custom palette and leaves bits alone");

	VideoBusOwner neutral, delayed, empty;
	ColorComponentsParams gray;
	gray.source = ComponentSource::RGB;
	for (int& channel : gray.rgbBus) channel = a.id();
	batchConstant(a.id(), 0.3f);
	videoBusPublishColorComponents(neutral.id(), gray);
	p.op = LogicOp::Bits;
	p.palette = LogicPalette::Grey;
	p.cycle = 0;
	p.threshold = 0.3f;
	p.inputBus[0] = a.id();
	p.inputBus[1] = neutral.id();
	p.inputBus[2] = 0;
	redraw();
	check(near(read(0), 6.f / 7.f), "neutral RGB and equal mono sit on the same inclusive threshold");

	const int slot = frameRingAllocateSlot();
	const float nan = std::numeric_limits<float>::quiet_NaN();
	const float inf = std::numeric_limits<float>::infinity();
	std::vector<float> card(177 * 113 * 4);
	for (size_t i = 0; i < card.size(); i += 4) {
		card[i] = nan;
		card[i + 1] = 255.f;
		card[i + 2] = inf;
		card[i + 3] = 255.f;
	}
	frameRingSetCapacity(slot, 2);
	frameRingPushFloatOnly(slot, 1, card, 177, 113);
	videoBusPublishFrameDelay(delayed.id(), empty.id(), {slot, 2, 0, 1});
	renderer->setFullPrecision(true);
	p.op = LogicOp::Quant;
	p.threshold = 0.5f;
	p.inputBus[0] = delayed.id();
	redraw();
	check(near(read(0), 5.f / 7.f), "nonfinite picture channels are zero while the finite green channel still sets the code");
	frameRingReleaseSlot(slot);

	p.inputBus[0] = 0;
	videoBusPublishVideoLogic(owner.id(), p);
	std::array<VideoBusOwner, 17> chain;
	for (size_t i = 0; i < chain.size(); ++i) {
		cycle.aBus = i ? chain[i - 1].id() : outs[1];
		videoBusPublishArithmetic(chain[i].id(), cycle);
	}
	for (bool cached : {false, true}) {
		for (int depth : {16, 17}) {
			renderer->beginPass();
			if (cached) renderer->renderSignalInPass(outs[1], SignalRead::Native, 7, 5, view);
			check(renderer->renderSignalInPass(chain[depth - 1].id(), SignalRead::Native, 7, 5, view) ==
				(depth == 16 ? Status::Ok : Status::Cycle), "logic tap respects depth limits in either order");
		}
	}
}

void logicState() {
	VideoBusOwner owner, ramps;
	VideoOutputTaps bits, rampsTaps;
	const int low = static_cast<int>(bits.publish(3, owner.id(), true));
	const int ramp = static_cast<int>(rampsTaps.publish(1, ramps.id(), true));
	auto small = std::make_unique<VideoGraphRenderer>();
	auto medium = std::make_unique<VideoGraphRenderer>();
	auto large = std::make_unique<VideoGraphRenderer>();
	const auto draw = [&](VideoGraphRenderer& renderer, int width, int height, int root) {
		SignalView view;
		check(renderer.renderSignalInPass(root, SignalRead::Native, width, height, view) == Status::Ok,
			"stateful logic renders");
		return view;
	};
	VideoLogicParams p;
	p.palette = LogicPalette::Grey;
	for (auto op : {LogicOp::Count, LogicOp::Shift}) {
		for (auto clock : {LogicClock::Pixel, LogicClock::Line, LogicClock::Frame}) {
			++p.clearCounter;
			p.clearField = p.fieldCounter;
			p.op = op;
			p.clock = clock;
			p.carry = op == LogicOp::Shift;
			p.divide = (clock == LogicClock::Pixel ? 40 : clock == LogicClock::Line ? 30 : 1);
			p.freeCode = video_logic::freeSeed(p.op, p.clock);
			p.freePhase = 0;
			for (int f = 0; f < 3; ++f, ++p.fieldCounter) {
				if (f > 0) video_logic::advanceFreeState(p.freeCode, p.freePhase, p.op, p.clock, p.carry, p.divide, 1);
				videoBusPublishVideoLogic(owner.id(), p);
				small->beginPass();
				medium->beginPass();
				large->beginPass();
				const auto base = draw(*small, 320, 240, owner.id());
				const auto m = draw(*medium, 640, 480, owner.id());
				const auto l = draw(*large, 960, 720, owner.id());
				bool match = base.channels == 1 && m.channels == 1 && l.channels == 1;
				for (int y = 0; match && y < 480; ++y)
					for (int x = 0; match && x < 640; ++x)
						match = m.c[0][640 * y + x] == base.c[0][320 * (y / 2) + x / 2];
				for (int y = 0; match && y < 240; ++y)
					for (int x = 0; match && x < 320; ++x)
						match = l.c[0][960 * (3 * y + 1) + 3 * x + 1] == base.c[0][320 * y + x];
				check(match, "open-input logic agrees across 320, 640 and 960 wide renderers");
				if (op == LogicOp::Count && base.channels) {
					bool exact = true;
					for (int y = 0; exact && y < 240; ++y)
						for (int x = 0; exact && x < 320; ++x) {
							const int expected = clock == LogicClock::Pixel ? x / 40 : clock == LogicClock::Line ? y / 30 : f;
							exact = near(base.c[0][320 * y + x], expected / 7.f);
						}
					check(exact, "pixel bars, line bars and field count agree with the scan equations");
				}
				const auto late = draw(*small, 320, 240, low);
				check(late.channels && base.channels && near(late.c[0][0], std::lround(7.f * base.c[0][0]) & 1),
					"a late root uses the same field grid");
			}
		}
	}
	p.op = LogicOp::Count;
	p.clock = LogicClock::Frame;
	p.divide = 1;
	p.clearField = p.fieldCounter;
	++p.clearCounter;
	p.freeCode = video_logic::freeSeed(p.op, p.clock);
	p.freePhase = 0;
	videoBusPublishVideoLogic(owner.id(), p);
	small->beginPass();
	const auto reset = draw(*small, 320, 240, owner.id());
	check(reset.channels && reset.c[0][0] == 0.f, "reset clears frame clock state");
	p.fieldCounter += 5;
	video_logic::advanceFreeState(p.freeCode, p.freePhase, p.op, p.clock, p.carry, p.divide, 5);
	videoBusPublishVideoLogic(owner.id(), p);
	for (int i = 0; i < 2; ++i) {
		small->beginPass();
		const auto settled = draw(*small, 320, 240, owner.id());
		check(settled.channels && near(settled.c[0][0], 5.f / 7.f), "jump five fields and step only once, even across passes");
	}
	RampsParams source;
	source.freqA = 16.f;
	source.phaseA = 0.9828125f;
	source.wantedOutputs = 2;
	videoBusPublishRamps(ramps.id(), source);
	p.inputBus[0] = ramp;
	p.carry = false;
	++p.clearCounter;
	p.clearField = p.fieldCounter++;
	videoBusPublishVideoLogic(owner.id(), p);
	const auto firstPixel = [&](VideoGraphRenderer& renderer, int w, int h) {
		renderer.beginPass();
		const auto result = draw(renderer, w, h, owner.id());
		return result.channels ? result.c[0][0] : -1.f;
	};
	const float largeFirst = firstPixel(*medium, 640, 480);
	const float smallAfter = firstPixel(*small, 320, 240);
	small = std::make_unique<VideoGraphRenderer>();
	medium = std::make_unique<VideoGraphRenderer>();
	const float smallFirst = firstPixel(*small, 320, 240);
	const float largeAfter = firstPixel(*medium, 640, 480);
	check(smallAfter == 0.f && near(largeFirst, 1.f / 7.f) && smallFirst == smallAfter && largeAfter == largeFirst,
		"the wrapped ramp produces independent deterministic grids in either size order");
	for (int i = 0; i < 120; ++i) small->beginPass();
	check(!VideoGraphRendererTestAccess::hasStore(*small, owner.id()), "logic planes and scan state expire after 120 unused passes");
	int lfsr = 1;
	for (int expected : {2, 5, 3, 7, 6, 4, 1}) {
		lfsr = video_logic::lfsrStep(lfsr);
		check(lfsr == expected, "the shift generator visits all seven nonzero states");
	}
	check(video_logic::frameCell(0, false, false, false, false, 7) == 4, "skipped LFSR fields account for leaving zero");
}

void logicShiftInputs() {
	constexpr int w = 320, h = 240;
	VideoBusOwner logic, stripe, reset;
	const int image = videoExternalFrameAllocate();
	std::vector<unsigned char> rgba(w * h * 4, 255);
	for (int y = 0; y < h; ++y)
		for (int x = 0; x < w; ++x)
			std::fill_n(&rgba[(y * w + x) * 4], 3, x >= 16 && x < 24 ? 255 : 0);
	videoExternalFramePublish(image, rgba.data(), w, h, 0.0);
	videoBusPublishExternalFrame(stripe.id(), image);
	VideoLogicParams p;
	p.op = LogicOp::Shift;
	p.palette = LogicPalette::Grey;
	p.divide = 8;
	p.inputBus[0] = stripe.id();
	VideoGraphRenderer renderer;
	SignalView view;
	const auto read = [&] {
		videoBusPublishVideoLogic(logic.id(), p);
		renderer.beginPass();
		return renderer.renderSignalInPass(logic.id(), SignalRead::Native, w, h, view) == Status::Ok &&
			view.channels == 1;
	};
	bool exact = read();
	for (int i = 0; exact && i < w * h; ++i) {
		const int x = i % w;
		int code = 0;
		if (x >= 16 && x < 40) code = 1 << ((x - 16) / 8);
		exact &= near(view.c[0][i], code / 7.f);
	}
	check(exact, "Shift moves a white stripe through the three bits on every row");
	p.clock = LogicClock::Frame;
	p.divide = 1;
	++p.clearCounter;
	p.fieldCounter = 3;
	p.inputBus[1] = reset.id();
	batchConstant(reset.id(), 1.f);
	check(read() && view.c[0][20] == 0.f, "B clears Shift during a multi-field catch-up");
	batchConstant(reset.id(), 0.f);
	++p.fieldCounter;
	check(read() && near(view.c[0][20], 1.f / 7.f) && view.c[0][24] == 0.f, "one captured high field sets the low bit");
	p.fieldCounter += 100;
	check(read() && view.c[0][20] == 1.f && view.c[0][24] == 0.f, "holding the newest input catches up a hundred fields");
	videoExternalFrameRelease(image);
}

void logicDivideLoweredBurst() {
	VideoBusOwner logic, gate;
	batchConstant(gate.id(), 1.f);
	VideoLogicParams p;
	p.op = LogicOp::Count;
	p.clock = LogicClock::Frame;
	p.palette = LogicPalette::Grey;
	p.inputBus[0] = gate.id();
	p.divide = 16;
	p.clearCounter = 1;
	p.clearField = 0;
	p.fieldCounter = 0;
	VideoGraphRenderer renderer;
	auto drawCode = [&] {
		videoBusPublishVideoLogic(logic.id(), p);
		renderer.beginPass();
		SignalView view;
		check(renderer.renderSignalInPass(logic.id(), SignalRead::Native, 16, 12, view) == Status::Ok,
			"patched frame count renders");
		return view.channels ? static_cast<int>(std::lround(view.c[0][0] * 7.f)) : -1;
	};
	check(drawCode() == 0, "patched frame count starts at zero");
	p.fieldCounter = 15;
	check(drawCode() == 0, "15 fields at divide 16 keep code at zero with phase 15");
	p.divide = 3;
	p.fieldCounter = 16;
	check(drawCode() == 1, "lowering divide from 16 to 3 completes at most the in-progress cycle on the next field");
	p.fieldCounter = 17;
	check(drawCode() == 1, "one field after completing the cycle stays at code 1");
	p.fieldCounter = 19;
	check(drawCode() == 2, "three fields after completing the cycle advance to code 2");
}

void logicOptimizedParityAndExtended() {
	using namespace video_logic;
	constexpr int w = 193, h = 101; // 19,493 > 16,384 pixels, not a multiple of 320x240.
	const int imgA = videoExternalFrameAllocate();
	const int imgB = videoExternalFrameAllocate();
	const int imgC = videoExternalFrameAllocate();
	std::vector<unsigned char> rgbaA(w * h * 4, 255), rgbaB(w * h * 4, 255), rgbaC(w * h * 4, 255);
	for (int y = 0; y < h; ++y) {
		for (int x = 0; x < w; ++x) {
			const size_t i = (static_cast<size_t>(y) * w + x) * 4;
			if ((x + y) % 11 == 0) {
				const unsigned char g = static_cast<unsigned char>((x * 7 + y * 13) & 255);
				rgbaA[i] = rgbaA[i + 1] = rgbaA[i + 2] = g;
			}
			else {
				rgbaA[i] = static_cast<unsigned char>((x * 19 + y * 3) & 255);
				rgbaA[i + 1] = static_cast<unsigned char>((x * 5 + y * 23) & 255);
				rgbaA[i + 2] = static_cast<unsigned char>((x * 11 + y * 17) & 255);
			}
			rgbaB[i] = static_cast<unsigned char>((x * 13 + y * 29 + 50) & 255);
			rgbaB[i + 1] = static_cast<unsigned char>((x * 31 + y * 7 + 90) & 255);
			rgbaB[i + 2] = static_cast<unsigned char>((x * 3 + y * 41 + 17) & 255);
			rgbaC[i] = static_cast<unsigned char>(((x ^ y) * 9) & 255);
			rgbaC[i + 1] = static_cast<unsigned char>(((x + 2 * y) * 15) & 255);
			rgbaC[i + 2] = static_cast<unsigned char>(((3 * x + y) * 7) & 255);
		}
	}
	videoExternalFramePublish(imgA, rgbaA.data(), w, h, 0.0);
	videoExternalFramePublish(imgB, rgbaB.data(), w, h, 0.0);
	videoExternalFramePublish(imgC, rgbaC.data(), w, h, 0.0);

	VideoBusOwner logic, busA, busB, busC;
	VideoOutputTaps taps;
	std::array<int, 4> outs{logic.id()};
	for (int i = 1; i < 4; ++i) outs[i] = static_cast<int>(taps.publish(i, logic.id(), true));
	videoBusPublishExternalFrame(busA.id(), imgA);
	videoBusPublishExternalFrame(busB.id(), imgB);
	videoBusPublishExternalFrame(busC.id(), imgC);

	auto lumaAt = [](const std::vector<unsigned char>& rgba, int x, int y, int width) {
		const size_t i = (static_cast<size_t>(y) * width + x) * 4;
		return componentLuma({rgba[i] / 255.f, rgba[i + 1] / 255.f, rgba[i + 2] / 255.f});
	};

	// 1) Every stateless op pixel-for-pixel against reference point function on non-flat RGB > 16,384 px.
	{
		VideoLogicParams p;
		p.inputBus[0] = busA.id();
		p.inputBus[1] = busB.id();
		p.inputBus[2] = busC.id();
		p.wantedOutputs = 15;
		p.palette = LogicPalette::Rgb;
		p.cycle = 3;
		p.threshold = 0.43f;
		VideoGraphRenderer renderer;
		for (auto op : {LogicOp::Quant, LogicOp::Bits, LogicOp::And, LogicOp::Or, LogicOp::Xor, LogicOp::Not, LogicOp::Compare}) {
			p.op = op;
			videoBusPublishVideoLogic(logic.id(), p);
			renderer.beginPass();
			SignalView vBus, vB2, vB1, vB0;
			bool ok = renderer.renderSignalInPass(outs[0], SignalRead::Native, w, h, vBus) == Status::Ok &&
				renderer.renderSignalInPass(outs[1], SignalRead::Native, w, h, vB2) == Status::Ok &&
				renderer.renderSignalInPass(outs[2], SignalRead::Native, w, h, vB1) == Status::Ok &&
				renderer.renderSignalInPass(outs[3], SignalRead::Native, w, h, vB0) == Status::Ok &&
				vBus.channels == 3;
			for (int y = 0; ok && y < h; ++y) {
				for (int x = 0; ok && x < w; ++x) {
					const size_t idx = static_cast<size_t>(y) * w + x;
					const float av = lumaAt(rgbaA, x, y, w);
					const float bv = lumaAt(rgbaB, x, y, w);
					const float cv = lumaAt(rgbaC, x, y, w);
					const bool ha = av >= p.threshold;
					const bool hb = bv >= p.threshold;
					const bool hc = cv >= p.threshold;
					uint8_t code = 0;
					switch (op) {
						case LogicOp::Quant: code = static_cast<uint8_t>(std::min(7, static_cast<int>(8.f * std::clamp(av + (0.5f - p.threshold), 0.f, 1.f)))); break;
						case LogicOp::Bits: code = static_cast<uint8_t>((ha << 2) | (hb << 1) | hc); break;
						case LogicOp::And: code = (ha && hb) ? 7 : 0; break;
						case LogicOp::Or: code = (ha || hb) ? 7 : 0; break;
						case LogicOp::Xor: code = (ha != hb) ? 7 : 0; break;
						case LogicOp::Not: code = ha ? 0 : 7; break;
						case LogicOp::Compare: code = (av - bv > p.threshold - 0.5f) ? 7 : 0; break;
						default: break;
					}
					const uint8_t rot = (code + p.cycle) & 7u;
					ok &= vBus.c[0][idx] == float((rot >> 2) & 1) &&
						vBus.c[1][idx] == float((rot >> 1) & 1) &&
						vBus.c[2][idx] == float(rot & 1) &&
						vB2.c[0][idx] == float((code >> 2) & 1) &&
						vB1.c[0][idx] == float((code >> 1) & 1) &&
						vB0.c[0][idx] == float(code & 1);
				}
			}
			check(ok, "optimized stateless Video Logic matches point function pixel for pixel on non-flat 193x101 RGB");
		}
	}

	// 2) Stateful patched & open-input pixel-for-pixel against reference point function at 193x101 + 1440x1080 mapping.
	{
		auto sampleRefBit = [&](const std::vector<unsigned char>& rgba, int gx, int gy, float threshold) {
			const float px = std::clamp((gx + 0.5f) * w / gridWidth - 0.5f, 0.f, static_cast<float>(w - 1));
			const float py = std::clamp((gy + 0.5f) * h / gridHeight - 0.5f, 0.f, static_cast<float>(h - 1));
			const int x0 = static_cast<int>(px), x1 = std::min(x0 + 1, w - 1);
			const int y0 = static_cast<int>(py), y1 = std::min(y0 + 1, h - 1);
			const float bx = px - x0, by = py - y0;
			const float top = lumaAt(rgba, x0, y0, w) + bx * (lumaAt(rgba, x1, y0, w) - lumaAt(rgba, x0, y0, w));
			const float bot = lumaAt(rgba, x0, y1, w) + bx * (lumaAt(rgba, x1, y1, w) - lumaAt(rgba, x0, y1, w));
			return top + by * (bot - top) >= threshold;
		};

		VideoGraphRenderer renderer;
		VideoLogicParams p;
		p.palette = LogicPalette::Rgb;
		p.wantedOutputs = 15;
		p.divide = 5;
		p.threshold = 0.48f;
		p.cycle = 2;
		for (bool patched : {false, true}) {
			p.inputBus[0] = patched ? busA.id() : 0;
			p.inputBus[1] = patched ? busB.id() : 0;
			for (auto op : {LogicOp::Count, LogicOp::Shift}) {
				for (auto clk : {LogicClock::Pixel, LogicClock::Line, LogicClock::Frame}) {
					for (bool carry : {false, true}) {
						if (clk == LogicClock::Frame && carry) continue;
						p.op = op;
						p.clock = clk;
						p.carry = carry;
						++p.clearCounter;
						p.clearField = p.fieldCounter;
						p.freeCode = freeSeed(op, clk);
						p.freePhase = 0;

						std::array<uint8_t, gridWidth * gridHeight> refGrid{};
						std::array<Lane, gridWidth> refLanes{};
						const bool isCount = op == LogicOp::Count;
						const uint8_t seed = !isCount && !patched ? 1 : 0;
						refLanes.fill({seed, 0});
						uint8_t refFramePhase = 0;

						for (int stepIdx = 0; stepIdx < 2; ++stepIdx) {
							if (stepIdx > 0) {
								const uint32_t df = 6;
								p.fieldCounter += df;
								advanceFreeState(p.freeCode, p.freePhase, op, clk, carry, p.divide, df);
							}
							videoBusPublishVideoLogic(logic.id(), p);
							renderer.beginPass();
							SignalView vBus, vB0;
							bool ok = renderer.renderSignalInPass(outs[0], SignalRead::Native, w, h, vBus) == Status::Ok &&
								renderer.renderSignalInPass(outs[3], SignalRead::Native, w, h, vB0) == Status::Ok;

							// Step reference grid identically.
							const uint32_t elapsed = stepIdx == 0 ? 0 : 6;
							uint64_t fSteps = 0;
							bool runScan = true;
							if (clk == LogicClock::Frame) {
								fSteps = advancePhase(refFramePhase, elapsed, p.divide);
								runScan = fSteps > 0;
							}
							if (runScan) {
								Lane horiz = refLanes[0];
								for (int gy = 0; gy < gridHeight; ++gy) {
									if (!carry) horiz = {seed, 0};
									for (int gx = 0; gx < gridWidth; ++gx) {
										if (!carry && gy == 0 && clk == LogicClock::Line) refLanes[gx] = {seed, 0};
										const bool aBit = patched && sampleRefBit(rgbaA, gx, gy, p.threshold);
										const bool bBit = patched && sampleRefBit(rgbaB, gx, gy, p.threshold);
										auto& cell = refGrid[gy * gridWidth + gx];
										if (clk == LogicClock::Frame) cell = frameCell(cell, isCount, patched, aBit, bBit, fSteps);
										else {
											Lane& lane = clk == LogicClock::Line ? refLanes[gx] : horiz;
											cell = scanCell(lane, isCount, patched, aBit, bBit, p.divide);
										}
									}
								}
								if (clk == LogicClock::Pixel) refLanes[0] = horiz;
								// On open-input multi-field jump (stepIdx==1, elapsed==6) with carry, reference must advance 5 skipped fields too!
								if (!patched && carry && stepIdx > 0 && elapsed > 1) {
									Lane l{p.freeCode, p.freePhase};
									if (clk == LogicClock::Pixel) {
										for (int gy = 0; gy < gridHeight; ++gy)
											for (int gx = 0; gx < gridWidth; ++gx)
												refGrid[gy * gridWidth + gx] = scanCell(l, isCount, false, false, false, p.divide);
									}
									else if (clk == LogicClock::Line) {
										for (int gy = 0; gy < gridHeight; ++gy) {
											const uint8_t c = scanCell(l, isCount, false, false, false, p.divide);
											std::fill_n(refGrid.data() + gy * gridWidth, gridWidth, c);
										}
									}
								}
							}
							for (int y = 0; ok && y < h; ++y) {
								const int gy = static_cast<int>(((2ll * y + 1) * gridHeight) / (2ll * h));
								for (int x = 0; ok && x < w; ++x) {
									const int gx = static_cast<int>(((2ll * x + 1) * gridWidth) / (2ll * w));
									const uint8_t code = refGrid[gy * gridWidth + gx];
									const uint8_t rot = (code + p.cycle) & 7u;
									const size_t idx = static_cast<size_t>(y) * w + x;
									ok &= vBus.c[0][idx] == float((rot >> 2) & 1) &&
										vBus.c[1][idx] == float((rot >> 1) & 1) &&
										vBus.c[2][idx] == float(rot & 1) &&
										vB0.c[0][idx] == float(code & 1);
								}
							}
							check(ok, "optimized stateful Video Logic matches reference pixel for pixel at 193x101");
						}
					}
				}
			}
		}

		// 1440x1080 mapping check (4.5x non-integer scale, row-copy expansion).
		{
			constexpr int hw = 1440, hh = 1080;
			VideoGraphRenderer hiRes;
			p.inputBus[0] = p.inputBus[1] = 0;
			p.op = LogicOp::Shift;
			p.clock = LogicClock::Pixel;
			p.carry = true;
			p.divide = 14;
			p.palette = LogicPalette::Grey;
			p.cycle = 0;
			p.freeCode = 7;
			p.freePhase = 10;
			videoBusPublishVideoLogic(logic.id(), p);
			hiRes.beginPass();
			SignalView v;
			bool ok = hiRes.renderSignalInPass(outs[0], SignalRead::Native, hw, hh, v) == Status::Ok && v.channels == 1;
			std::array<uint8_t, gridWidth * gridHeight> ref{};
			Lane l{7, 10};
			for (int i = 0; i < gridWidth * gridHeight; ++i) ref[i] = scanCell(l, false, false, false, false, 14);
			for (int y = 0; ok && y < hh; ++y) {
				const int gy = static_cast<int>(((2ll * y + 1) * gridHeight) / (2ll * hh));
				for (int x = 0; ok && x < hw; ++x) {
					const int gx = static_cast<int>(((2ll * x + 1) * gridWidth) / (2ll * hw));
					ok &= near(v.c[0][static_cast<size_t>(y) * hw + x], ref[gy * gridWidth + gx] / 7.f);
				}
			}
			check(ok, "1440x1080 row-expanded stateful Video Logic matches exact cell mapping at every pixel");
		}
	}

	// 3) One worker vs pool parity for stateless and stateful Video Logic.
	{
		auto captureRun = [&]() {
			VideoGraphRenderer r;
			std::vector<float> out;
			VideoLogicParams p;
			p.wantedOutputs = 15;
			p.palette = LogicPalette::Rgb;
			p.cycle = 5;
			p.divide = 3;
			p.threshold = 0.45f;
			p.inputBus[0] = busA.id();
			p.inputBus[1] = busB.id();
			p.inputBus[2] = busC.id();
			for (auto op : {LogicOp::Quant, LogicOp::Bits, LogicOp::Compare, LogicOp::Count, LogicOp::Shift}) {
				p.op = op;
				p.clock = op == LogicOp::Count ? LogicClock::Frame : LogicClock::Pixel;
				p.carry = false;
				++p.clearCounter;
				p.clearField = 0;
				p.fieldCounter = 7;
				videoBusPublishVideoLogic(logic.id(), p);
				r.beginPass();
				for (int o = 0; o < 4; ++o) {
					SignalView v;
					check(r.renderSignalInPass(outs[o], SignalRead::Native, w, h, v) == Status::Ok,
						"worker parity render succeeds");
					for (int c = 0; c < v.channels; ++c) out.insert(out.end(), v.c[c], v.c[c] + v.pixels);
				}
			}
			return out;
		};
		const auto parallel = captureRun();
		std::atomic<bool> busy{false}, release{false};
		std::thread blocker([&] {
			render_pool::parallelChunks(1, [&](int) {
				busy.store(true, std::memory_order_release);
				while (!release.load(std::memory_order_acquire)) std::this_thread::yield();
			});
		});
		while (!busy.load(std::memory_order_acquire)) std::this_thread::yield();
		const auto serial = captureRun();
		release.store(true, std::memory_order_release);
		blocker.join();
		check(parallel == serial, "optimized Video Logic gives bit-identical floats with one worker and the pool");
	}

	// 4) Spectrum palette values at SAT = 1, SAT = 0, and SAT = 0.5.
	{
		VideoBusOwner lvl;
		VideoLogicParams p;
		p.op = LogicOp::Quant;
		p.palette = LogicPalette::Spectrum;
		p.inputBus[0] = lvl.id();
		p.wantedOutputs = 1;
		VideoGraphRenderer r;
		const std::array<std::array<float, 3>, 8> fullSat{{
			{0.f, 0.f, 0.f}, {1.f, 0.f, 0.f}, {1.f, 1.f, 0.f}, {0.f, 1.f, 0.f},
			{0.f, 1.f, 1.f}, {0.f, 0.f, 1.f}, {1.f, 0.f, 1.f}, {1.f, 1.f, 1.f}
		}};
		for (int code = 0; code < 8; ++code) {
			batchConstant(lvl.id(), (code + 0.5f) / 8.f);
			for (float sat : {1.f, 0.f, 0.5f}) {
				p.saturation = sat;
				videoBusPublishVideoLogic(logic.id(), p);
				r.beginPass();
				SignalView v;
				check(r.renderSignalInPass(logic.id(), SignalRead::Native, 4, 4, v) == Status::Ok && v.channels == 3,
					"spectrum palette renders 3 channels");
				for (int c = 0; c < 3; ++c) {
					const float base = fullSat[code][c];
					const float expected = (code == 0 || code == 7) ? base : (1.f - sat + sat * base);
					check(near(v.c[c][0], expected, 1e-5f), "Spectrum palette values match at SAT 1, 0 and 0.5");
				}
			}
		}
	}

	// 5) Non-finite A and B in Bits, Compare, Count and Shift.
	{
		const int slot = frameRingAllocateSlot();
		constexpr int fw = 8, fh = 8;
		const float nan = std::numeric_limits<float>::quiet_NaN();
		const float inf = std::numeric_limits<float>::infinity();
		std::vector<float> badA(fw * fh * 4), badB(fw * fh * 4);
		for (size_t i = 0; i < badA.size(); i += 4) {
			badA[i] = nan; badA[i + 1] = 255.f; badA[i + 2] = inf; badA[i + 3] = 255.f;     // luma = 0.7152
			badB[i] = -inf; badB[i + 1] = nan; badB[i + 2] = 255.f; badB[i + 3] = 255.f;    // luma = 0.0722
		}
		frameRingSetCapacity(slot, 2);
		frameRingPushFloatOnly(slot, 1, badA, fw, fh);
		const int slotB = frameRingAllocateSlot();
		frameRingSetCapacity(slotB, 2);
		frameRingPushFloatOnly(slotB, 1, badB, fw, fh);
		VideoBusOwner empty, dA, dB;
		videoBusPublishFrameDelay(dA.id(), empty.id(), {slot, 2, 0, 1});
		videoBusPublishFrameDelay(dB.id(), empty.id(), {slotB, 2, 0, 1});
		VideoGraphRenderer r;
		r.setFullPrecision(true);
		VideoLogicParams p;
		p.palette = LogicPalette::Grey;
		p.inputBus[0] = dA.id();
		p.inputBus[1] = dB.id();
		p.threshold = 0.5f;
		p.divide = 1;
		p.clock = LogicClock::Frame;
		auto codeOf = [&](LogicOp op, uint32_t fields) {
			p.op = op;
			++p.clearCounter;
			p.clearField = 0;
			p.fieldCounter = fields;
			videoBusPublishVideoLogic(logic.id(), p);
			r.beginPass();
			SignalView v;
			check(r.renderSignalInPass(logic.id(), SignalRead::Native, fw, fh, v) == Status::Ok, "non-finite logic op renders");
			return static_cast<int>(std::lround(v.c[0][0] * 7.f));
		};
		// A luma 0.7152 >= 0.5 (high), B luma 0.0722 < 0.5 (low).
		check(codeOf(LogicOp::Bits, 0) == 4, "Bits handles non-finite RGB channels on A and B");
		check(codeOf(LogicOp::Compare, 0) == 7, "Compare handles non-finite RGB channels on A and B");
		check(codeOf(LogicOp::Count, 3) == 3, "Count handles non-finite RGB channels on A and B");
		check(codeOf(LogicOp::Shift, 2) == 3, "Shift handles non-finite RGB channels on A and B");
		frameRingReleaseSlot(slot);
		frameRingReleaseSlot(slotB);
	}

	// 6) A gating Count (PIXEL, LINE, FRAME) and B clearing with PIXEL and LINE clocks.
	{
		const int gateImg = videoExternalFrameAllocate();
		const int clrImg = videoExternalFrameAllocate();
		std::vector<unsigned char> gateRgba(gridWidth * gridHeight * 4, 255);
		std::vector<unsigned char> clrRgba(gridWidth * gridHeight * 4, 255);
		for (int y = 0; y < gridHeight; ++y) {
			for (int x = 0; x < gridWidth; ++x) {
				const size_t i = (static_cast<size_t>(y) * gridWidth + x) * 4;
				const unsigned char g = (x < 160 && y < 120) ? 255 : 0;
				const unsigned char cl = ((x >= 80 && x < 100) || (y >= 60 && y < 80)) ? 255 : 0;
				gateRgba[i] = gateRgba[i + 1] = gateRgba[i + 2] = g;
				clrRgba[i] = clrRgba[i + 1] = clrRgba[i + 2] = cl;
			}
		}
		videoExternalFramePublish(gateImg, gateRgba.data(), gridWidth, gridHeight, 0.0);
		videoExternalFramePublish(clrImg, clrRgba.data(), gridWidth, gridHeight, 0.0);
		VideoBusOwner gateBus, clrBus;
		videoBusPublishExternalFrame(gateBus.id(), gateImg);
		videoBusPublishExternalFrame(clrBus.id(), clrImg);

		VideoGraphRenderer r;
		VideoLogicParams p;
		p.palette = LogicPalette::Grey;
		p.divide = 4;
		p.op = LogicOp::Count;
		p.inputBus[0] = gateBus.id();
		p.inputBus[1] = 0;

		// A gating Count in PIXEL: row 0 has A=1 for x<160 (counts up every 6 cells), A=0 for x>=160 (holds!).
		p.clock = LogicClock::Pixel;
		p.divide = 6;
		++p.clearCounter;
		videoBusPublishVideoLogic(logic.id(), p);
		r.beginPass();
		SignalView v;
		check(r.renderSignalInPass(logic.id(), SignalRead::Native, gridWidth, gridHeight, v) == Status::Ok &&
			static_cast<int>(std::lround(v.c[0][159] * 7.f)) == (159 / 6) % 8 &&
			static_cast<int>(std::lround(v.c[0][160] * 7.f)) == (160 / 6) % 8 &&
			static_cast<int>(std::lround(v.c[0][319] * 7.f)) == (160 / 6) % 8 &&
			static_cast<int>(std::lround(v.c[0][200 * gridWidth + 10] * 7.f)) == 0,
			"A gates Count in PIXEL mode: increments while A is high and holds while A is low");

		// A gating Count in FRAME: left-top quadrant counts 3 fields, right-bottom stays 0.
		p.clock = LogicClock::Frame;
		p.divide = 1;
		++p.clearCounter;
		p.clearField = 0;
		p.fieldCounter = 3;
		videoBusPublishVideoLogic(logic.id(), p);
		r.beginPass();
		check(r.renderSignalInPass(logic.id(), SignalRead::Native, gridWidth, gridHeight, v) == Status::Ok &&
			static_cast<int>(std::lround(v.c[0][10 * gridWidth + 10] * 7.f)) == 3 &&
			static_cast<int>(std::lround(v.c[0][200 * gridWidth + 200] * 7.f)) == 0,
			"A gates Count in FRAME mode");

		// B clearing with PIXEL and LINE clocks (Count and Shift, open A).
		p.inputBus[0] = 0;
		p.inputBus[1] = clrBus.id();
		p.divide = 4;
		for (auto op : {LogicOp::Count, LogicOp::Shift}) {
			p.op = op;
			p.clock = LogicClock::Pixel;
			++p.clearCounter;
			videoBusPublishVideoLogic(logic.id(), p);
			r.beginPass();
			check(r.renderSignalInPass(logic.id(), SignalRead::Native, gridWidth, gridHeight, v) == Status::Ok &&
				v.c[0][10 * gridWidth + 85] == 0.f &&
				static_cast<int>(std::lround(v.c[0][10 * gridWidth + 100] * 7.f)) == 0 &&
				static_cast<int>(std::lround(v.c[0][10 * gridWidth + 104] * 7.f)) == 1,
				"B clears Count and Shift in PIXEL clock and restarts from zero after B drops");

			p.clock = LogicClock::Line;
			++p.clearCounter;
			videoBusPublishVideoLogic(logic.id(), p);
			r.beginPass();
			check(r.renderSignalInPass(logic.id(), SignalRead::Native, gridWidth, gridHeight, v) == Status::Ok &&
				v.c[0][70 * gridWidth + 10] == 0.f &&
				static_cast<int>(std::lround(v.c[0][80 * gridWidth + 10] * 7.f)) == 0 &&
				static_cast<int>(std::lround(v.c[0][84 * gridWidth + 10] * 7.f)) == 1,
				"B clears Count and Shift in LINE clock and restarts from zero after B drops");
		}

		// 7) Field counter wrap from UINT32_MAX in patched FRAME Count.
		p.op = LogicOp::Count;
		p.clock = LogicClock::Frame;
		p.divide = 1;
		p.inputBus[0] = gateBus.id();
		p.inputBus[1] = 0;
		++p.clearCounter;
		p.clearField = std::numeric_limits<uint32_t>::max() - 1u;
		p.fieldCounter = std::numeric_limits<uint32_t>::max() - 1u;
		auto frameAt = [&](uint32_t fc) {
			p.fieldCounter = fc;
			videoBusPublishVideoLogic(logic.id(), p);
			r.beginPass();
			SignalView fv;
			check(r.renderSignalInPass(logic.id(), SignalRead::Native, gridWidth, gridHeight, fv) == Status::Ok, "wrap render ok");
			return static_cast<int>(std::lround(fv.c[0][0] * 7.f));
		};
		check(frameAt(std::numeric_limits<uint32_t>::max() - 1u) == 0 &&
			frameAt(std::numeric_limits<uint32_t>::max()) == 1 &&
			frameAt(0u) == 2 &&
			frameAt(2u) == 4,
			"patched FRAME Count wraps cleanly across UINT32_MAX");

		videoExternalFrameRelease(gateImg);
		videoExternalFrameRelease(clrImg);
	}

	videoExternalFrameRelease(imgA);
	videoExternalFrameRelease(imgB);
	videoExternalFrameRelease(imgC);
}

void logicLoopTwoSizes() {
	const auto play = [](bool threaded, bool precise) {
		VideoBusOwner logic, ramp, delay;
		VideoOutputTaps bits, rampsTaps;
		const int bit0 = static_cast<int>(bits.publish(3, logic.id(), true));
		const int rampA = static_cast<int>(rampsTaps.publish(1, ramp.id(), true));
		const int slot = frameRingAllocateSlot();
		RampsParams source;
		source.freqA = 16.f;
		source.phaseA = 0.9828125f;
		source.wantedOutputs = 2;
		videoBusPublishRamps(ramp.id(), source);
		RenderService service;
		service.setTickSource(testTick);
		service.setTimeSource(testTime);
		service.setThreadAutoStart(false);
		service.setThreadMode(threaded);
		service.setFullPrecision(precise);
		VideoLogicParams p;
		p.op = LogicOp::Count;
		p.clock = LogicClock::Frame;
		p.divide = 1;
		p.palette = LogicPalette::Grey;
		p.inputBus[0] = rampA;
		p.inputBus[1] = delay.id();
		std::array<int, 2> owners {};
		std::vector<VideoFrame> frames;
		if (precise) {
			std::vector<float> buffer(640 * 480 * 4);
			for (int i = 0; i < 2; ++i) {
				RenderService::ReadRequest request;
				request.busId = logic.id();
				request.width = 320 * (i + 1);
				request.height = 240 * (i + 1);
				request.floats = buffer.data();
				request.strideFloats = request.width * 4;
				service.read(request);
			}
		}
		for (int field = 0; field < 9; ++field) {
			p.fieldCounter = field;
			videoBusPublishVideoLogic(logic.id(), p);
			videoBusPublishFrameDelay(delay.id(), bit0, {slot, field, 0, 1});
			++serviceTick;
			if (threaded) {
				for (int i = 0; i < 2; ++i)
					service.touch(&owners[i], logic.id(), 320 * (i + 1), 240 * (i + 1));
				service.runTickForTest();
			}
			for (int i = 0; i < 2; ++i) {
				const auto result = service.frame(&owners[i], logic.id(), 320 * (i + 1), 240 * (i + 1));
				check(result.ok && result.signal && !result.cycle, "both live render sizes draw the Video Logic loop");
				frames.push_back(*result.pixels);
			}
		}
		frameRingReleaseSlot(slot);
		return frames;
	};
	for (bool precise : {false, true}) {
		const auto ui = play(false, precise);
		const auto threaded = play(true, precise);
		for (int size = 0; size < 2; ++size) {
			bool same = true;
			for (size_t f = size; f < ui.size(); f += 2)
				same &= ui[f] == threaded[f] && ui[f].precise == threaded[f].precise &&
					(!precise || !ui[f].precise.empty());
			check(same, size == 0 ? "320x240 shows the same loop in UI and thread mode with both sizes live"
				: "640x480 shows the same loop in UI and thread mode with both sizes live");
		}
	}
}

void logicLoopModes() {
	const auto play = [](int width, int height, int mode, bool precise) {
		VideoBusOwner owner, delay;
		const int slot = frameRingAllocateSlot();
		auto offline = std::make_unique<VideoGraphRenderer>();
		RenderService service;
		service.setTickSource(testTick);
		service.setTimeSource(testTime);
		service.setThreadAutoStart(false);
		service.setThreadMode(mode == 2);
		service.setFullPrecision(precise);
		offline->setFullPrecision(precise);
		VideoLogicParams p;
		p.op = LogicOp::Count;
		p.clock = LogicClock::Frame;
		p.palette = LogicPalette::Grey;
		p.inputBus[1] = delay.id();
		p.divide = 1;
		p.threshold = 0.25f;
		std::vector<VideoFrame> frames;
		for (int field = 0; field < 7; ++field) {
			p.fieldCounter = field;
			videoBusPublishVideoLogic(owner.id(), p);
			videoBusPublishFrameDelay(delay.id(), owner.id(), {slot, field, 0, 1});
			++serviceTick;
			if (mode == 0) {
				VideoFrame picture;
				offline->beginPass();
				check(offline->renderBusInPass(owner.id(), width, height, picture, precise) == Status::Ok,
					"offline renderer draws the Frame Delay loop");
				frames.push_back(std::move(picture));
				continue;
			}
			if (precise) {
				std::vector<float> buffer(static_cast<size_t>(width) * height * 4);
				RenderService::ReadRequest request;
				request.busId = owner.id();
				request.width = width;
				request.height = height;
				request.floats = buffer.data();
				request.strideFloats = static_cast<size_t>(width) * 4;
				service.read(request);
			}
			if (mode == 2) {
				service.touch(&owner, owner.id(), width, height);
				service.runTickForTest();
			}
			const auto result = mode == 2 ? service.frame(&owner, owner.id(), width, height) :
				service.frame(owner.id(), width, height);
			check(result.ok && result.signal && !result.cycle, "the service draws the Frame Delay loop");
			frames.push_back(*result.pixels);
		}
		frameRingReleaseSlot(slot);
		return frames;
	};
	for (auto [w, h] : {std::pair<int, int>{320, 240}, {640, 480}}) {
		for (bool precise : {false, true}) {
			const auto offline = play(w, h, 0, precise);
			const auto ui = play(w, h, 1, precise);
			const auto thread = play(w, h, 2, precise);
			bool equal = true;
			for (size_t f = 0; f < offline.size(); ++f)
				equal &= offline[f] == ui[f] && ui[f] == thread[f] &&
					offline[f].precise == ui[f].precise && ui[f].precise == thread[f].precise &&
					(!precise || !offline[f].precise.empty());
			check(equal, "logic and Frame Delay loop agrees in UI, thread and direct renderers at each size");
			check(!offline[0].empty() && !offline[1].empty() && !offline[2].empty() && !offline[3].empty() &&
				offline[0][0] == 0 && offline[1][0] == 36 && offline[2][0] == 73 && offline[3][0] == 0,
				"delayed logic picture actually resets the count and is not a bypassed loop");
		}
	}
}

}

int main(int argc, char**) {
	if (argc == 1) {
		waveformPictures();
		waveformOverwriteRecovery();
		waveformExtendedCoverage();
		waveformPublicReads();
		logicPictures();
		logicState();
		logicShiftInputs();
		logicDivideLoweredBurst();
		logicOptimizedParityAndExtended();
		logicLoopModes();
		logicLoopTwoSizes();
		filterPictures();
		filterExtendedCoverage();
		batchBWorkerParity();
		routerPictures();
		routerExtendedCoverage();
		routerStackNeutralBoundaries();
		routerNoLateExpansion();
		texturePictures();
		textureServiceModes();
		colorComponentMath();
		matrixMath();
		bandMath();
		batchSignalRoutes();
		batchGraphLimits();
		componentAssemblyAndBands();
		chromaMathAndColors();
		chromaHardToleranceBoundaries();
		bandNeutralBoundaries();
		batchNonFiniteInputs();
		batchNonFlatRampPixels();
		batchServiceModes();
		conversions();
		signedChain();
		signalFirstSignedChain();
		coordinates();
		sharedPair();
		cyclesAndDepth();
		signalDepthAndDelay();
		tapLifetime();
		changedRoutes();
		retryAndSibling();
		selfConnections();
		idleOutputs();
		pictureControls();
		arithmetic();
		arithmeticInputsAndLimits();
		serviceModes();
		shapesCoordinates();
		rampsCoordinatesAndTaps();
		signedDelayLoop();
		coordinateDelayServiceModes();
		rampsLateTapOperands();
		rampsSelfPatchAndCycles();
		rampsNanContainment();
		rampsUnreadTapNoStoreChurn();
		threadModeLargestSizeStoresDelay();
		rampsLayerBAndPolarTaps();
	}
	delayBusReuseInPass();
	concurrentTaps();
	concurrentSignedHistory();
	concurrentBatchTaps();
	std::printf("Signal layer: %d checks, %d failed\n", checks, failures);
	return failures != 0;
}
