#include "plugin.hpp"
#include "panel_style.hpp"
#include "panel_items.hpp"
#include "raster_layout.hpp"
#include "slow_param.hpp"
#include "raster_scan.hpp"
#include "raster_capture.hpp"
#include "video_bus.hpp"

#include <atomic>
#include <cstdio>

// VRU-29 Raster: ordinary Rack signals become a picture. Every audio sample is one place in the picture, taken from the
// video clock (docs/architecture.md, "Raster rule"), so BRIGHT (or R, G and B) is painted along each line, left to right,
// top to bottom, one picture per field of the clock. Patch X and/or Y and those axes are taken from the signals instead.
//
// The audio thread stores one sample at a time. The renderer builds the picture from that history.
struct RasterLinesQuantity : ParamQuantity {
	std::string getDisplayValueString() override;
};

struct Raster : Module {
	enum ParamId { LINES_PARAM, FILL_PARAM, SLOW_PARAM, PARAMS_LEN };
	enum InputId { BRIGHT_INPUT, X_INPUT, Y_INPUT, R_INPUT, G_INPUT, B_INPUT, INPUTS_LEN };
	enum OutputId { BUS_OUTPUT, OUTPUTS_LEN };
	enum LightId { LIGHTS_LEN };

	VideoBusOwner videoBus;
	int signalSlotId = 0;
	int sinceRetry = 0;
	int cableMask = 0;
	std::atomic<bool> compensateOneRackCable {false};
	bool publishedCompensation = false;
	int64_t lastFrame = -1;
	float sampleRate = 0.f;
	int sincePublish = 0;
	int publishedBusId = 0;
	RasterParams published;
	bool havePublished = false;

	Raster() {
		signalSlotId = rasterCaptureAllocate();
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
		auto* lines = configParam<RasterLinesQuantity>(LINES_PARAM, static_cast<float>(raster_scan::kMinLines),
			static_cast<float>(raster_scan::kMaxLines), static_cast<float>(raster_scan::kDefaultLines), "Lines");
		lines->snapEnabled = true;
		lines->description = "How many lines the picture has: the same meaning as Scan Sync's LINES and Video Probe's, and it must match the "
			"module that made the signal. LINES sets the picture's height. At SLOW x1 a line lasts 63.55 us whatever LINES is, so there are "
			"only about 3 samples to a line at 48 kHz and the picture is about 3 columns wide; SLOW makes the lines longer and the picture "
			"sharper. A picture takes (LINES + 22.5) lines of time, 22.5 of them the flyback. Y on the clock blanks the flyback.";
		configSwitch(FILL_PARAM, 0.f, 1.f, 0.f, "Fill", {"Hold: each sample is a flat block (or a dot, with X or Y patched)",
			"Join: straight joins between samples (or lines between points, with X or Y patched)"});
		paramQuantities[FILL_PARAM]->description = "Hold paints each sample as a flat block as wide as the stretch of line it stands for, so a low "
			"line count gives solid rows. Join runs a straight join from each sample to the next along the line, which looks smoother at 3 samples a line. "
			"With X or Y patched, Hold plots dots and Join draws a line from point to point.";
		configSlow(this, SLOW_PARAM);
		configInput(BRIGHT_INPUT, "Brightness: 0 V is black, 10 V is white, anything outside clips. Feeds red, green and blue unless they have their own cable.");
		configInput(X_INPUT, "X position of each sample (+/-5 V spans the picture). With no cable, X follows the video clock across each line.");
		configInput(Y_INPUT, "Y position of each sample (+/-5 V spans the picture, +5 V is the top). With no cable, Y follows the video clock down the picture and blanks flyback. With a cable, Y is drawn through flyback.");
		configInput(R_INPUT, "Red: 0 V black, 10 V full. With no cable it takes BRIGHT.");
		configInput(G_INPUT, "Green: 0 V black, 10 V full. With no cable it takes BRIGHT.");
		configInput(B_INPUT, "Blue: 0 V black, 10 V full. With no cable it takes BRIGHT.");
		configOutput(BUS_OUTPUT, "Video bus: the picture built from the signals, one per field of the video clock");
	}

	~Raster() override {
		rasterCaptureRelease(signalSlotId);
	}

