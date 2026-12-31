// Frame Delay (VRU-27): a loop in the patch is legal when it goes through a delay.
//
// The first half of this file pins what the renderer does today, before the Frame Delay exists: a loop
// that meets a bus while it is still being drawn, or a graph deeper than 16 levels, is a cycle, and the
// caller gets the last good picture. Those pins stay in force after the Frame Delay is added (a loop with
// no delay is still an error). Run with VRU_PRINT_GOLDEN=1 to print the hashes.
// Needs no Rack SDK.

#include "video_bus.hpp"
#include "video_graph_renderer.hpp"
#include "render_service.hpp"
#include "frame_ring.hpp"
#include "video_external_frame.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <vector>

namespace {

using Frame = std::vector<unsigned char>;
constexpr int kW = 160;
constexpr int kH = 90;

int failures = 0;
int checks = 0;

void check(bool ok, const char* what) {
	++checks;
	if (!ok) {
		++failures;
		std::printf("  FAIL: %s\n", what);
	}
}

uint64_t hashFrame(const Frame& f) {
	uint64_t h = 1469598103934665603ull;
	for (unsigned char c : f) {
		h = (h ^ c) * 1099511628211ull;
	}
	return h;
}

bool printGolden() {
	static const bool on = std::getenv("VRU_PRINT_GOLDEN") != nullptr;
	return on;
}

void golden(const char* name, const Frame& f, uint64_t expected) {
	const uint64_t h = hashFrame(f);
	if (printGolden()) {
		std::printf("  GOLDEN %s %lluull\n", name, static_cast<unsigned long long>(h));
	}
	char text[160];
	std::snprintf(text, sizeof(text), "%s hash is pinned", name);
	check(h == expected, text);
}

void clearBuses() {
	for (int bus = 1; bus <= kVideoBusCount; ++bus) {
		videoBusClear(bus);
	}
}

void publishShapes(int bus) {
	ShapesParams s;
	s.sides = 5.f;
	s.size = 0.28f;
	s.x = -0.12f;
	s.y = 0.05f;
	videoBusPublishShapes(bus, s);
}

void publishRotator(int bus, int source) {
	RotatorParams r;
	r.angle = 0.04f;
	r.zoom = 1.04f;
	videoBusPublishRotator(bus, source, r);
}

void publishMixer(int bus, int a, int b) {
	BusMixerParams m;
	m.busB = b;
	m.mode = 1;
	m.mix = 0.8f;
	videoBusPublishBusMixer(bus, a, m);
}

void publishColor(int bus, int source) {
	ColorLabParams c;
	c.hue = 0.05f;
	videoBusPublishColorLab(bus, source, c);
}

// ---- Today: a two-node loop is a cycle and shows the last good picture ----
void testPinnedDirectLoop() {
	std::printf("pinned: a loop with no delay is a cycle\n");
	clearBuses();
	publishShapes(1);
	publishRotator(6, 1);       // not a loop yet: the Rotator reads the shape
	publishMixer(5, 1, 6);      // the mixer reads the shape and the Rotator
	VideoGraphRenderer r;
	const Frame good = r.renderBus(5, kW, kH);
	check(!good.empty() && !r.hasCycle(), "the acyclic graph renders");
	golden("acyclic mixer", good, 17676925611340756621ull);

	publishRotator(6, 5);       // now the Rotator reads the mixer: 5 -> 6 -> 5
	const Frame held = r.renderBus(5, kW, kH);
	check(r.hasCycle(), "the loop is reported as a cycle");
	check(!held.empty() && hashFrame(held) == hashFrame(good), "the cycle shows the last good picture, unchanged");
	check(r.hasSignal(), "the held picture counts as a signal");

	VideoGraphRenderer fresh;
	const Frame none = fresh.renderBus(5, kW, kH);
	check(fresh.hasCycle() && none.empty(), "a fresh renderer has no last good picture to show");

	// Entered from the other side of the loop it is the same error.
	VideoGraphRenderer other;
	check(other.renderBus(6, kW, kH).empty() && other.hasCycle(), "the loop is a cycle from the Rotator's side too");
	clearBuses();
}

// ---- Today: a chain 17 levels deep is too deep ----
void publishChain(int firstBus, int count, int sourceBus) {
	int source = sourceBus;
	for (int i = 0; i < count; ++i) {
		publishColor(firstBus + i, source);
		source = firstBus + i;
	}
}

void testPinnedDepth() {
	std::printf("pinned: a chain 17 levels deep is a cycle\n");
	clearBuses();
	publishShapes(10);
	publishChain(11, 16, 10);   // buses 11 to 26: the picture is 16 levels below the root
	VideoGraphRenderer r;
	const Frame good = r.renderBus(26, kW, kH);
	check(!good.empty() && !r.hasCycle(), "16 processors above the source render");
	golden("16 level chain", good, 96956861521169311ull);

	publishColor(9, 10);
	publishColor(11, 9);        // one more level: 17 processors above the source
	const Frame held = r.renderBus(26, kW, kH);
	check(r.hasCycle(), "17 levels is reported as a cycle");
	check(hashFrame(held) == hashFrame(good), "too deep shows the last good picture, unchanged");

	VideoGraphRenderer fresh;
	check(fresh.renderBus(26, kW, kH).empty() && fresh.hasCycle(), "too deep with no last good picture draws nothing");
	clearBuses();
}

// ---- The Frame Delay ----
// The rig's graph:  bus 1 Shapes; bus 4 Frame Delay of bus 6; bus 5 Bus Mixer (A bus 1, B bus 4); bus 6 Rotator of
// bus 5. The loop 5 -> 4 (delay) ... 6 -> 5 is cabled, and a Display would read bus 5. A tick is one count of the
// delay's frameCounter, which the module advances 60 times a second of audio time; the tests set it by hand.
constexpr int kShape = 1;
constexpr int kDelayBus = 4;
constexpr int kMixerBus = 5;
constexpr int kRotBus = 6;

void publishLoopMixer(int bus, int a, int b) {
	BusMixerParams m;
	m.busB = b;
	m.mode = 0;
	m.mix = 0.5f;
	videoBusPublishBusMixer(bus, a, m);
}

void publishLoopRotator(int bus, int source, float angle = 0.03f) {
	RotatorParams r;
	r.angle = angle;
	r.zoom = 1.06f;
	videoBusPublishRotator(bus, source, r);
}

FrameDelayParams delayParams(int slot, int counter, int frames, int clear = 0) {
	FrameDelayParams p;
	p.ringSlotId = slot;
	p.frameCounter = counter;
	p.clearCounter = clear;
	p.frames = frames;
	return p;
}

Frame blackFrame(int w = kW, int h = kH) {
	Frame f(static_cast<size_t>(w) * h * 4u, 0);
	for (size_t i = 3; i < f.size(); i += 4) f[i] = 255;
	return f;
}

double meanLuma(const Frame& f) {
	double sum = 0.0;
	for (size_t i = 0; i + 3 < f.size(); i += 4) sum += (f[i] * 0.2126 + f[i + 1] * 0.7152 + f[i + 2] * 0.0722) / 255.0;
	return f.empty() ? 0.0 : sum / static_cast<double>(f.size() / 4);
}

// The same loop with the delay replaced by a picture published from outside (an external frame), so the answer for
// tick n is worked out with no delay in the graph at all: source = rotate(mix(shape, previous source)).
struct Reference {
	int frameId = 0;
	Reference() {
		frameId = videoExternalFrameAllocate();
	}
	~Reference() {
		videoExternalFrameRelease(frameId);
		videoBusClear(10);
		videoBusClear(11);
		videoBusClear(12);
	}
	// The source the loop should hold at the end of a tick whose delay output was `delayed`.
	Frame next(const Frame& delayed) {
		videoExternalFramePublish(frameId, delayed.data(), kW, kH, 0.0);
		videoBusPublishExternalFrame(10, frameId);
		publishLoopMixer(11, kShape, 10);
		publishLoopRotator(12, 11);
		VideoGraphRenderer r;
		return r.renderBus(12, kW, kH);
	}
};

// (a) The loop renders with no cycle, evolves, and each tick's delay output is the last tick's source.
void testLoopThroughDelay() {
	std::printf("frame delay: a loop through a delay is not a cycle and evolves\n");
	clearBuses();
	const int slot = frameRingAllocateSlot();
	publishShapes(kShape);
	publishLoopMixer(kMixerBus, kShape, kDelayBus);
	publishLoopRotator(kRotBus, kMixerBus);
	VideoGraphRenderer display;
	VideoGraphRenderer reader;
	Reference ref;
	Frame previousSource = blackFrame();
	Frame firstMixer;
	bool noCycle = true, delayMatches = true, sourceMatches = true, evolves = true;
	uint64_t lastMixerHash = 0;
	for (int n = 1; n <= 6; ++n) {
		videoBusPublishFrameDelay(kDelayBus, kRotBus, delayParams(slot, n, 1));
		const Frame shown = display.renderBus(kMixerBus, kW, kH);
		noCycle = noCycle && !display.hasCycle() && !shown.empty();
		const Frame delayOut = reader.renderBus(kDelayBus, kW, kH);
		delayMatches = delayMatches && hashFrame(delayOut) == hashFrame(previousSource);
		const Frame expectedSource = ref.next(previousSource);
		FrameRingFrame stored;
		sourceMatches = sourceMatches && frameRingRead(slot, 0, stored) && stored.frameCounter == n && hashFrame(stored.rgba) == hashFrame(expectedSource);
		evolves = evolves && hashFrame(shown) != lastMixerHash;
		lastMixerHash = hashFrame(shown);
		if (n == 1) firstMixer = shown;
		previousSource = expectedSource;
	}
	check(noCycle, "the loop renders on every tick with no cycle");
	check(delayMatches, "tick n's delay output is byte for byte tick n-1's source");
	check(sourceMatches, "the stored picture is the source worked out with no delay in the graph");
	check(evolves, "the picture changes every tick");
	check(meanLuma(display.renderBus(kMixerBus, kW, kH)) > meanLuma(firstMixer), "the trail builds up over the ticks");
	frameRingReleaseSlot(slot);
	clearBuses();
}

// (b) Take the delay out of the same loop and it is the pinned cycle again.
void testLoopWithoutDelayIsStillACycle() {
	std::printf("frame delay: the same loop with the delay taken out is still a cycle\n");
	clearBuses();
	publishShapes(kShape);
	publishLoopRotator(kRotBus, kShape);
	publishLoopMixer(kMixerBus, kShape, kRotBus);
	VideoGraphRenderer r;
	const Frame good = r.renderBus(kMixerBus, kW, kH);
	check(!good.empty() && !r.hasCycle(), "before the loop is closed it renders");
	publishLoopRotator(kRotBus, kMixerBus);  // the Rotator reads the mixer, which reads the Rotator
	const Frame held = r.renderBus(kMixerBus, kW, kH);
	check(r.hasCycle() && hashFrame(held) == hashFrame(good), "closed with no delay it reports a cycle and shows the last good picture");
	VideoGraphRenderer fresh;
	check(fresh.renderBus(kMixerBus, kW, kH).empty() && fresh.hasCycle(), "and with no last good picture it draws nothing");

	// A delay elsewhere in the patch does not excuse a zero-delay loop.
	const int slot = frameRingAllocateSlot();
	publishLoopMixer(8, kShape, 9);
	publishLoopRotator(9, 8);
	videoBusPublishFrameDelay(kDelayBus, kShape, delayParams(slot, 1, 1));
	VideoGraphRenderer other;
	check(other.renderBus(8, kW, kH).empty() && other.hasCycle(), "a delay on another bus changes nothing about a loop without one");
	frameRingReleaseSlot(slot);
	clearBuses();
}

// (c) FRAMES = k gives the source as it was k ticks ago; before that, black.
void testDelayLength() {
	std::printf("frame delay: FRAMES picks how many ticks old the picture is\n");
	clearBuses();
	const int lengths[] = {1, 2, 5, 12, kFrameDelayMaxFrames};
	for (int k : lengths) {
		const int slot = frameRingAllocateSlot();
		publishShapes(kShape);
		VideoGraphRenderer r;
		VideoGraphRenderer ref;
		std::vector<Frame> sourceAt(1 + 40);
		bool right = true, blackFirst = true;
		for (int n = 1; n <= 36; ++n) {
			publishLoopRotator(7, kShape, 0.004f * static_cast<float>(n));
			sourceAt[static_cast<size_t>(n)] = ref.renderBus(7, kW, kH);
			videoBusPublishFrameDelay(kDelayBus, 7, delayParams(slot, n, k));
			const Frame out = r.renderBus(kDelayBus, kW, kH);
			if (n <= k) blackFirst = blackFirst && hashFrame(out) == hashFrame(blackFrame());
			else right = right && hashFrame(out) == hashFrame(sourceAt[static_cast<size_t>(n - k)]);
		}
		char text[120];
		std::snprintf(text, sizeof(text), "FRAMES %d gives the source as it was %d ticks ago", k, k);
		check(right, text);
		std::snprintf(text, sizeof(text), "FRAMES %d is black until a picture that old exists", k);
		check(blackFirst, text);
		frameRingReleaseSlot(slot);
	}
	clearBuses();
}

// Increasing FRAMES while the delay runs holds the last picture served until a new one is old enough.
void testLongerDelayHolds() {
	std::printf("frame delay: made longer, it holds the last picture served\n");
	clearBuses();
	const int slot = frameRingAllocateSlot();
	publishShapes(kShape);
	VideoGraphRenderer r;
	VideoGraphRenderer ref;
	std::vector<Frame> sourceAt(1 + 40);
	std::vector<Frame> outAt(1 + 40);
	const uint64_t black = hashFrame(blackFrame());
	auto lengthAt = [](int n) { return n <= 10 ? 3 : (n <= 24 ? 9 : 2); };   // longer at tick 11, shorter at 25
	for (int n = 1; n <= 30; ++n) {
		publishLoopRotator(7, kShape, 0.004f * static_cast<float>(n));
		sourceAt[static_cast<size_t>(n)] = ref.renderBus(7, kW, kH);
		videoBusPublishFrameDelay(kDelayBus, 7, delayParams(slot, n, lengthAt(n)));
		outAt[static_cast<size_t>(n)] = r.renderBus(kDelayBus, kW, kH);
	}
	auto same = [&](int outTick, int sourceTick) { return hashFrame(outAt[static_cast<size_t>(outTick)]) == hashFrame(sourceAt[static_cast<size_t>(sourceTick)]); };
	bool blackFirst = true, before = true, held = true, after = true, shorter = true, neverBlack = true;
	for (int n = 1; n <= 3; ++n) blackFirst = blackFirst && hashFrame(outAt[static_cast<size_t>(n)]) == black;
	for (int n = 4; n <= 10; ++n) before = before && same(n, n - 3);
	// At tick 10 the ring holds ticks 7 to 10. The picture of tick 7 is the oldest, and is 9 ticks old at tick 16.
	for (int n = 11; n <= 16; ++n) held = held && same(n, 7);
	for (int n = 17; n <= 24; ++n) after = after && same(n, n - 9);
	for (int n = 25; n <= 30; ++n) shorter = shorter && same(n, n - 2);
	for (int n = 4; n <= 30; ++n) neverBlack = neverBlack && hashFrame(outAt[static_cast<size_t>(n)]) != black;
	check(blackFirst, "at the start it is still black until a picture that old exists");
	check(before, "FRAMES 3 gives the source as it was 3 ticks ago");
	check(held, "made longer (3 to 9), it holds the last picture until it is 9 ticks old");
	check(after, "then it gives the source as it was 9 ticks ago");
	check(shorter, "made shorter (9 to 2), it gives the source as it was 2 ticks ago at once");
	check(neverBlack, "after its first picture it never goes black");

	// A reset still gives black: the hold is only for a delay that has shown a picture since its last clear.
	videoBusPublishFrameDelay(kDelayBus, 7, delayParams(slot, 31, 5, 1));
	check(hashFrame(r.renderBus(kDelayBus, kW, kH)) == black, "after a reset it is black again");
	videoBusPublishFrameDelay(kDelayBus, 7, delayParams(slot, 32, 5, 1));
	check(hashFrame(r.renderBus(kDelayBus, kW, kH)) == black, "and stays black until a picture that old exists");
	frameRingReleaseSlot(slot);
	clearBuses();
}

// A tick the delay is read at twice, a counter that jumps (a slow screen) and one that goes round the wrap.
void testDelayCounters() {
	std::printf("frame delay: repeated, skipped and wrapped counts\n");
	clearBuses();
	const int slot = frameRingAllocateSlot();
	publishShapes(kShape);
	VideoGraphRenderer r;
	VideoGraphRenderer ref;
	auto sourceFor = [&](int n) {
		publishLoopRotator(7, kShape, 0.004f * static_cast<float>(n));
		return ref.renderBus(7, kW, kH);
	};
	auto readAt = [&](int counter, int sourceTag, int frames) {
		publishLoopRotator(7, kShape, 0.004f * static_cast<float>(sourceTag));
		videoBusPublishFrameDelay(kDelayBus, 7, delayParams(slot, counter, frames));
		return r.renderBus(kDelayBus, kW, kH);
	};
	readAt(10, 10, 2);
	const Frame again = readAt(10, 99, 2);  // same tick, a source that has moved on: nothing more is stored
	FrameRingFrame head;
	check(frameRingCount(slot) == 1 && frameRingRead(slot, 0, head) && hashFrame(head.rgba) == hashFrame(sourceFor(10)),
		"a second read in the same tick stores nothing and keeps the first picture");
	check(hashFrame(again) == hashFrame(blackFrame()), "and the delay output is unchanged");
	readAt(11, 11, 2);
	// The screen skipped counts 12 and 13. At 14 the pictures are 11 (3 old) and 10 (4 old): the newest old enough is 11.
	const Frame skipped = readAt(14, 14, 2);
	check(hashFrame(skipped) == hashFrame(sourceFor(11)), "after skipped counts the newest picture that is old enough is used");
	// Round the wrap: 2^30 - 1, 2^30, 1, 2, 3 are consecutive ticks (the module wraps to 1, as Feedback does).
	frameRingClear(slot, 1);
	const int counts[] = {(1 << 30) - 1, 1 << 30, 1, 2, 3};
	Frame out;
	for (int i = 0; i < 5; ++i) {
		publishLoopRotator(7, kShape, 0.004f * static_cast<float>(100 + i));
		videoBusPublishFrameDelay(kDelayBus, 7, delayParams(slot, counts[i], 2, 1));
		out = r.renderBus(kDelayBus, kW, kH);
	}
	check(hashFrame(out) == hashFrame(sourceFor(102)), "the delay survives the counter wrapping round");
	frameRingReleaseSlot(slot);
	clearBuses();
}

uint64_t gTestTick = 0;
uint64_t testTickSource() {
	return gTestTick;
}

// (d) One store per tick, whoever reads and however many sizes there are.
void testOneStorePerTick() {
	std::printf("frame delay: one store per tick for every reader\n");
	clearBuses();
	const int slot = frameRingAllocateSlot();
	publishShapes(kShape);
	publishLoopMixer(kMixerBus, kShape, kDelayBus);
	publishLoopRotator(kRotBus, kMixerBus);
	ColorLabParams c;
	videoBusPublishColorLab(8, kMixerBus, c);  // a second consumer of the same loop
	RenderService svc;
	svc.setTickSource(testTickSource);
	svc.setHiddenRendering(false);
	std::vector<unsigned char> api(static_cast<size_t>(kW) * kH * 4u);
	bool oneEach = true, headRight = true, largeSizeStored = true, sameBothSizes = true, noCycle = true;
	for (int n = 1; n <= 8; ++n) {
		gTestTick = static_cast<uint64_t>(n);
		videoBusPublishFrameDelay(kDelayBus, kRotBus, delayParams(slot, n, 30));
		const auto c2 = svc.frame(kMixerBus, kW / 2, kH / 2);  // the small preview draws first
		const auto a = svc.frame(kMixerBus, kW, kH);   // two readers at one size
		const auto b = svc.frame(8, kW, kH);
		const auto d = svc.frame(kDelayBus, kW / 2, kH / 2);
		noCycle = noCycle && a.signal && !a.cycle && b.signal && !b.cycle && c2.signal && !c2.cycle && d.signal;
		const bool apiOk = svc.readCopy(kMixerBus, kW, kH, api.data(), static_cast<size_t>(kW) * 4u);  // an API read in the same tick
		noCycle = noCycle && apiOk;
		FrameRingFrame head;
		oneEach = oneEach && frameRingCount(slot) == n;
		headRight = headRight && frameRingRead(slot, 0, head) && head.frameCounter == n;
		largeSizeStored = largeSizeStored && head.width == kW && head.height == kH;
		// What the delay shows at the second size is the same history, resampled.
		const auto full = svc.frame(kDelayBus, kW, kH);
		sameBothSizes = sameBothSizes && std::fabs(meanLuma(*full.pixels) - meanLuma(*d.pixels)) < 0.02;
	}
	check(noCycle, "every reader gets a picture and none reports a cycle");
	check(oneEach, "after n ticks the delay has stored exactly n pictures, with readers at two sizes and an API read");
	check(headRight, "the newest stored picture belongs to the tick just drawn");
	check(largeSizeStored, "the larger size is stored even if the preview draws first");
	check(sameBothSizes, "a reader at another size sees the same delayed picture, resampled");
	frameRingReleaseSlot(slot);
	clearBuses();
}

void testApiBetweenUITicks() {
	clearBuses();
	const int slot = frameRingAllocateSlot();
	publishShapes(kShape);
	videoBusPublishFrameDelay(kDelayBus, kShape, delayParams(slot, 1, 1));
	RenderService service;
	service.setHiddenRendering(false);
	service.setTickSource(testTickSource);
	gTestTick = 100;
	service.frame(kDelayBus, kW / 2, kH / 2);
	check(frameRingReadShared(slot, 0)->width == kW / 2, "small UI request writes tick one");
	++gTestTick;
	Frame api(kW * kH * 4);
	check(service.readCopy(kDelayBus, kW, kH, api.data(), kW * 4) &&
		api == blackFrame() && frameRingReadShared(slot, 0)->width == kW,
		"API pass between UI ticks upgrades the write and still reads black before any frame is old enough");
	++gTestTick;
	videoBusPublishFrameDelay(kDelayBus, kShape, delayParams(slot, 2, 1));
	const auto next = service.frame(kDelayBus, kW, kH);
	check(next.ok && *next.pixels != blackFrame(), "the next audio tick sees the upgraded picture");
	frameRingReleaseSlot(slot);
	clearBuses();
}

// Two renderers of the same size, drawn one after the other with no service.
void testTwoPrivateRenderers() {
	std::printf("frame delay: two private renderers store once\n");
	clearBuses();
	const int slot = frameRingAllocateSlot();
	publishShapes(kShape);
	publishLoopMixer(kMixerBus, kShape, kDelayBus);
	publishLoopRotator(kRotBus, kMixerBus);
	VideoGraphRenderer a, b;
	bool same = true;
	for (int n = 1; n <= 5; ++n) {
		videoBusPublishFrameDelay(kDelayBus, kRotBus, delayParams(slot, n, 8));
		const Frame fa = a.renderBus(kMixerBus, kW, kH);
		const Frame fb = b.renderBus(kMixerBus, kW, kH);
		same = same && hashFrame(fa) == hashFrame(fb) && frameRingCount(slot) == n;
	}
	check(same, "two renderers see the same loop picture and the delay holds one picture per tick");
	frameRingReleaseSlot(slot);
	clearBuses();
}

// (e) A chain of two delays adds their lengths.
void testTwoDelaysInSeries() {
	std::printf("frame delay: two delays in a row add up\n");
	clearBuses();
	const int slotA = frameRingAllocateSlot();
	const int slotB = frameRingAllocateSlot();
	publishShapes(kShape);
	VideoGraphRenderer r;
	VideoGraphRenderer ref;
	std::vector<Frame> sourceAt(20);
	bool right = true;
	for (int n = 1; n <= 14; ++n) {
		publishLoopRotator(7, kShape, 0.004f * static_cast<float>(n));
		sourceAt[static_cast<size_t>(n)] = ref.renderBus(7, kW, kH);
		videoBusPublishFrameDelay(kDelayBus, 7, delayParams(slotA, n, 1));
		videoBusPublishFrameDelay(8, kDelayBus, delayParams(slotB, n, 2));
		const Frame out = r.renderBus(8, kW, kH);
		const Frame expected = n > 3 ? sourceAt[static_cast<size_t>(n - 3)] : blackFrame();
		right = right && hashFrame(out) == hashFrame(expected);
	}
	check(right, "a delay of 1 into a delay of 2 shows the source 3 ticks ago");
	frameRingReleaseSlot(slotA);
	frameRingReleaseSlot(slotB);
	clearBuses();
}

// (f) The root reaches only the delay; the source is drawn after it, from the pass.
void testDeferredRoot() {
	std::printf("frame delay: a source reached only through the delay is still drawn\n");
	clearBuses();
	const int slot = frameRingAllocateSlot();
	publishShapes(kShape);
	publishLoopMixer(kMixerBus, kShape, kDelayBus);
	publishLoopRotator(kRotBus, kMixerBus);
	ColorLabParams c;
	videoBusPublishColorLab(9, kDelayBus, c);  // the only thing a Display would read: the delay, through a Color Lab
	VideoGraphRenderer r;
	Reference ref;
	Frame previousSource = blackFrame();
	bool advances = true, matches = true;
	uint64_t last = 0;
	for (int n = 1; n <= 6; ++n) {
		videoBusPublishFrameDelay(kDelayBus, kRotBus, delayParams(slot, n, 1));
		const Frame shown = r.renderBus(9, kW, kH);
		advances = advances && !shown.empty() && !r.hasCycle() && frameRingCount(slot) == std::min(n, 2);
		if (n > 1) advances = advances && hashFrame(shown) != last;
		last = hashFrame(shown);
		FrameRingFrame stored;
		const Frame expected = ref.next(previousSource);
		matches = matches && frameRingRead(slot, 0, stored) && hashFrame(stored.rgba) == hashFrame(expected);
		previousSource = expected;
	}
	check(advances, "the loop advances on every tick although the root never reaches the source");
	check(matches, "and what it stores is what the loop should hold");

	// The root drawn in a service pass with the delay's own source as the other root: drawn once.
	RenderService svc;
	svc.setTickSource(testTickSource);
	gTestTick = 1000;
	videoBusPublishFrameDelay(kDelayBus, kRotBus, delayParams(slot, 7, 1));
	svc.frame(9, kW, kH);
	svc.frame(kRotBus, kW, kH);
	check(svc.busRenderCount(kRotBus, kW, kH) == 1 && svc.busRenderCount(kMixerBus, kW, kH) == 1, "the source and the mixer each draw once in the pass");
	frameRingReleaseSlot(slot);
	clearBuses();
}

// (g) Depth: the delay costs no level, and the limit still stands.
void testDepth() {
	std::printf("frame delay: the depth limit with a loop through a delay\n");
	clearBuses();
	const int slot = frameRingAllocateSlot();
	// Bus 1 shape; bus 20 mixer (A shape, B delay); buses 21.. a chain of Color Labs on the mixer; the Rotator on top
	// feeds the delay. Counted from the Rotator: the shape is `chain + 2` levels down.
	auto build = [&](int chain) {
		clearBuses();
		publishShapes(kShape);
		publishLoopMixer(20, kShape, kDelayBus);
		int source = 20;
		for (int i = 0; i < chain; ++i) {
			publishColor(21 + i, source);
			source = 21 + i;
		}
		publishLoopRotator(40, source);
		return 40;
	};
	int root = build(13);  // Rotator 0, 13 Color Labs, the mixer 14, the shape 15
	VideoGraphRenderer r;
	bool fine = true, advances = true;
	uint64_t last = 0;
	for (int n = 1; n <= 5; ++n) {
		videoBusPublishFrameDelay(kDelayBus, root, delayParams(slot, n, 1));
		const Frame shown = r.renderBus(root, kW, kH);
		fine = fine && !shown.empty() && !r.hasCycle();
		advances = advances && hashFrame(shown) != last;
		last = hashFrame(shown);
	}
	check(fine, "a loop through a delay inside a 15 level chain does not trip the depth limit");
	check(advances, "and it advances on every tick");
	root = build(15);  // the shape would be 17 levels down
	VideoGraphRenderer deep;
	videoBusPublishFrameDelay(kDelayBus, root, delayParams(slot, 9, 1));
	check(deep.renderBus(root, kW, kH).empty() && deep.hasCycle(), "17 levels is still too deep with a delay in the loop");
	frameRingReleaseSlot(slot);
	clearBuses();
}

// (h) A reset clears the stored pictures.
void testReset() {
	std::printf("frame delay: reset clears the stored pictures\n");
	clearBuses();
	const int slot = frameRingAllocateSlot();
	publishShapes(kShape);
	publishLoopMixer(kMixerBus, kShape, kDelayBus);
	publishLoopRotator(kRotBus, kMixerBus);
	VideoGraphRenderer r;
	for (int n = 1; n <= 5; ++n) {
		videoBusPublishFrameDelay(kDelayBus, kRotBus, delayParams(slot, n, 8));
		r.renderBus(kMixerBus, kW, kH);
	}
	check(frameRingCount(slot) == 5, "five pictures are stored before the reset");
	videoBusPublishFrameDelay(kDelayBus, kRotBus, delayParams(slot, 6, 1, 1));  // the reset count changed
	VideoGraphRenderer reader;
	check(hashFrame(reader.renderBus(kDelayBus, kW, kH)) == hashFrame(blackFrame()), "after a reset the delay shows black");
	check(frameRingCount(slot) == 1, "and holds only the picture stored since");
	frameRingReleaseSlot(slot);

	// The loop starts again from black: the first picture after a reset is the first picture of a fresh loop.
	const int slot2 = frameRingAllocateSlot();
	videoBusPublishFrameDelay(kDelayBus, kRotBus, delayParams(slot2, 1, 1));
	VideoGraphRenderer fresh;
	const Frame freshFirst = fresh.renderBus(kMixerBus, kW, kH);
	frameRingReleaseSlot(slot2);
	const int slot3 = frameRingAllocateSlot();
	for (int n = 1; n <= 3; ++n) {
		videoBusPublishFrameDelay(kDelayBus, kRotBus, delayParams(slot3, 20 + n, 1));
		r.renderBus(kMixerBus, kW, kH);
	}
	videoBusPublishFrameDelay(kDelayBus, kRotBus, delayParams(slot3, 30, 1, 7));
	VideoGraphRenderer afterReset;
	check(hashFrame(afterReset.renderBus(kMixerBus, kW, kH)) == hashFrame(freshFirst), "after a reset the loop's first picture is the first picture of a fresh loop");
	frameRingReleaseSlot(slot3);
	clearBuses();
}

// The ring's age lookup on its own.
void testRingAge() {
	std::printf("frame ring: newest picture at least so old\n");
	const int slot = frameRingAllocateSlot();
	frameRingSetCapacity(slot, 6);
	for (int n = 1; n <= 4; ++n) {
		Frame f(4 * 4, static_cast<unsigned char>(n));
		frameRingPush(slot, n * 2, f, 2, 2);  // counters 2, 4, 6, 8
	}
	FrameRingFrame out;
	check(frameRingReadAtLeastAge(slot, 8, 1, out) && out.frameCounter == 6, "age 1 at counter 8 gives the picture of 6");
	check(frameRingReadAtLeastAge(slot, 8, 0, out) && out.frameCounter == 8, "age 0 gives the newest");
	check(frameRingReadAtLeastAge(slot, 9, 3, out) && out.frameCounter == 6, "age 3 at counter 9 gives the picture of 6");
	check(!frameRingReadAtLeastAge(slot, 8, 7, out), "nothing is old enough");
	check(!frameRingReadAtLeastAge(slot, 1, 1, out), "a picture from the future is not used");
	frameRingReleaseSlot(slot);
}

void testOutOfOrderAndSparseHistory() {
	const int slot = frameRingAllocateSlot();
	frameRingSetCapacity(slot, 4);
	Frame picture(16, 20);
	for (int tick : {1, 3, 5, 7}) frameRingPush(slot, tick, picture, 2, 2);
	const auto at9 = frameRingReadDelayTick(slot, 0, 9, 3);
	check(at9 && at9->frameCounter == 5, "a 30 Hz reader sees tick 5 at tick 9 with FRAMES 3");
	frameRingPush(slot, 9, picture, 2, 2);
	for (int tick : {11, 13, 15}) {
		check(frameRingReadDelayTick(slot, 0, tick, 9) == at9,
			"growing the delay at 30 Hz holds the last served picture even if an older one qualifies");
		frameRingPush(slot, tick, picture, 2, 2);
	}
	const auto at17 = frameRingReadDelayTick(slot, 0, 17, 9);
	check(at17 && at17->frameCounter == 7, "the output advances when a newer picture reaches the requested age");
	check(frameRingPush(slot, 17, picture, 2, 2) && !frameRingPush(slot, 16, picture, 2, 2)
		&& !frameRingPush(slot, 17, picture, 2, 2) && frameRingReadShared(slot, 0)->frameCounter == 17,
		"late and duplicate commits cannot move the newest store backward");

	check(!frameRingReadDelayTick(slot, 1, 18, 9), "a reset clears the held picture");
	frameRingPushDelayBytes(slot, 1, 18, picture, 2, 2, false);
	frameRingPushDelayBytes(slot, 0, 19, picture, 2, 2, true);
	check(!frameRingReadDelayTick(slot, 0, 19, 1) && frameRingCount(slot) == 1
		&& !frameRingByteFallback(slot), "an old renderer cannot undo reset or commit a frame after it");

	frameRingClear(slot, 2);
	check(frameRingPush(slot, (1 << 30), picture, 2, 2) && frameRingPush(slot, 1, picture, 2, 2)
		&& !frameRingPush(slot, (1 << 30), picture, 2, 2), "a late pre-wrap write cannot displace the post-wrap frame");
	frameRingReleaseSlot(slot);
}

void testDelaySizePriority() {
	for (int format = 0; format < 3; ++format) {
		const auto store = [format](int slot, int w, int h, int value) {
			if (format == 2) {
				std::vector<float> data(w * h, -static_cast<float>(value));
				SignalView signal {{data.data(), nullptr, nullptr}, 1, true, data.size()};
				frameRingPushDelaySignal(slot, 0, 1, 1, signal, w, h);
			}
			else if (format == 1) {
				const std::vector<float> data(w * h * 4, value + 0.5f);
				frameRingDelayNeedsBytes(slot, 0, 1, 1, data, w, h);
			}
			else {
				const Frame data(w * h * 4, value);
				frameRingPushDelayBytes(slot, 0, 1, data, w, h, false);
			}
		};
		const int smallFirst = frameRingAllocateSlot();
		const int largeFirst = frameRingAllocateSlot();
		frameRingSetCapacity(smallFirst, 2);
		frameRingSetCapacity(largeFirst, 2);
		store(smallFirst, 4, 1, 10);
		const auto held = frameRingReadShared(smallFirst, 0);
		const float* borrowed = format == 1 ? held->rgbaF.data() : format == 2 ? held->signal.plane(0) : nullptr;
		const unsigned char* borrowedBytes = held->rgba.data();
		std::thread larger([&] { store(smallFirst, 2, 3, 20); });
		larger.join();
		store(largeFirst, 2, 3, 20);
		store(largeFirst, 4, 1, 10);
		auto a = frameRingReadShared(smallFirst, 0);
		auto b = frameRingReadShared(largeFirst, 0);
		check(a && b && a->width == 2 && a->height == 3 && a->rgba == b->rgba &&
			a->rgbaF == b->rgbaF && a->signal.v == b->signal.v &&
			frameRingCount(smallFirst) == 1 && frameRingCount(largeFirst) == 1,
			"byte, float and signed delay history keeps the largest area in either order at the same tick");
		check(held && a != held && held->width == 4 &&
			(borrowed ? *borrowed == (format == 1 ? 10.5f : -10.f) : *borrowedBytes == 10),
			"an owned view into the replaced frame stays valid after the other thread replaces it");
		store(largeFirst, 3, 2, 30);
		check(frameRingReadShared(largeFirst, 0) == b, "equal area retains the first writer even with different dimensions");
		check(!frameRingReadDelayTick(smallFirst, 0, 1, 0), "the delay reader cannot request an age of zero");
		check(frameRingReadDelayTick(smallFirst, 0, 2, 1) == a, "the next tick serves the winning picture");
		check(!frameRingReadDelayTick(smallFirst, 0, 1, 1),
			"an out-of-order delay read does not serve its own tick even if it was held by a later reader");
		frameRingReleaseSlot(smallFirst);
		frameRingReleaseSlot(largeFirst);
	}
}

void testCompetingRingCommits() {
	const int slot = frameRingAllocateSlot();
	frameRingSetCapacity(slot, 4);
	const Frame picture(1024 * 1024 * 4, 20);
	std::atomic<int> ready {0};
	std::atomic<bool> start {false};
	auto writer = [&](int tick, bool fallback) {
		ready.fetch_add(1);
		while (!start.load()) std::this_thread::yield();
		frameRingPushDelayBytes(slot, 0, tick, picture, 1024, 1024, fallback);
	};
	std::thread older(writer, 10, false);
	std::thread newer(writer, 12, true);
	while (ready.load() < 2) std::this_thread::yield();
	start.store(true);
	older.join();
	newer.join();
	const auto latest = frameRingReadShared(slot, 0);
	check(latest && latest->frameCounter == 12 && frameRingByteFallback(slot),
		"competing stores keep the newest tick and the warning from that store");
	frameRingReleaseSlot(slot);
}

void testReleasedRingHandle() {
	const int stale = frameRingAllocateSlot();
	Frame picture(16, 20);
	check(frameRingPush(stale, 1, picture, 2, 2), "original ring accepts a frame");
	auto held = frameRingReadShared(stale, 0);
	frameRingReleaseSlot(stale);

	const int replacement = frameRingAllocateSlot();
	check(replacement > 0 && replacement != stale, "replacement has a new handle");
	frameRingSetCapacity(replacement, 2);

	frameRingPush(replacement, 2, picture, 2, 2);
	frameRingPushDelayBytes(replacement, 0, 3, picture, 2, 2, true);

	frameRingSetCapacity(stale, 1);
	frameRingPushDelayBytes(stale, 0, 3, picture, 2, 2, false);
	frameRingClear(stale, 1);
	frameRingReleaseSlot(stale);
	std::vector<float> floats(16, 90.f);
	check(!frameRingPush(stale, 4, picture, 2, 2) &&
		!frameRingPushFloatSwap(stale, 4, picture, floats, 2, 2) &&
		!frameRingPushFloatOnly(stale, 4, floats, 2, 2) && floats.size() == 16,
		"a stale writer cannot store any frame or leave its float vector moved away");
	FrameRingFrame out;
	check(!frameRingIsStored(stale, 3) && frameRingCount(stale) == 0 &&
		!frameRingRead(stale, 0, out) && !frameRingReadAtLeastAge(stale, 4, 1, out) &&
		!frameRingReadDelayed(stale, 4, 1, out) && !frameRingByteFallback(stale),
		"a stale reader cannot see the replacement's frames or fallback state");
	check(frameRingIsStored(replacement, 3) && frameRingCount(replacement) == 2 &&
		frameRingReadDelayed(replacement, 4, 2, out) && out.frameCounter == 2 &&
		frameRingByteFallback(replacement), "stale operations leave the replacement ring and fallback intact");
	check(held && held->frameCounter == 1 && held->rgba == picture, "an already shared frame survives release");
	frameRingReleaseSlot(replacement);
}

void testSignedDelayAndFormatChanges() {
	VideoBusOwner delay, source, coord;
	int slot = frameRingAllocateSlot();
	const int external = videoExternalFrameAllocate();
	const unsigned char rgba[] = {32, 128, 255, 255};
	videoExternalFramePublish(external, rgba, 1, 1, 0.0);
	videoBusPublishCoordinate(coord.id(), {});
	VideoArithmeticParams pattern;
	pattern.aBus = coord.id();
	pattern.gain = 4.f;
	pattern.offset = -1.5f;
	videoBusPublishArithmetic(source.id(), pattern);
	using Status = VideoGraphRenderer::Status;
	VideoGraphRenderer r, larger;
	VideoFrame picture;
	SignalView view;
	auto draw = [&](int tick, int frames, int reset, int w, int h) {
		videoBusPublishFrameDelay(delay.id(), source.id(), {slot, tick, reset, frames});
		r.beginPass();
		return r.renderSignalInPass(delay.id(), SignalRead::Native, w, h, view) == Status::Ok;
	};
	check(draw(1, 1, 0, 2, 2) && view.fromSignal && view.channels == 1 && view.c[0][0] == 0.f,
		"a cold signal delay supplies mono zero");
	check(draw(2, 1, 0, 2, 2) && view.fromSignal && view.c[0][0] == -0.5f && view.c[0][1] == 1.5f,
		"the signed sample is returned unclipped after one tick");
	check(r.renderBusInPass(delay.id(), 2, 2, picture) == Status::Ok && picture[0] == 0 && picture[4] == 255 &&
		picture[3] == 255, "an ordinary read clips the same stored samples");
	larger.beginPass();
	check(larger.renderSignalInPass(delay.id(), SignalRead::Native, 3, 3, view) == Status::Ok && view.fromSignal &&
		view.c[0][0] == -0.5f && view.c[0][4] == 0.5f && view.c[0][8] == 1.5f &&
		frameRingReadShared(slot, 0)->width == 3 && frameRingCount(slot) == 2,
		"the larger read resamples the prior tick and upgrades the current signed store");

	pattern.offset = -3.5f;
	videoBusPublishArithmetic(source.id(), pattern);
	check(draw(3, 4, 0, 2, 2) && view.c[0][0] == -0.5f && view.c[0][1] == 1.5f,
		"lengthening the delay holds the last signed sample");
	check(draw(4, 1, 0, 2, 2) && view.c[0][0] == -2.5f && view.c[0][1] == -0.5f,
		"shortening the delay can advance into the new signed samples");
	check(draw(5, 1, 1, 2, 2) && view.fromSignal && view.c[0][0] == 0.f && frameRingCount(slot) == 1,
		"reset clears the signed hold and history");
	videoBusPublishExternalFrame(source.id(), external);
	check(draw(6, 1, 1, 2, 2) && view.fromSignal && view.c[0][0] == -2.5f,
		"changing sources leaves the last signed frame until its delayed replacement");
	check(draw(7, 1, 1, 2, 2) && !view.fromSignal && view.channels == 3 &&
		std::abs(view.c[0][0] - 32.f / 255.f) < 1e-6f && view.c[2][0] == 1.f,
		"the stored ordinary frame keeps its format after a signal");
	const auto held = frameRingReadShared(slot, 0);
	check(held && held->signal.channels == 0 && held->signal.v.empty() && held->rgba.size() == 16,
		"an ordinary frame has only its legacy byte storage");

	VideoBusOwner rgb;
	videoBusPublishExternalFrame(rgb.id(), external);
	pattern.aBus = rgb.id();
	pattern.offset = -1.f;
	pattern.gain = 3.f;
	videoBusPublishArithmetic(source.id(), pattern);
	check(draw(8, 1, 1, 2, 2) && !view.fromSignal, "the last ordinary picture is still readable after the input switches");
	check(draw(9, 1, 1, 2, 2) && view.fromSignal && view.channels == 3 &&
		view.c[0][0] < 0.f && view.c[1][0] > 0.5f && view.c[2][0] == 2.f,
		"the three new signed planes replace the ordinary frame at the expected tick");
	larger.beginPass();
	check(larger.renderSignalInPass(delay.id(), SignalRead::Native, 3, 3, view) == Status::Ok && view.channels == 3 &&
		view.c[0][4] < 0.f && view.c[1][4] > 0.5f && view.c[2][4] == 2.f,
		"resizing preserves three unequal signed planes independently");
	frameRingReleaseSlot(slot);

	slot = frameRingAllocateSlot();
	check(draw(1, 30, 0, 1100, 700) && frameRingFallback(slot) == FrameRingFallback::Signal,
		"an over-budget RGB signal stores the clipped replacement and records the signal fallback");
	const auto clipped = frameRingReadShared(slot, 0);
	check(clipped && clipped->signal.channels == 0 && clipped->rgbaF.empty() &&
		clipped->rgba[0] == 0 && clipped->rgba[2] == 255, "only clipped bytes are stored over budget");
	check(draw(31, 30, 0, 2, 2) && !view.fromSignal && view.c[0][0] == 0.f && view.c[2][0] == 1.f,
		"the clipped fallback reads as an ordinary picture from the delayed tick");
	frameRingReleaseSlot(slot);
	videoExternalFrameRelease(external);
}

void testSignedRingValidation() {
	const int slot = frameRingAllocateSlot();
	float plane[] = {-0.5f, 1.5f, -1e-21f, 1e-20f};
	SignalView view {{plane, nullptr, nullptr}, 1, true, 4};
	frameRingSetCapacity(slot, 2);
	frameRingPushDelaySignal(slot, 0, 1, 1, view, 2, 3);
	check(frameRingCount(slot) == 0, "reject a signed view whose plane length differs from the raster");
	view.channels = 3;
	frameRingPushDelaySignal(slot, 0, 1, 1, view, 2, 2);
	check(frameRingCount(slot) == 0, "reject a signed view with missing RGB planes");
	view.channels = 1;
	frameRingPushDelaySignal(slot, 0, 1, 1, view, 2, 2);
	plane[0] = 1.f;
	frameRingPushDelaySignal(slot, 0, 1, 1, view, 2, 2);
	const auto frame = frameRingReadShared(slot, 0);
	check(frame && frame->signal.v == std::vector<float>({-0.5f, 1.5f, 0.f, 1e-20f}),
		"the first signed writer wins and storage flushes only magnitudes below the threshold");
	check(frameRingSignalBytes(slot) == 16, "mono history costs four bytes per pixel");
	frameRingReleaseSlot(slot);
}

void testSignedDelayEdgeCases() {
	using Status = VideoGraphRenderer::Status;
	VideoBusOwner delay, source, coord;
	videoBusPublishCoordinate(coord.id(), {});
	VideoArithmeticParams pattern;
	pattern.aBus = coord.id();
	pattern.gain = 4.f;
	pattern.offset = -1.5f;
	videoBusPublishArithmetic(source.id(), pattern);

	// 1. renderBusInPass before renderSignalInPass on the same delay in one pass agree.
	{
		const int slot = frameRingAllocateSlot();
		VideoGraphRenderer r;
		VideoFrame picture;
		SignalView view;
		videoBusPublishFrameDelay(delay.id(), source.id(), {slot, 1, 0, 1});
		r.beginPass();
		check(r.renderBusInPass(delay.id(), 2, 2, picture) == Status::Ok, "seed tick 1 via renderBusInPass");
		for (bool precise : {false, true}) {
			r.setFullPrecision(precise);
			videoBusPublishFrameDelay(delay.id(), source.id(), {slot, 2, 0, 1});
			r.beginPass();
			check(r.renderBusInPass(delay.id(), 2, 2, picture, precise) == Status::Ok &&
				r.renderSignalInPass(delay.id(), SignalRead::Native, 2, 2, view) == Status::Ok &&
				view.fromSignal && view.channels == 1 && view.c[0][0] == -0.5f && view.c[0][1] == 1.5f &&
				picture[0] == 0 && picture[4] == 255 && picture[3] == 255 &&
				(!precise || (picture.precise[0] == 0.f && picture.precise[4] == 255.f)),
				"renderBusInPass before renderSignalInPass in one pass agree and keep signed values unclipped");
		}
		frameRingReleaseSlot(slot);
	}

	// 2. Resampling with 1x1, 1xN and Nx1 sources and destinations.
	{
		const std::vector<std::array<int, 4>> shapes = {
			{1, 1, 4, 3}, {4, 3, 1, 1},
			{1, 4, 3, 5}, {3, 5, 1, 4},
			{4, 1, 5, 3}, {5, 3, 4, 1},
			{1, 1, 1, 1}
		};
		for (int channels : {1, 3}) {
			for (const auto& dims : shapes) {
				const int sw = dims[0], sh = dims[1], dw = dims[2], dh = dims[3];
				const int slot = frameRingAllocateSlot();
				frameRingSetCapacity(slot, 2);
				const size_t srcPixels = static_cast<size_t>(sw) * sh;
				std::vector<float> planes[3];
				for (int c = 0; c < channels; ++c) {
					planes[c].resize(srcPixels);
					for (int y = 0; y < sh; ++y) {
						for (int x = 0; x < sw; ++x) {
							planes[c][static_cast<size_t>(y) * sw + x] = -0.5f + 0.5f * c + 0.25f * x + 0.125f * y;
						}
					}
				}
				SignalView in {{planes[0].data(), channels == 3 ? planes[1].data() : planes[0].data(),
					channels == 3 ? planes[2].data() : planes[0].data()}, channels, true, srcPixels};
				frameRingPushDelaySignal(slot, 0, 1, 1, in, sw, sh);
				videoBusPublishFrameDelay(delay.id(), source.id(), {slot, 2, 0, 1});
				VideoGraphRenderer r;
				r.beginPass();
				SignalView out;
				const auto st = r.renderSignalInPass(delay.id(), SignalRead::Native, dw, dh, out);
				bool ok = st == Status::Ok && out.fromSignal && out.channels == channels &&
					out.pixels == static_cast<size_t>(dw) * dh;
				for (int c = 0; ok && c < channels; ++c) {
					for (int y = 0; ok && y < dh; ++y) {
						const float sy = dh > 1 ? (static_cast<float>(y) / (dh - 1)) * (sh - 1) : 0.f;
						for (int x = 0; ok && x < dw; ++x) {
							const float sx = dw > 1 ? (static_cast<float>(x) / (dw - 1)) * (sw - 1) : 0.f;
							const float expected = -0.5f + 0.5f * c + 0.25f * sx + 0.125f * sy;
							const float actual = out.c[c][static_cast<size_t>(y) * dw + x];
							ok &= std::isfinite(actual) && std::abs(actual - expected) < 1e-5f;
						}
					}
				}
				check(ok, "signed resampling handles 1x1, 1xN and Nx1 sources and destinations accurately");
				frameRingReleaseSlot(slot);
			}
		}
	}

	// 3. Lowering FRAMES after an over-budget fallback clears the notice and resumes signed storage.
	{
		const int slot = frameRingAllocateSlot();
		const int ext = videoExternalFrameAllocate();
		const unsigned char rgba[] = {32, 128, 255, 255};
		videoExternalFramePublish(ext, rgba, 1, 1, 0.0);
		VideoBusOwner rgb;
		videoBusPublishExternalFrame(rgb.id(), ext);
		VideoArithmeticParams arith;
		arith.aBus = rgb.id();
		arith.gain = 3.f;
		arith.offset = -1.f;
		videoBusPublishArithmetic(source.id(), arith);
		VideoGraphRenderer r;
		SignalView view;
		videoBusPublishFrameDelay(delay.id(), source.id(), {slot, 1, 0, 30});
		r.beginPass();
		check(r.renderSignalInPass(delay.id(), SignalRead::Native, 1100, 700, view) == Status::Ok &&
			frameRingFallback(slot) == FrameRingFallback::Signal,
			"over-budget RGB signal triggers signal fallback");
		videoBusPublishFrameDelay(delay.id(), source.id(), {slot, 2, 0, 5});
		r.beginPass();
		check(r.renderSignalInPass(delay.id(), SignalRead::Native, 1100, 700, view) == Status::Ok &&
			frameRingFallback(slot) == FrameRingFallback::None,
			"lowering FRAMES clears the clipping fallback notice");
		const auto stored = frameRingReadShared(slot, 0);
		check(stored && stored->frameCounter == 2 && stored->signal.channels == 3 && stored->signal.plane(0)[0] < 0.f &&
			stored->signal.plane(2)[0] == 2.f,
			"lowering FRAMES resumes unclipped signed storage");
		frameRingReleaseSlot(slot);
		videoExternalFrameRelease(ext);
	}

	// 4. Mixed-format history near the 256 MiB budget with a separately held served frame.
	{
		// 2048 x 2800 x 3 x 4 = 68,812,800 bytes (65.625 MiB). 3 fit (196.875 MiB), 4 exceed 256 MiB (262.5 MiB).
		constexpr int bw = 2048, bh = 2800;
		const size_t pixels = static_cast<size_t>(bw) * bh;
		std::vector<float> p0(pixels, -0.5f), p1(pixels, 0.5f), p2(pixels, 1.5f);
		SignalView sig {{p0.data(), p1.data(), p2.data()}, 3, true, pixels};
		const Frame tinyByte(16, 128);
		const int slot = frameRingAllocateSlot();
		frameRingSetCapacity(slot, 3);  // frames = 2 -> capacity 3
		check(!frameRingPushDelaySignal(slot, 0, 1, 2, sig, bw, bh), "mixed budget: tick 1 signed frame fits");
		frameRingPushDelayBytes(slot, 0, 2, tinyByte, 2, 2, false);
		const auto served = frameRingReadDelayTick(slot, 0, 3, 2);
		check(served && served->frameCounter == 1 && served->signal.channels == 3,
			"mixed budget: tick 3 serves tick 1 as the held frame");
		check(!frameRingPushDelaySignal(slot, 0, 3, 2, sig, bw, bh), "mixed budget: tick 3 signed frame fits (2 signed)");
		// Tick 4 evicts tick 1 from the ring, leaving tick 1 separately held in slot.served alongside byte tick 2 and signed ticks 3, 4.
		check(!frameRingPushDelaySignal(slot, 0, 4, 2, sig, bw, bh),
			"mixed budget: tick 4 signed frame fits while tick 1 is separately held (3 signed + 1 byte = 196.875 MiB)");
		check(frameRingSignalBytes(slot) == 3u * pixels * 3u * sizeof(float),
			"mixed budget: retained signal bytes count ring entries plus separately held frame, excluding byte entry");
		// Tick 5 would displace byte tick 2, leaving 3 ring signed frames + 1 separately held signed frame = 262.5 MiB > 256 MiB.
		check(frameRingPushDelaySignal(slot, 0, 5, 2, sig, bw, bh),
			"mixed budget: tick 5 over budget because separately held frame plus 3 ring signed frames exceed 256 MiB");
		frameRingPushDelayClippedSignal(slot, 0, 5, tinyByte, 2, 2);
		check(frameRingFallback(slot) == FrameRingFallback::Signal, "mixed budget: clipped fallback recorded");
		// Reading tick 6 advances served to tick 4 (releasing tick 1) so the next signed frame fits again.
		const auto advanced = frameRingReadDelayTick(slot, 0, 6, 2);
		check(advanced && advanced->frameCounter == 4, "mixed budget: advancing served releases the separately held frame");
		check(!frameRingPushDelaySignal(slot, 0, 6, 2, sig, bw, bh) && frameRingFallback(slot) == FrameRingFallback::None,
			"mixed budget: releasing the separately held frame restores room for signed storage");
		frameRingReleaseSlot(slot);
	}
}

void testStaleReadFallsBackToOlderRingEntry() {
	std::printf("frame delay: stale read falls back to older ring entry without mutating served\n");
	const int slot = frameRingAllocateSlot();
	frameRingSetCapacity(slot, 2);
	for (int n = 1; n <= 2; ++n) {
		Frame f(16, static_cast<unsigned char>(n * 20));
		frameRingPushDelayBytes(slot, 0, n, f, 2, 2, false);
	}
	// Tick 3 starts (before tick 3's source is pushed, so the ring still holds ticks 1 and 2).
	// Reader A reads tick 3 with frames = 1 -> serves tick 2, latestRead = 3, served = tick 2.
	const auto rA = frameRingReadDelayTick(slot, 0, 3, 1);
	check(rA && rA->frameCounter == 2, "stale fallback: reader A at tick 3 gets tick 2");
	// Private renderer B is one tick behind (snapshot at tick 2, frames = 1).
	// slot.served is tick 2 (age 0 for tick 2), but tick 1 is still in the ring and old enough!
	const auto rB = frameRingReadDelayTick(slot, 0, 2, 1);
	check(rB && rB->frameCounter == 1,
		"stale fallback: stale reader at tick 2 gets older ring entry tick 1 instead of black");
	// Verify slot.served and slot.latestRead were not mutated: increasing delay to 2 at tick 3 must hold tick 2.
	const auto rHold = frameRingReadDelayTick(slot, 0, 3, 2);
	check(rHold && rHold->frameCounter == 2,
		"stale fallback: stale read leaves served and latestRead untouched");
	// Stale read at tick 1 when no entry older than tick 1 exists still returns null.
	const auto rNone = frameRingReadDelayTick(slot, 0, 1, 1);
	check(!rNone, "stale fallback: returns null only when no older entry exists in the ring");
	frameRingReleaseSlot(slot);
}

void testMixedFeedbackAndFrameDelayDrawOrder() {
	std::printf("frame delay: mixed Feedback + Frame Delay loop pins draw-order behaviour\n");
	clearBuses();
	constexpr int smallW = 160, smallH = 120;
	constexpr int largeW = 320, largeH = 240;
	const int delaySlot = frameRingAllocateSlot();
	const int fbSlot = frameRingAllocateSlot();
	publishShapes(kShape);
	// Loop: Shape + Delay -> BusMixer -> Feedback -> Rotator -> Delay.
	publishLoopMixer(kMixerBus, kShape, kDelayBus);
	FeedbackParams fb {};
	fb.zoom = 1.04f;
	fb.rotate = 0.02f;
	fb.gain = 0.7f;
	fb.key = 0.05f;
	fb.ringSlotId = fbSlot;
	fb.frameCounter = 1;
	videoBusPublishFeedback(25, kMixerBus, fb);
	publishLoopRotator(kRotBus, 25);

	auto runMode = [&](bool threadMode, bool largeFirst, int clearEpoch) {
		frameRingClear(delaySlot, clearEpoch);
		frameRingClear(fbSlot, clearEpoch);
		RenderService svc;
		svc.setHiddenRendering(false);
		svc.setThreadMode(threadMode);
		svc.setTickSource(testTickSource);
		int fbWidth = 0, delayWidth = 0;
		for (int n = 1; n <= 4; ++n) {
			gTestTick = 500 + clearEpoch * 20 + n;
			fb.frameCounter = n;
			fb.clearCounter = clearEpoch;
			videoBusPublishFeedback(25, kMixerBus, fb);
			videoBusPublishFrameDelay(kDelayBus, kRotBus, delayParams(delaySlot, n, 1, clearEpoch));
			const int ownerSmall = 1, ownerLarge = 2;
			if (threadMode) {
				svc.frame(&ownerSmall, kRotBus, smallW, smallH);
				svc.frame(&ownerLarge, kRotBus, largeW, largeH);
				svc.runTickForTest();
			}
			else if (largeFirst) {
				svc.frame(&ownerLarge, kRotBus, largeW, largeH);
				svc.frame(&ownerSmall, kRotBus, smallW, smallH);
			}
			else {
				svc.frame(&ownerSmall, kRotBus, smallW, smallH);
				svc.frame(&ownerLarge, kRotBus, largeW, largeH);
			}
			const auto fbEntry = frameRingReadShared(fbSlot, 0);
			const auto dEntry = frameRingReadShared(delaySlot, 0);
			fbWidth = fbEntry ? fbEntry->width : 0;
			delayWidth = dEntry ? dEntry->width : 0;
		}
		return std::pair<int, int>{fbWidth, delayWidth};
	};

	const auto uiSmallFirst = runMode(false, false, 1);
	const auto uiLargeFirst = runMode(false, true, 2);
	const auto threaded = runMode(true, false, 3);
	// Frame Delay keeps the largest area regardless of order; Feedback keeps its first writer.
	check(uiSmallFirst.second == largeW && uiLargeFirst.second == largeW && threaded.second == largeW,
		"mixed loop: Frame Delay holds largest-area picture in every draw order and mode");
	check(uiSmallFirst.first == smallW && uiLargeFirst.first == largeW && threaded.first == largeW,
		"mixed loop: Feedback keeps first writer (depends on UI draw order, largest-first in thread mode)");
	frameRingReleaseSlot(delaySlot);
	frameRingReleaseSlot(fbSlot);
	clearBuses();
}

void testSameTickBudgetUpgradeWithHeldFrame() {
	std::printf("frame delay: same-tick upgrade near float budget with held older frame in both orders\n");
	constexpr int smallW = 1024, smallH = 1200;  // 18.75 MiB float
	const std::vector<float> smallF(static_cast<size_t>(smallW) * smallH * 4u, 64.f);
	const Frame smallU(static_cast<size_t>(smallW) * smallH * 4u, 64);

	auto runCase = [&](int largeW, int largeH, bool tick2Large, bool smallFirst, bool expectFloatWin) {
		const std::vector<float> largeF(static_cast<size_t>(largeW) * largeH * 4u, 192.f);
		const Frame largeU(static_cast<size_t>(largeW) * largeH * 4u, 192);
		const int slot = frameRingAllocateSlot();
		frameRingSetCapacity(slot, 3);  // frames = 2 -> capacity 3
		check(!frameRingDelayNeedsBytes(slot, 0, 1, 2, largeF, largeW, largeH), "budget upgrade setup: tick 1 fits");
		if (tick2Large) {
			check(!frameRingDelayNeedsBytes(slot, 0, 2, 2, largeF, largeW, largeH), "budget upgrade setup: tick 2 fits");
		}
		else {
			frameRingPushDelayBytes(slot, 0, 2, Frame(16, 10), 2, 2, false);
		}
		const auto held = frameRingReadDelayTick(slot, 0, 3, 2);
		check(held && held->frameCounter == 1, "budget upgrade setup: tick 1 held in served");
		check(!frameRingDelayNeedsBytes(slot, 0, 3, 2, largeF, largeW, largeH), "budget upgrade setup: tick 3 fits");
		// Tick 4 evicts tick 1 from the ring (leaving tick 1 separately held in served) and competes small vs large.
		auto writeSmall = [&]() {
			if (frameRingDelayNeedsBytes(slot, 0, 4, 2, smallF, smallW, smallH)) {
				frameRingPushDelayBytes(slot, 0, 4, smallU, smallW, smallH, true);
			}
		};
		auto writeLarge = [&]() {
			if (frameRingDelayNeedsBytes(slot, 0, 4, 2, largeF, largeW, largeH)) {
				frameRingPushDelayBytes(slot, 0, 4, largeU, largeW, largeH, true);
			}
		};
		if (smallFirst) { writeSmall(); writeLarge(); }
		else { writeLarge(); writeSmall(); }
		const auto win = frameRingReadShared(slot, 0);
		const FrameRingFallback fb = frameRingFallback(slot);
		const bool isFloat = win && !win->rgbaF.empty() && win->rgba.empty();
		const bool isByte = win && !win->rgba.empty() && win->rgbaF.empty();
		check(win && win->frameCounter == 4 && win->width == largeW && win->height == largeH,
			"budget upgrade: larger writer wins tick 4 in both write orders");
		if (expectFloatWin) {
			check(isFloat && fb == FrameRingFallback::None,
				"budget upgrade (fits without displaced entry): large wins as float with no fallback");
		}
		else {
			check(isByte && fb == FrameRingFallback::Picture,
				"budget upgrade (over budget with held frame): large wins as byte fallback with Picture flag");
		}
		frameRingReleaseSlot(slot);
	};

	// Case A: 2048 x 2624 x 16 = 82 MiB (tick 2 is byte).
	//   3 * 82 = 246 MiB <= 256 MiB (fits when displaced small is excluded); 246 + 18.75 = 264.75 > 256.
	runCase(2048, 2624, false, true, true);
	runCase(2048, 2624, false, false, true);
	// Case B: 2048 x 2240 x 16 = 70 MiB (ticks 1, 2, 3 all large -> 3 * 70 = 210 MiB <= 256 MiB).
	//   On tick 4, held tick 1 + ring ticks 2 & 3 = 210 MiB: small (18.75 MiB) fits (228.75 <= 256),
	//   but large (70 MiB) exceeds budget (280 > 256) and falls back to bytes, replacing small.
	runCase(2048, 2240, true, true, false);
	runCase(2048, 2240, true, false, false);
}

void testThreeSizesAllWriteOrders() {
	std::printf("frame delay: three distinct sizes in all six write orders\n");
	struct Size { int w, h; unsigned char tag; };
	const std::array<Size, 3> sizes = {{{160, 120, 40}, {320, 240, 120}, {480, 360, 200}}};
	std::array<int, 3> order = {0, 1, 2};
	bool allOk = true;
	int perm = 0;
	do {
		const int slot = frameRingAllocateSlot();
		frameRingSetCapacity(slot, 4);
		const int tick = 10 + perm;
		for (int idx : order) {
			const Size& s = sizes[static_cast<size_t>(idx)];
			Frame f(static_cast<size_t>(s.w) * s.h * 4u, s.tag);
			frameRingPushDelayBytes(slot, 0, tick, f, s.w, s.h, false);
		}
		const auto win = frameRingReadShared(slot, 0);
		allOk &= win && win->frameCounter == tick && win->width == 480 && win->height == 360 && win->rgba[0] == 200;
		frameRingReleaseSlot(slot);
		++perm;
	} while (std::next_permutation(order.begin(), order.end()));
	check(perm == 6 && allOk, "three distinct sizes leave the largest picture in all 6 write orders");
}

void testConcurrentReplacementRace() {
	std::printf("frame delay: concurrent readers racing a replacement writer\n");
	const int slot = frameRingAllocateSlot();
	frameRingSetCapacity(slot, 4);
	std::atomic<bool> done {false};
	std::atomic<int> latestTick {1};
	std::atomic<int> badReads {0};
	std::thread writer([&]() {
		for (int tick = 1; tick <= 200; ++tick) {
			const unsigned char vSmall = static_cast<unsigned char>((tick * 3) & 255);
			const unsigned char vLarge = static_cast<unsigned char>((tick * 7 + 1) & 255);
			Frame smallU(16 * 12 * 4, vSmall);
			Frame largeU(64 * 48 * 4, vLarge);
			frameRingPushDelayBytes(slot, 0, tick, smallU, 16, 12, false);
			if (tick % 2 == 0) {
				std::vector<float> largeF(64 * 48 * 4, static_cast<float>(vLarge));
				if (frameRingDelayNeedsBytes(slot, 0, tick, 2, largeF, 64, 48)) {
					frameRingPushDelayBytes(slot, 0, tick, largeU, 64, 48, true);
				}
			}
			else {
				frameRingPushDelayBytes(slot, 0, tick, largeU, 64, 48, false);
			}
			latestTick.store(tick, std::memory_order_release);
		}
		done.store(true, std::memory_order_release);
	});
	std::vector<std::thread> readers;
	for (int r = 0; r < 2; ++r) {
		readers.emplace_back([&, r]() {
			while (!done.load(std::memory_order_acquire)) {
				const int t = std::max(1, latestTick.load(std::memory_order_acquire) - r);
				const auto f = frameRingReadDelayTick(slot, 0, t, 2);
				if (f) {
					const bool validDim = (f->width == 16 && f->height == 12) || (f->width == 64 && f->height == 48);
					const size_t expected = static_cast<size_t>(f->width) * f->height * 4u;
					const bool validBuf = (!f->rgba.empty() && f->rgba.size() == expected) ||
						(!f->rgbaF.empty() && f->rgbaF.size() == expected);
					if (!validDim || !validBuf) badReads.fetch_add(1, std::memory_order_relaxed);
				}
			}
		});
	}
	writer.join();
	for (auto& th : readers) th.join();
	check(badReads.load() == 0, "concurrent readers racing same-tick replacement see valid frames with no races");
	frameRingReleaseSlot(slot);
}

}  // namespace

