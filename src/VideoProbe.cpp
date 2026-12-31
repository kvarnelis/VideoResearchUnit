#include "plugin.hpp"
#include "panel_style.hpp"
#include "video_bus.hpp"
#include "video_probe_feed.hpp"
#include "video_probe_layout.hpp"
#include "panel_items.hpp"
#include "video_clock.hpp"
#include "slow_param.hpp"

#include <atomic>
#include <memory>
#include <vector>

// VRU-26 Video Probe: a picture in, voltages out. A read point that X and Y move over the picture gives the
// brightness and colour under it at every audio sample (LUMA, R, G, B, 0 to 10 V). AVG and MOTION are whole-picture meters. GATE compares the
// unsmoothed brightness under the probe at every audio sample. No video bus out.
//
// How the picture reaches process(): the module's widget (VideoProbeFrameWidget) asks the render service for the bus
// at a fixed 320 x 240 (video_probe::kW x kH) and turns it into summed-area tables (video_probe_math.hpp). The tables
// go to the audio thread through a triple buffer: no locks, no allocation, and process() only reads the latest
// complete picture. The widget registers with the service from step(), which Rack calls every UI frame whether or
// not the widget is drawn, and takes the finished picture there (docs/architecture.md, "Render service").
//   - The picture is as fresh as Rack's UI frame (60 times a second by default) and one picture late.
//   - It keeps updating while the module is scrolled out of the Rack window, at 30 pictures a second when nothing
//     at all is drawn. It stops when Rack stops stepping its widgets (the window minimised, if Rack does that),
//     when the module is bypassed, when the bus has no video, and when the plugin setting "Keep video running when
//     hidden" is off; then the widget takes the picture in draw() as before, and process() holds the last values
//     whenever the widget is not drawn.
struct VideoProbe : Module {
	enum ParamId { X_PARAM, Y_PARAM, SIZE_PARAM, SMOOTH_PARAM, LEVEL_PARAM, X_AMT_PARAM, Y_AMT_PARAM, SCAN_PARAM, LINES_PARAM, SLOW_PARAM, PARAMS_LEN };
	enum InputId { VIDEO_BUS_INPUT, X_INPUT, Y_INPUT, INPUTS_LEN };
	enum OutputId { LUMA_OUTPUT, R_OUTPUT, G_OUTPUT, B_OUTPUT, AVG_OUTPUT, MOTION_OUTPUT, GATE_OUTPUT, FRAME_OUTPUT, OUTPUTS_LEN };
	enum LightId { SIGNAL_LIGHT, LIGHTS_LEN };

	// Read by the widget.
	// Low bits carry the bus token. The remaining bits distinguish returning to the same bus
	// from continuing to read it. The render floor excludes pictures made before the request.
	static constexpr uint64_t kBusMask = 127;
	static constexpr double kDrawGraceSeconds = .25;
	std::atomic<uint64_t> pictureRequest {1}, renderFloor {0};
	std::atomic<int64_t> audioFrame {0}, drawFrame {-1};
	std::atomic<uint64_t> shownBox {0};   // four 16-bit normalized edges, zero during flyback

	// Hand-off of finished pictures from the widget (writer) to process() (reader).
	std::unique_ptr<video_probe::Frame[]> frames;
	video_probe::TripleBuffer handOff;

	// process() state.
	RenderService& renderer = renderService();
	video_probe::Reader reader;
	vclock::Clock scanClock;   // SCAN: the video clock for the current LINES and sample rate
	uint64_t currentRequest = 1;
	bool drawExpired = false;
	float signalAge = 1.f;

	void requestBus(int busId, bool restart = false) {
		if (!restart && static_cast<uint64_t>(busId) == (currentRequest & kBusMask)) return;
		currentRequest = ((currentRequest & ~kBusMask) + kBusMask + 1) | static_cast<uint64_t>(busId);
		renderFloor.store(renderer.pictureStamp(), std::memory_order_relaxed);
		pictureRequest.store(currentRequest, std::memory_order_release);
	}

	void describe(int paramId, const char* text) { paramQuantities[paramId]->description = text; }