	void process(const ProcessArgs& args) override {
		if ((signalSlotId == 0 || videoBus.id() == 0) && ++sinceRetry >= 64) {
			sinceRetry = 0;
			if (signalSlotId == 0) signalSlotId = rasterCaptureTryAllocate();
			if (videoBus.id() == 0) videoBus.tryClaimIfMissing();
		}
		const int busId = videoBus.id();
		if (!signalSlotId) {
			outputs[BUS_OUTPUT].setVoltage(0.f);
			return;
		}
		const int lines = raster_scan::clampLines(params[LINES_PARAM].getValue());
		RasterParams p;
		p.slotId = signalSlotId;
		p.lines = lines;
		p.xPlaced = inputs[X_INPUT].isConnected() ? 1 : 0;
		p.yPlaced = inputs[Y_INPUT].isConnected() ? 1 : 0;
		p.join = params[FILL_PARAM].getValue() > .5f ? 1 : 0;
		p.slow = vclock::slowFromStep(params[SLOW_PARAM].getValue());

		int cables = 0;
		for (int i = 0; i < INPUTS_LEN; ++i) {
			if (inputs[i].isConnected()) cables |= 1 << i;
		}
		const bool compensate = compensateOneRackCable.load(std::memory_order_relaxed);
		const bool restarted = !havePublished || p.slotId != published.slotId ||
			p.lines != published.lines || p.slow != published.slow || p.join != published.join ||
			cables != cableMask || compensate != publishedCompensation ||
			args.sampleRate != sampleRate || args.frame != lastFrame + 1;
		if (restarted) {
			p.captureId = rasterCaptureStart(signalSlotId, args.sampleRate);
			cableMask = cables;
			publishedCompensation = compensate;
			sampleRate = args.sampleRate;
		}
		else {
			p.captureId = published.captureId;
		}
		lastFrame = args.frame;

		const float bright = inputs[BRIGHT_INPUT].getVoltage();
		const float r = raster_scan::norm((inputs[R_INPUT].isConnected() ? inputs[R_INPUT].getVoltage() : bright) * .1f);
		const float g = raster_scan::norm((inputs[G_INPUT].isConnected() ? inputs[G_INPUT].getVoltage() : bright) * .1f);
		const float b = raster_scan::norm((inputs[B_INPUT].isConnected() ? inputs[B_INPUT].getVoltage() : bright) * .1f);
		float samples[kSignalRingChannels] = {r, g, b, 0.f};
		if (p.xPlaced || p.yPlaced) {
			samples[0] = inputs[X_INPUT].getVoltage() * .1f;
			samples[1] = inputs[Y_INPUT].getVoltage() * .1f;
			samples[2] = .2126f * r + .7152f * g + .0722f * b;
		}
		// At engine frame zero there is no earlier frame carrying a cable sample.
		if (!compensate || args.frame > 0) {
			rasterCapturePush(signalSlotId, samples, args.frame - (compensate ? 1 : 0));
		}

		if (restarted || publishedBusId != busId || ++sincePublish >= 64) {
			sincePublish = 0;
			videoBusPublishRaster(busId, p);
			published = p;
			publishedBusId = busId;
			havePublished = true;
		}
		outputs[BUS_OUTPUT].setVoltage(videoBus.voltage());
	}

	void invalidateCapture() {
		rasterCaptureInvalidate(signalSlotId);
		havePublished = false;
		videoBusClear(videoBus.id());
		outputs[BUS_OUTPUT].setVoltage(0.f);
	}

	void onBypass(const BypassEvent&) override {
		invalidateCapture();
	}

	void processBypass(const ProcessArgs&) override {
		if (havePublished) invalidateCapture();
		outputs[BUS_OUTPUT].setVoltage(0.f);
	}

	void paramsFromJson(json_t* rootJ) override {
		params[SLOW_PARAM].setValue(getParamQuantity(SLOW_PARAM)->getDefaultValue());
		Module::paramsFromJson(rootJ);
	}

	void onReset(const ResetEvent& event) override {
		Module::onReset(event);
		compensateOneRackCable.store(false, std::memory_order_relaxed);
		invalidateCapture();
	}

	void fromJson(json_t* rootJ) override {
		compensateOneRackCable.store(false, std::memory_order_relaxed);
		invalidateCapture();
		Module::fromJson(rootJ);
	}

	json_t* dataToJson() override {
		json_t* rootJ = json_object();
		saveVideoBusId(rootJ, videoBus);
		json_object_set_new(rootJ, "compensateOneRackCable", json_boolean(compensateOneRackCable.load(std::memory_order_relaxed)));
		return rootJ;
	}

	void dataFromJson(json_t* rootJ) override {
		invalidateCapture();
		loadVideoBusId(rootJ, videoBus, "outputBusVoltage");
		compensateOneRackCable.store(json_is_true(json_object_get(rootJ, "compensateOneRackCable")), std::memory_order_relaxed);
	}
};

struct RasterWidget : ModuleWidget {
	RasterWidget(Raster* module) {
		using namespace rasterlab_panel;
		setModule(module);
		setPanel(createPanel(asset::plugin(pluginInstance, "res/Raster.svg")));
		addPanelHeader(this, kRasterPanelWidth, "29", "RASTER");
		PANEL_PLACE_ALL(RASTER_LAYOUT)
		quickenSlowKnob(this, Raster::SLOW_PARAM);
	}
	void appendContextMenu(ui::Menu* menu) override {
		auto* raster = dynamic_cast<Raster*>(module);
		if (!raster) return;
		menu->addChild(new MenuSeparator);
		menu->addChild(createCheckMenuItem("Compensate one Rack cable", "",
			[raster] { return raster->compensateOneRackCable.load(std::memory_order_relaxed); },
			[raster] {
				const bool enabled = raster->compensateOneRackCable.load(std::memory_order_relaxed);
				raster->compensateOneRackCable.store(!enabled, std::memory_order_relaxed);
			}));
	}
};

std::string RasterLinesQuantity::getDisplayValueString() {
	const int lines = raster_scan::clampLines(getValue());
	const int slow = module ? vclock::slowFromStep(module->params[Raster::SLOW_PARAM].getValue()) : 1;
	char description[112];
	std::snprintf(description, sizeof(description), "%d (about %.0f samples a picture at 48 kHz, SLOW x%d)",
		lines, raster_scan::samplesPerPicture(48000.0, lines) * slow, slow);
	return description;
}

Model* modelRaster = createModel<Raster, RasterWidget>("Raster");