int main(int argc, char** argv) {
	if (argc > 1 && std::strcmp(argv[1], "thread") == 0) {
		testConcurrentReplacementRace();
		std::printf("%d checks, %d failures\n", checks, failures);
		return failures == 0 ? 0 : 1;
	}
	testPinnedDirectLoop();
	testPinnedDepth();
	testLongerDelayHolds();
	testRingAge();
	testReleasedRingHandle();
	testOutOfOrderAndSparseHistory();
	testCompetingRingCommits();
	testDelaySizePriority();
	testLoopThroughDelay();
	testLoopWithoutDelayIsStillACycle();
	testDelayLength();
	testDelayCounters();
	testOneStorePerTick();
	testApiBetweenUITicks();
	testTwoPrivateRenderers();
	testTwoDelaysInSeries();
	testDeferredRoot();
	testDepth();
	testReset();
	testSignedDelayAndFormatChanges();
	testSignedRingValidation();
	testSignedDelayEdgeCases();
	testStaleReadFallsBackToOlderRingEntry();
	testMixedFeedbackAndFrameDelayDrawOrder();
	testSameTickBudgetUpgradeWithHeldFrame();
	testThreeSizesAllWriteOrders();
	testConcurrentReplacementRace();
	std::printf("%d checks, %d failures\n", checks, failures);
	return failures == 0 ? 0 : 1;
}