	VideoProbe() {
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
		frames.reset(new video_probe::Frame[3]());
		renderFloor.store(renderer.pictureStamp(), std::memory_order_relaxed);
		configParam(X_PARAM, -5.f, 5.f, 0.f, "X position", " V");
		configParam(Y_PARAM, -5.f, 5.f, 0.f, "Y position", " V");
		configParam(SIZE_PARAM, 0.f, 1.f, 0.f, "Size", "%", 0.f, 100.f);
		configParam(SMOOTH_PARAM, 0.f, 1.f, 0.f, "Smooth", "%", 0.f, 100.f);
		configParam(LEVEL_PARAM, 0.f, 1.f, .5f, "Gate level", "%", 0.f, 100.f);
		configParam(X_AMT_PARAM, -1.f, 1.f, 1.f, "X jack amount", "%", 0.f, 100.f);
		configParam(Y_AMT_PARAM, -1.f, 1.f, 1.f, "Y jack amount", "%", 0.f, 100.f);
		configSwitch(SCAN_PARAM, 0.f, 1.f, 0.f, "Scan the picture as a raster", {"Off: read point from X and Y", "On: axes with no cable follow the video clock"});
		auto* lines = configParam(LINES_PARAM, static_cast<float>(raster_scan::kMinLines), static_cast<float>(raster_scan::kMaxLines), static_cast<float>(raster_scan::kDefaultLines), "Scan lines");
		lines->snapEnabled = true;
		configSlow(this, SLOW_PARAM);
		describe(SCAN_PARAM, "On: an axis with no cable in its jack follows the video clock instead of the knob, so with neither X nor Y patched the whole picture is read as a raster, left to right and top to bottom, once per picture (see LINES). Each sample is the average of the cell of picture it stands for. At SLOW x1 a line lasts 63.55 us, only about 3 samples at 48 kHz, so the picture reaches the outputs as about 3 columns; SLOW makes lines K times longer for K times the columns (sharper means slower). The flyback reads black when Y follows the clock. With Y patched, the probe keeps reading at the patched height. Off: the read point is X and Y, as always.");
		describe(LINES_PARAM, "How many lines a scanned picture has, the same meaning as Scan Sync's LINES and Raster's. A picture takes (LINES + 22.5) lines of time (times SLOW). Only used when SCAN is on; match it to the module you are patching to.");
		describe(X_PARAM, "Where the read point sits across the picture. -5 V is the left edge, +5 V the right edge. The X jack is added to this.");
		describe(Y_PARAM, "Where the read point sits up the picture. -5 V is the bottom edge, +5 V the top edge. The Y jack is added to this.");
		describe(SIZE_PARAM, "How big a patch of the picture is read. All the way down reads a point on a manual axis or the exact cell on a scanned axis. Turning it up widens the patch, up to the picture's full height. LUMA, R, G, B and GATE read the average over the clipped patch.");
		describe(SMOOTH_PARAM, "Slows LUMA, R, G and B so jumps glide. All the way down is no slowing; all the way up has a one-second time constant. Turn it down for audio.");
		describe(LEVEL_PARAM, "How bright the patch under the read point must be for GATE to go high. GATE has a small margin: it turns on a little above this and off a little below.");
		describe(X_AMT_PARAM, "How much of the X jack is used. Full is 1 V of jack moves the point 1 V across the picture; negative flips it.");
		describe(Y_AMT_PARAM, "How much of the Y jack is used. Full is 1 V of jack moves the point 1 V up the picture; negative flips it.");
		configInput(VIDEO_BUS_INPUT, "Video bus token");
		configInput(X_INPUT, "X: moves the read point across the picture (5 V is a half picture width). Fast signals turn the picture into a sound.");
		configInput(Y_INPUT, "Y: moves the read point up the picture (5 V is a half picture height)");
		configOutput(LUMA_OUTPUT, "Brightness under the read point (0 to 10 V)");
		configOutput(R_OUTPUT, "Red under the read point (0 to 10 V)");
		configOutput(G_OUTPUT, "Green under the read point (0 to 10 V)");
		configOutput(B_OUTPUT, "Blue under the read point (0 to 10 V)");
		configOutput(AVG_OUTPUT, "Average brightness of the whole picture (0 to 10 V, changes once per picture)");
		configOutput(MOTION_OUTPUT, "How much the picture changed since the last one (0 to 10 V; 10 V is an average change of 12.5% of full brightness)");
		configOutput(GATE_OUTPUT, "10 V while the brightness under the read point is above LEVEL, otherwise 0 V (reads unsmoothed brightness every sample, with hysteresis)");
		configOutput(FRAME_OUTPUT, "A 10 V pulse, 1 ms long, each time the audio side takes a new picture. The pulse and picture update start on the same engine sample. X, Y and SCAN can change the read between pictures.");
	}

