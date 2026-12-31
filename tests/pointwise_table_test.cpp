// Bus Mixer and Wave Shaper look large byte pictures up in a table (src/video_graph_renderer.cpp,
// renderBusMixerFrame and renderWaveShaperFrame). The table must give the very bytes the pixel loop gives.
// Offline, no Rack SDK.
//
// A small picture is still drawn by the pixel loop, so small pictures give the reference: for the Bus Mixer the
// output byte for every pair of input bytes, for the Wave Shaper the output byte for every input byte. A picture
// large enough to use the table is then checked against that reference, byte by byte, for every blend mode and a
// set of mixes, and for a set of Wave Shaper settings. Every one of the 65536 pairs (256 values) is in the pictures.
//
// The Keyer has no table, but it shares a large picture out over the render pool a span at a time
// (renderKeyerFrame, renderKeyerSpan). A picture small enough is still one span, so strips of the same picture give
// the reference there too, in bytes and in full precision, with and without MOD IN.

#include "video_bus.hpp"
#include "video_external_frame.hpp"
#include "video_frame.hpp"
#include "video_graph_renderer.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <vector>

namespace {

using Bytes = std::vector<unsigned char>;

int failures = 0;
int checks = 0;

void check(bool ok, const char* what) {
	++checks;
	if (!ok) {
		++failures;
		std::printf("  FAIL: %s\n", what);
	}
}

constexpr int kBusA = 10;
constexpr int kBusB = 11;
constexpr int kBusOut = 12;

// One external picture on a bus, replaced by publish().
struct Source {
	int id = 0;
	int bus = 0;
	explicit Source(int busId) : id(videoExternalFrameAllocate()), bus(busId) {}
	~Source() {
		videoBusClear(bus);
		videoExternalFrameRelease(id);
	}
	void publish(const Bytes& rgba, int w, int h) {
		videoExternalFramePublish(id, rgba.data(), w, h, 0.0);
		videoBusPublishExternalFrame(bus, id);
	}
};

Bytes render(VideoGraphRenderer& r, int bus, int w, int h) {
	const VideoGraphRenderer::Frame& f = r.renderBus(bus, w, h);
	return Bytes(f.begin(), f.end());
}

Bytes picture(int w, int h) {
	Bytes p(static_cast<size_t>(w) * static_cast<size_t>(h) * 4u, 255);
	return p;
}

// ---- Bus Mixer ----

constexpr int kStripH = 16;  // 256 x 16 = 4096 pixels: far below the table's size, so the pixel loop draws it

void testBusMixerIdentities() {
	std::printf("Bus Mixer neutral channels and endpoints\n");
	Source a(kBusA);
	Source b(kBusB);
	Source matte(13);
	VideoGraphRenderer renderer;
	// One size uses the pixel loop and the other uses the LUT when no matte is present.
	for (const int height : {1, 256}) {
		const int width = 256;
		Bytes ramp = picture(width, height);
		Bytes black = picture(width, height);
		const Bytes white = picture(width, height);
		for (size_t i = 0; i < ramp.size(); i += 4u) {
			const auto value = static_cast<unsigned char>((i / 4u) % 256u);
			ramp[i] = value;
			ramp[i + 1] = 255 - value;
			ramp[i + 2] = value / 2;
			black[i] = black[i + 1] = black[i + 2] = 0;
		}

		a.publish(ramp, width, height);
		const auto exact = [&](const BusMixerParams& p, const Bytes& expected) {
			videoBusPublishBusMixer(kBusOut, kBusA, p);
			return render(renderer, kBusOut, width, height) == expected;
		};

		BusMixerParams p;
		p.busB = kBusB;
		for (int mode = 0; mode <= 6; ++mode) {
			p.mode = mode;
			p.mix = 0.f;
			b.publish(white, width, height);
			check(exact(p, ramp), "zero mix returns A exactly in every mode");
			p.mix = 0.38f;
			if (mode == 0 || mode == 6) b.publish(ramp, width, height);
			else if (mode != 2) b.publish(black, width, height);
			check(exact(p, ramp), "a neutral blend preserves every input channel at partial mix");
		}

		p.mix = 1.f;
		b.publish(ramp, width, height);
		for (int mode = 0; mode <= 6; ++mode) {
			p.mode = mode;
			a.publish(mode == 2 ? white : black, width, height);
			check(exact(p, ramp), "a neutral A preserves B at full mix");
		}

		// Use matte luma as the factor, including exact black and white endpoints and inversion.
		p.mode = 6;
		p.mix = 0.25f;
		p.matteBus = matte.bus;
		a.publish(white, width, height);
		matte.publish(black, width, height);
		check(exact(p, white), "Matte mode with a black matte ignores MIX and selects A");
		p.invertMatte = true;
		check(exact(p, ramp), "inverted black matte selects B exactly");
		matte.publish(white, width, height);
		check(exact(p, white), "inverted white matte selects A exactly");
		p.invertMatte = false;
		check(exact(p, ramp), "white matte selects B with matte amount at zero in Matte mode");

		p.mode = 0;
		p.matteAmount = 0.f;
		videoBusPublishBusMixer(kBusOut, kBusA, p);
		const auto withoutMatte = render(renderer, kBusOut, width, height);
		p.mode = 6;
		p.matteBus = 0;
		check(exact(p, withoutMatte), "Matte mode without matte matches Mix mode at the same MIX setting");
		p.mode = 0;
		p.matteBus = matte.bus;
		p.matteAmount = 1.f;
		check(exact(p, ramp), "full matte amount overrides MIX in Mix mode");
		p.matteAmount = 0.5f;
		p.mix = 0.f;
		videoBusPublishBusMixer(kBusOut, kBusA, p);
		const auto partialMatte = render(renderer, kBusOut, width, height);
		p.matteBus = 0;
		p.mix = 0.5f;
		check(exact(p, partialMatte), "half matte amount interpolates between MIX and matte luma");

		p.mode = 3;
		p.mix = 1.f;
		b.publish(black, width, height);
		a.publish(ramp, width, height);
		int bus = kBusA;
		constexpr int firstStage = 20;
		constexpr int stages = 16;
		for (int stage = firstStage; stage < firstStage + stages; ++stage) {
			videoBusPublishBusMixer(stage, bus, p);
			bus = stage;
		}
		check(render(renderer, bus, width, height) == ramp, "16 Screen stages with black preserve every byte");
		renderer.setFullPrecision(true);
		VideoGraphRenderer::Frame out;
		renderer.beginPass();
		const auto result = renderer.renderBusInPass(bus, width, height, out, true);
		check(result == VideoGraphRenderer::Status::Ok && out == ramp
			&& std::equal(out.precise.begin(), out.precise.end(), ramp.begin(), ramp.end()),
			"16 Screen stages with black preserve every channel in full precision");
		renderer.setFullPrecision(false);
		for (int stage = firstStage; stage < firstStage + stages; ++stage) videoBusClear(stage);
	}
	videoBusClear(kBusOut);
}

void testBusMixer() {
	std::printf("Bus Mixer table against the pixel loop\n");
	Source a(kBusA);
	Source b(kBusB);
	VideoGraphRenderer small;
	VideoGraphRenderer large;

	// The large pictures, 256 x 256. Every channel holds every pair once: red (y, x), green (x, y), blue (255 - y, x).
	Bytes largeA = picture(256, 256);
	Bytes largeB = picture(256, 256);
	for (int y = 0; y < 256; ++y) {
		for (int x = 0; x < 256; ++x) {
			const size_t i = (static_cast<size_t>(y) * 256u + static_cast<size_t>(x)) * 4u;
			largeA[i + 0] = static_cast<unsigned char>(y);
			largeB[i + 0] = static_cast<unsigned char>(x);
			largeA[i + 1] = static_cast<unsigned char>(x);
			largeB[i + 1] = static_cast<unsigned char>(y);
			largeA[i + 2] = static_cast<unsigned char>(255 - y);
			largeB[i + 2] = static_cast<unsigned char>(x);
		}
	}

	// An external picture drawn at its own size arrives as it is; the rest of the test leans on that.
	a.publish(largeA, 256, 256);
	check(render(large, kBusA, 256, 256) == largeA, "an external picture at its own size is not resampled");

	const float mixes[] = {0.f, 0.25f, 0.38f, 0.5f, 0.82f, 1.f};
	int combos = 0;
	size_t wrong = 0;
	size_t channelsDisagree = 0;
	size_t alphaWrong = 0;
	// Twice over: the second time round every table is rebuilt after a different one was in place.
	for (int round = 0; round < 2; ++round) {
		for (int mode = 0; mode <= 6; ++mode) {
			for (float mix : mixes) {
				BusMixerParams p;
				p.busB = kBusB;
				p.matteBus = 0;
				p.mode = mode;
				p.mix = mix;
				videoBusPublishBusMixer(kBusOut, kBusA, p);

				// Reference: 16 strips of 256 x 16, grey pictures, A = the row's value, B = the column.
				std::vector<unsigned char> ref(65536u);
				for (int s = 0; s < 256 / kStripH; ++s) {
					Bytes stripA = picture(256, kStripH);
					Bytes stripB = picture(256, kStripH);
					for (int r = 0; r < kStripH; ++r) {
						for (int x = 0; x < 256; ++x) {
							const size_t i = (static_cast<size_t>(r) * 256u + static_cast<size_t>(x)) * 4u;
							for (size_t c = 0; c < 3u; ++c) {
								stripA[i + c] = static_cast<unsigned char>(s * kStripH + r);
								stripB[i + c] = static_cast<unsigned char>(x);
							}
						}
					}
					a.publish(stripA, 256, kStripH);
					b.publish(stripB, 256, kStripH);
					const Bytes out = render(small, kBusOut, 256, kStripH);
					if (out.size() != stripA.size()) {
						check(false, "a Bus Mixer strip rendered");
						return;
					}
					for (int r = 0; r < kStripH; ++r) {
						for (int x = 0; x < 256; ++x) {
							const size_t i = (static_cast<size_t>(r) * 256u + static_cast<size_t>(x)) * 4u;
							ref[static_cast<size_t>(s * kStripH + r) * 256u + static_cast<size_t>(x)] = out[i];
							if (out[i + 1] != out[i] || out[i + 2] != out[i]) ++channelsDisagree;
							if (out[i + 3] != 255) ++alphaWrong;
						}
					}
				}

				a.publish(largeA, 256, 256);
				b.publish(largeB, 256, 256);
				const Bytes out = render(large, kBusOut, 256, 256);
				if (out.size() != largeA.size()) {
					check(false, "the large Bus Mixer picture rendered");
					return;
				}
				for (size_t i = 0; i < out.size(); i += 4u) {
					for (size_t c = 0; c < 3u; ++c) {
						if (out[i + c] != ref[static_cast<size_t>(largeA[i + c]) * 256u + largeB[i + c]]) ++wrong;
					}
					if (out[i + 3] != 255) ++alphaWrong;
				}
				++combos;
			}
		}
	}
	std::printf("  %d mode and mix settings, 65536 pairs each in three channels: %zu bytes differ\n", combos, wrong);
	check(wrong == 0, "the Bus Mixer table gives the pixel loop's bytes for every pair, mode and mix");
	check(channelsDisagree == 0, "the Bus Mixer gives a grey pair the same byte in all three channels");
	check(alphaWrong == 0, "Bus Mixer alpha is 255");
	videoBusClear(kBusOut);
}

// ---- Wave Shaper ----

void testWaveShaper() {
	std::printf("Wave Shaper table against the pixel loop\n");
	Source a(kBusA);
	VideoGraphRenderer small;
	VideoGraphRenderer large;

	// Small: 16 x 16 = 256 pixels, each channel a different ordering of all 256 values.
	Bytes smallIn = picture(16, 16);
	for (size_t px = 0; px < 256u; ++px) {
		smallIn[px * 4u + 0] = static_cast<unsigned char>(px);
		smallIn[px * 4u + 1] = static_cast<unsigned char>(255u - px);
		smallIn[px * 4u + 2] = static_cast<unsigned char>((px * 7u + 3u) & 255u);
	}
	// Large: 64 x 64 = 4096 pixels, above the table's size.
	Bytes largeIn = picture(64, 64);
	for (size_t px = 0; px < 4096u; ++px) {
		largeIn[px * 4u + 0] = static_cast<unsigned char>(px & 255u);
		largeIn[px * 4u + 1] = static_cast<unsigned char>((px * 5u + 1u) & 255u);
		largeIn[px * 4u + 2] = static_cast<unsigned char>(255u - (px & 255u));
	}

	struct Setting {
		float drive, bias, fold, quantize, mirror, contrast, mix;
	};
	const Setting settings[] = {
		{1.f, 0.f, 0.f, 0.f, 0.f, 1.f, 1.f},            // the module's defaults
		{2.6f, -0.08f, 0.83f, 0.1f, 0.f, 1.1f, 0.85f},  // the Sounding Line patch
		{4.f, 1.f, 1.f, 0.f, 0.f, 2.f, 1.f},
		{0.f, -1.f, 0.f, 0.f, 0.f, 0.f, 1.f},
		{1.7f, 0.3f, 0.4f, 0.5f, 0.6f, 1.3f, 0.3f},
		{1.f, 0.f, 0.f, 1.f, 0.f, 1.f, 1.f},
		{3.3f, -0.6f, 0.f, 0.f, 1.f, 0.7f, 0.5f},
		{1.f, 0.f, 0.f, 0.f, 0.f, 1.f, 0.f},
		{2.2f, 0.45f, 0.65f, 0.02f, 0.15f, 1.9f, 0.999f},
	};
	size_t wrong = 0;
	size_t channelsDisagree = 0;
	size_t alphaWrong = 0;
	int count = 0;
	for (const Setting& s : settings) {
		WaveShaperParams p;
		p.drive = s.drive;
		p.bias = s.bias;
		p.fold = s.fold;
		p.quantize = s.quantize;
		p.mirror = s.mirror;
		p.contrast = s.contrast;
		p.mode = 0;
		p.mix = s.mix;
		videoBusPublishWaveShaper(kBusOut, kBusA, p);

		a.publish(smallIn, 16, 16);
		const Bytes refOut = render(small, kBusOut, 16, 16);
		if (refOut.size() != smallIn.size()) {
			check(false, "the small Wave Shaper picture rendered");
			return;
		}
		unsigned char ref[256];
		for (size_t px = 0; px < 256u; ++px) {
			ref[smallIn[px * 4u]] = refOut[px * 4u];
		}
		for (size_t px = 0; px < 256u; ++px) {
			if (refOut[px * 4u + 1] != ref[smallIn[px * 4u + 1]] || refOut[px * 4u + 2] != ref[smallIn[px * 4u + 2]]) ++channelsDisagree;
			if (refOut[px * 4u + 3] != 255) ++alphaWrong;
		}

		a.publish(largeIn, 64, 64);
		const Bytes out = render(large, kBusOut, 64, 64);
		if (out.size() != largeIn.size()) {
			check(false, "the large Wave Shaper picture rendered");
			return;
		}
		for (size_t i = 0; i < out.size(); i += 4u) {
			for (size_t c = 0; c < 3u; ++c) {
				if (out[i + c] != ref[largeIn[i + c]]) ++wrong;
			}
			if (out[i + 3] != 255) ++alphaWrong;
		}
		++count;
	}
	std::printf("  %d settings, 256 values each in three channels: %zu bytes differ\n", count, wrong);
	check(wrong == 0, "the Wave Shaper table gives the pixel loop's bytes for every value and setting");
	check(channelsDisagree == 0, "the Wave Shaper in RGB mode shapes each channel by its own byte alone");
	check(alphaWrong == 0, "Wave Shaper alpha is 255");
	videoBusClear(kBusOut);
}

void testWaveShaperFloatTable() {
	Source source(kBusA);
	VideoGraphRenderer renderer;
	renderer.setFullPrecision(true);
	WaveShaperParams params;
	params.drive = 2.6f;
	params.fold = 0.83f;
	params.mix = 0.85f;
	videoBusPublishWaveShaper(kBusOut, kBusA, params);

	// Every row has the same RGB ramp. One row uses the pixel loop. Sixteen rows use the table.
	auto draw = [&](int height, VideoFrame& out) {
		Bytes input = picture(256, height);
		for (size_t i = 0; i < input.size(); i += 4) {
			const unsigned char level = static_cast<unsigned char>(i / 4);
			input[i] = level;
			input[i + 1] = 255 - level;
			input[i + 2] = static_cast<unsigned char>(7 * level);
		}
		source.publish(input, 256, height);
		renderer.beginPass();
		return renderer.renderBusInPass(kBusOut, 256, height, out, true) == VideoGraphRenderer::Status::Ok
			&& out.precise.size() == input.size();
	};
	VideoFrame oneRow, manyRows;
	const bool drawn = draw(1, oneRow) && draw(16, manyRows);
	check(drawn, "both Wave Shaper renders provide their full-precision plane");
	if (drawn) {
		check(std::any_of(oneRow.precise.begin(), oneRow.precise.end(), [](float v) { return v != std::floor(v); }),
			"the reference includes fractional channel values");
		bool matches = true;
		for (size_t i = 0; i < manyRows.precise.size(); ++i) {
			if (manyRows.precise[i] != oneRow.precise[i % oneRow.precise.size()]) matches = false;
		}
		check(matches, "the RGB table preserves every float produced by the small pixel loop");
	}
	videoBusClear(kBusOut);
}

void testWaveShaperIdentities() {
	Source source(kBusA);
	constexpr int width = 256;
	constexpr int chainLength = 16;
	constexpr int firstBus = 20;
	for (int height : {1, 16}) {
		Bytes input = picture(width, height);
		for (size_t i = 0; i < input.size(); i += 4) {
			const auto level = static_cast<unsigned char>(i / 4);
			input[i] = level;
			input[i + 1] = 255 - level;
			input[i + 2] = static_cast<unsigned char>(97 * level);
			input[i + 3] = 22;
		}
		source.publish(input, width, height);
		for (size_t i = 3; i < input.size(); i += 4) input[i] = 255;

		for (bool precision : {false, true}) {
			VideoGraphRenderer renderer;
			renderer.setFullPrecision(precision);
			auto draw = [&](int bus, VideoFrame& output) {
				renderer.beginPass();
				return renderer.renderBusInPass(bus, width, height, output, true) == VideoGraphRenderer::Status::Ok;
			};
			for (float mix : {0.f, 0.45f, 1.f}) {
				WaveShaperParams p;
				p.mix = mix;
				if (mix == 0.f) {
					p.mode = 1;
					p.drive = 2.3f;
					p.fold = 0.8f;
				}
				for (int i = 0; i < chainLength; ++i) {
					videoBusPublishWaveShaper(firstBus + i, i == 0 ? kBusA : firstBus + i - 1, p);
				}
				VideoFrame output;
				const bool drawn = draw(firstBus + chainLength - 1, output);
				const bool matches = precision
					? output.precise.size() == input.size() && std::equal(input.begin(), input.end(), output.precise.begin())
					: output.size() == input.size() && std::equal(input.begin(), input.end(), output.begin());
				check(drawn && matches, "dry and neutral RGB chains exactly preserve RGB and write opaque alpha");
			}
			WaveShaperParams luma;
			luma.mode = 1;
			videoBusPublishWaveShaper(firstBus, kBusA, luma);
			videoBusPublishWaveShaper(firstBus + 1, firstBus, WaveShaperParams {});
			VideoFrame grey, neutral;
			bool stable = draw(firstBus, grey) && draw(firstBus + 1, neutral) && grey.size() == input.size()
				&& neutral.size() == input.size()
				&& (!precision || (grey.precise.size() == input.size() && neutral.precise.size() == input.size()));
			for (size_t i = 0; stable && i < input.size(); i += 4) {
				if (precision) {
					stable = grey.precise[i] == grey.precise[i + 1] && grey.precise[i] == grey.precise[i + 2]
						&& grey.precise[i + 3] == 255.f;
				}
				else {
					stable = grey[i] == grey[i + 1] && grey[i] == grey[i + 2] && grey[i + 3] == 255;
				}
			}
			check(stable && (precision ? grey.precise == neutral.precise
				: std::equal(grey.begin(), grey.end(), neutral.begin())),
				"full Luma yields opaque greyscale and RGB identity preserves it, including fractional levels");
		}
	}
	for (int i = 0; i < chainLength; ++i) videoBusClear(firstBus + i);
}

// ---- Keyer ----

// 256 x 200 is 51200 pixels: seven spans of 8192 pixels, the last one short. A strip of 256 x 50 is 12800 pixels,
// which the pool leaves as one span, so it is drawn by one call of the loop from its first pixel to its last.
constexpr int kKeyerW = 256;
constexpr int kKeyerH = 200;
constexpr int kKeyerStripH = 50;

void testKeyerSpans() {
	std::printf("Keyer shared out in spans against one span\n");
	Source a(kBusA);
	Source m(kBusB);

	// Every pixel differs from its neighbours, in the picture and in the MOD IN picture.
	Bytes in = picture(kKeyerW, kKeyerH);
	Bytes mod = picture(kKeyerW, kKeyerH);
	unsigned int seed = 12345u;
	auto next = [&seed] {
		seed = seed * 1664525u + 1013904223u;
		return static_cast<unsigned char>(seed >> 24);
	};
	for (size_t i = 0; i < in.size(); i += 4u) {
		in[i + 0] = next();
		in[i + 1] = next();
		in[i + 2] = next();
		mod[i + 0] = next();
		mod[i + 1] = mod[i + 0];
		mod[i + 2] = next();
	}
	const size_t stripBytes = static_cast<size_t>(kKeyerW) * static_cast<size_t>(kKeyerStripH) * 4u;

	struct Setting { float threshold, softness, gain; int mode; bool invert; float hue, mix, modAmount; };
	const Setting settings[] = {
		{0.5f, 0.12f, 1.f, 0, false, 0.33f, 1.f, 0.f},
		{0.164f, 0.184f, 1.f, 0, false, 0.33f, 1.f, 0.113f},
		{0.835f, 0.063f, 1.f, 0, false, 0.33f, 1.f, 0.04f},
		{0.4f, 0.3f, 1.7f, 1, false, 0.71f, 0.6f, -0.5f},
		{0.6f, 0.02f, 0.8f, 2, true, 0.1f, 0.85f, 1.f},
		{0.3f, 1.f, 2.f, 2, false, 0.5f, 0.37f, 0.f},
		{0.7f, 0.001f, 1.f, 1, true, 0.9f, 1.f, 0.25f},
	};

	// Draws the Keyer's picture of `rows` rows starting at row `top`, as bytes or as full-precision floats.
	auto draw = [&](bool precise, int top, int rows, std::vector<float>& out) {
		const size_t first = static_cast<size_t>(top) * static_cast<size_t>(kKeyerW) * 4u;
		const size_t count = static_cast<size_t>(rows) * static_cast<size_t>(kKeyerW) * 4u;
		a.publish(Bytes(in.begin() + static_cast<std::ptrdiff_t>(first), in.begin() + static_cast<std::ptrdiff_t>(first + count)), kKeyerW, rows);
		m.publish(Bytes(mod.begin() + static_cast<std::ptrdiff_t>(first), mod.begin() + static_cast<std::ptrdiff_t>(first + count)), kKeyerW, rows);
		VideoGraphRenderer renderer;
		renderer.setFullPrecision(precise);
		renderer.beginPass();
		VideoFrame frame;
		if (renderer.renderBusInPass(kBusOut, kKeyerW, rows, frame, precise) != VideoGraphRenderer::Status::Ok) return false;
		if (precise) {
			if (frame.precise.size() != count) return false;
			out.insert(out.end(), frame.precise.begin(), frame.precise.end());
		}
		else {
			if (frame.size() != count) return false;
			out.insert(out.end(), frame.begin(), frame.end());
		}
		return true;
	};

	int count = 0;
	size_t wrong = 0;
	bool drawn = true;
	bool fractional = false;
	for (const Setting& s : settings) {
		KeyerParams p;
		p.threshold = s.threshold;
		p.softness = s.softness;
		p.gain = s.gain;
		p.mode = s.mode;
		p.invert = s.invert;
		p.hue = s.hue;
		p.mix = s.mix;
		p.modBusId = s.modAmount != 0.f ? kBusB : 0;
		p.modAmount = s.modAmount;
		videoBusPublishKeyer(kBusOut, kBusA, p);
		for (int precise = 0; precise < 2; ++precise) {
			std::vector<float> strips, whole;
			for (int top = 0; top < kKeyerH; top += kKeyerStripH) {
				drawn = drawn && draw(precise == 1, top, kKeyerStripH, strips);
			}
			drawn = drawn && draw(precise == 1, 0, kKeyerH, whole);
			if (!drawn || strips.size() != whole.size() || strips.size() != stripBytes * static_cast<size_t>(kKeyerH / kKeyerStripH)) {
				drawn = false;
				break;
			}
			for (size_t i = 0; i < whole.size(); ++i) {
				if (whole[i] != strips[i]) ++wrong;
				if (precise == 1 && whole[i] != std::floor(whole[i])) fractional = true;
			}
			++count;
		}
		if (!drawn) break;
	}
	std::printf("  %d pictures of %d x %d: %zu values differ\n", count, kKeyerW, kKeyerH, wrong);
	check(drawn, "every Keyer picture rendered at its own size");
	check(fractional, "the full-precision Keyer pictures include fractional values");
	check(wrong == 0, "the Keyer shared out in spans gives every value one span gives, in bytes and in floats");
	videoBusClear(kBusOut);
}

}  // namespace

int main() {
	testBusMixer();
	testBusMixerIdentities();
	testWaveShaper();
	testWaveShaperFloatTable();
	testWaveShaperIdentities();
	testKeyerSpans();
	std::printf("%d checks, %d failures\n", checks, failures);
	return failures == 0 ? 0 : 1;
}