	void paramsFromJson(json_t* rootJ) override {
		for (int id = SCAN_PARAM; id < PARAMS_LEN; ++id)
			params[id].setValue(getParamQuantity(id)->getDefaultValue());
		Module::paramsFromJson(rootJ);
	}

	void onReset(const ResetEvent& e) override {
		Module::onReset(e);
		reader.reset();
		requestBus(static_cast<int>(currentRequest & kBusMask), true);
	}

	void process(const ProcessArgs& args) override {
		using namespace video_probe;
		const int busId = inputs[VIDEO_BUS_INPUT].isConnected() ? videoBusIdFromVoltage(inputs[VIDEO_BUS_INPUT].getVoltage()) : 1;
		audioFrame.store(args.frame, std::memory_order_relaxed);
		const int64_t lastDraw = drawFrame.load(std::memory_order_relaxed);
		const bool expired = !renderer.feedsFromStep() &&
			(lastDraw < 0 || args.frame - lastDraw > kDrawGraceSeconds * args.sampleRate);
		requestBus(busId, expired && !drawExpired);
		drawExpired = expired;

		const bool scan = params[SCAN_PARAM].getValue() > .5f;
		const bool scanX = scan && !inputs[X_INPUT].isConnected();
		const bool scanY = scan && !inputs[Y_INPUT].isConnected();
		if (scan) {
			const int lines = raster_scan::clampLines(params[LINES_PARAM].getValue());
			const int slow = vclock::slowFromStep(params[SLOW_PARAM].getValue());
			if (scanClock.visibleLines() != lines || scanClock.slow() != slow || scanClock.sampleRate() != static_cast<double>(args.sampleRate)) {
				scanClock = vclock::Clock(static_cast<double>(args.sampleRate), lines, slow);
			}
		}
		const float xv = position(params[X_PARAM].getValue(), params[X_AMT_PARAM].getValue(), inputs[X_INPUT].getVoltage());
		const float yv = position(params[Y_PARAM].getValue(), params[Y_AMT_PARAM].getValue(), inputs[Y_INPUT].getVoltage());
		const float size = sane(params[SIZE_PARAM].getValue(), 0.f, 1.f);
		const Box box = readBox(scanClock, args.frame, scanX, scanY, xv, yv, size);
		auto edge = [](double x, int extent) { return static_cast<uint64_t>(x * (65535.0 / extent) + .5); };
		shownBox.store(edge(box.x0, kW) | (edge(box.x1, kW) << 16) |
			(edge(box.y0, kH) << 32) | (edge(box.y1, kH) << 48), std::memory_order_relaxed);

		const Reader::Out o = expired ? reader.hold(args.sampleTime)
			: reader.run(handOff, frames.get(), params[SMOOTH_PARAM].getValue(), params[LEVEL_PARAM].getValue(),
				args.sampleTime, [&](const Frame& f) { return sample(f, box); }, currentRequest);

		writeOutputs(o);

		if (o.fresh) signalAge = 0.f;
		else if (signalAge < kDrawGraceSeconds) signalAge += args.sampleTime;
		if (o.valid && signalAge < kDrawGraceSeconds)
			lights[SIGNAL_LIGHT].setBrightnessSmooth(1.f, args.sampleTime);
		else
			lights[SIGNAL_LIGHT].setBrightness(0.f);
	}

	void writeOutputs(const video_probe::Reader::Out& o) {
		outputs[LUMA_OUTPUT].setVoltage(o.luma);
		outputs[R_OUTPUT].setVoltage(o.r);
		outputs[G_OUTPUT].setVoltage(o.g);
		outputs[B_OUTPUT].setVoltage(o.b);
		outputs[AVG_OUTPUT].setVoltage(o.avg);
		outputs[MOTION_OUTPUT].setVoltage(o.motion);
		outputs[GATE_OUTPUT].setVoltage(o.gate);
		outputs[FRAME_OUTPUT].setVoltage(o.frame);
	}

	void onBypass(const BypassEvent&) override {
		requestBus(0);
		drawFrame.store(-1, std::memory_order_relaxed);
		shownBox.store(0, std::memory_order_relaxed);
		lights[SIGNAL_LIGHT].setBrightness(0.f);
	}

	void processBypass(const ProcessArgs& args) override {
		if (currentRequest & kBusMask) onBypass({});
		writeOutputs(reader.hold(args.sampleTime));
	}

};

namespace video_probe {

PictureFeed::PictureFeed(rack::engine::Module* probe) : module(static_cast<VideoProbe*>(probe)) {}
PictureFeed::~PictureFeed() {
	renderService().forget(this);
}

uint64_t PictureFeed::updateRequest() {
	const uint64_t next = module->pictureRequest.load(std::memory_order_acquire);
	if (next != request) {
		request = next;
		lastStamp = module->renderFloor.load(std::memory_order_relaxed);
		analyzer.reset();
	}
	return request & VideoProbe::kBusMask;
}

void PictureFeed::accept(uint64_t stamp, bool ok, const RenderService::Frame& pixels) {
	if (stamp <= lastStamp) return;
	lastStamp = stamp;
	Frame& slot = module->frames[module->handOff.writeIndex()];
	slot.request = request;
	if (ok && pixels.size() == static_cast<size_t>(kW) * kH * 4u) {
		analyzer.analyze(pixels.data(), slot);
	} else {
		analyzer.reset();
		slot.valid = false;
	}
	module->handOff.publish();
}

void PictureFeed::step() {
	if (!module) return;
	const int bus = updateRequest();
	const auto taken = renderService().touch(this, bus, kW, kH, true);
	if (taken.fresh) accept(taken.stamp, taken.ok, *taken.pixels);
}

RenderService::Result PictureFeed::frame() {
	module->drawFrame.store(module->audioFrame.load(std::memory_order_relaxed), std::memory_order_relaxed);
	const int bus = updateRequest();
	auto picture = renderService().frame(this, bus, kW, kH, true);
	if (!renderService().feedsFromStep()) accept(picture.stamp, picture.ok, *picture.pixels);
	if (picture.stamp && picture.stamp <= module->renderFloor.load(std::memory_order_relaxed)) {
		picture.signal = false;
		picture.pending = true;
	}
	return picture;
}

} // namespace video_probe

struct VideoProbeFrameWidget : TransparentWidget {
	VideoProbe* module;
	video_probe::PictureFeed feed;
	int nvgImage = 0;
	bool haveImage = false;

	explicit VideoProbeFrameWidget(VideoProbe* module) : module(module), feed(module) {}
	void step() override {
		TransparentWidget::step();
		feed.step();
	}

	void draw(const DrawArgs& args) override {
		using namespace video_probe;
		nvgBeginPath(args.vg);
		nvgRect(args.vg, 0.f, 0.f, box.size.x, box.size.y);
		nvgFillColor(args.vg, nvgRGB(6, 8, 12));
		nvgFill(args.vg);
		if (!module) {
			drawLabel(args, "NO MODULE");
			return;
		}

		const auto picture = feed.frame();
		const auto& rgba = *picture.pixels;
		const bool ok = picture.signal && rgba.size() == static_cast<size_t>(kW) * kH * 4u;
		if (ok) {
			if (!nvgImage) nvgImage = nvgCreateImageRGBA(args.vg, kW, kH, 0, rgba.data());
			else if (picture.fresh) nvgUpdateImage(args.vg, nvgImage, rgba.data());
			haveImage = true;
		}
		if (haveImage && nvgImage) {
			NVGpaint paint = nvgImagePattern(args.vg, 0.f, 0.f, box.size.x, box.size.y, 0.f, nvgImage, (ok || picture.pending) ? 1.f : .35f);
			nvgBeginPath(args.vg);
			nvgRect(args.vg, 0.f, 0.f, box.size.x, box.size.y);
			nvgFillPaint(args.vg, paint);
			nvgFill(args.vg);
		}
		if (!ok && !picture.pending) drawLabel(args, "NO VIDEO");
		drawMarker(args);

		nvgBeginPath(args.vg);
		nvgRect(args.vg, 0.5f, 0.5f, box.size.x - 1.f, box.size.y - 1.f);
		nvgStrokeColor(args.vg, nvgRGBA(255, 255, 255, 46));
		nvgStrokeWidth(args.vg, 1.f);
		nvgStroke(args.vg);
	}

	// The clipped patch being read (outlined dark then light so it shows on any picture) and a cross at its centre.
	void drawMarker(const DrawArgs& args) {
		using namespace video_probe;
		const uint64_t edges = module->shownBox.load(std::memory_order_relaxed);
		if (!edges) return;
		const float x0 = (edges & 65535) * (box.size.x / 65535.f);
		const float x1 = ((edges >> 16) & 65535) * (box.size.x / 65535.f);
		const float y0 = ((edges >> 32) & 65535) * (box.size.y / 65535.f);
		const float y1 = ((edges >> 48) & 65535) * (box.size.y / 65535.f);
		const float cx = .5f * (x0 + x1), cy = .5f * (y0 + y1);
		const float arm = std::max(2.f, mm2px(1.2f));
		nvgSave(args.vg);
		nvgScissor(args.vg, 0.f, 0.f, box.size.x, box.size.y);
		for (int pass = 0; pass < 2; ++pass) {
			nvgBeginPath(args.vg);
			nvgRect(args.vg, x0, y0, x1 - x0, y1 - y0);
			nvgMoveTo(args.vg, cx - arm, cy); nvgLineTo(args.vg, cx + arm, cy);
			nvgMoveTo(args.vg, cx, cy - arm); nvgLineTo(args.vg, cx, cy + arm);
			nvgStrokeColor(args.vg, pass == 0 ? nvgRGBA(0, 0, 0, 200) : nvgRGBA(255, 235, 120, 255));
			nvgStrokeWidth(args.vg, pass == 0 ? 2.5f : 1.f);
			nvgStroke(args.vg);
		}
		nvgRestore(args.vg);
	}

	void drawLabel(const DrawArgs& args, const char* label) {
		rasterlab_panel::useLabelFont(args.vg);
		nvgFontSize(args.vg, mm2px(rasterlab_panel::LABEL_MM));
		nvgTextAlign(args.vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
		nvgFillColor(args.vg, nvgRGB(196, 196, 196));
		nvgText(args.vg, box.size.x * 0.5f, box.size.y * 0.5f, label, nullptr);
	}

	void onRemove(const RemoveEvent& e) override {
		if (nvgImage && APP && APP->window) {
			nvgDeleteImage(APP->window->vg, nvgImage);
			nvgImage = 0;
		}
		TransparentWidget::onRemove(e);
	}
};

struct VideoProbeWidget : ModuleWidget {
	VideoProbeWidget(VideoProbe* module) {
		using namespace rasterlab_panel;
		constexpr float W = kVideoProbePanelWidth;   // 20 HP
		setModule(module);
		setPanel(createPanel(asset::plugin(pluginInstance, "res/VideoProbe.svg")));
		addPanelHeader(this, W, "26", "VIDEO PROBE");

		auto* screen = new VideoProbeFrameWidget(module);
		screen->box.size = mm2px(Vec(kVideoProbePreview[2], kVideoProbePreview[3]));   // 4:3 like the 320 x 240 picture
		screen->box.pos = mm2px(Vec(kVideoProbePreview[0], kVideoProbePreview[1]));
		addChild(screen);

		PANEL_PLACE_ALL(VIDEO_PROBE_LAYOUT)
		quickenSlowKnob(this, VideoProbe::SLOW_PARAM);
	}
};

Model* modelVideoProbe = createModel<VideoProbe, VideoProbeWidget>("VideoProbe");
