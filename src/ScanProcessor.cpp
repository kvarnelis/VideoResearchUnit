#include "plugin.hpp"
#include "panel_style.hpp"
#include "signal_ring.hpp"
#include "crt_beam.hpp"
#include "video_bus.hpp"
#include "slow_param.hpp"
#include "panel_items.hpp"
#include "scan_processor_layout.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <iterator>

namespace {
// +/-5 V full scale moves the picture by half its width (ramp units), as the DeflectionYoke does.
constexpr float kDeflectFullScale = 0.5f;
constexpr float kSampleClamp = 2.f;  // +/-10 V is already well past full scale
// Yoke cutoff for the deflection inputs. Fixed: the coil rolls off high tones.
constexpr float kCoilHz = 3000.f;
// Scanline counts for the LINES switch. 128 and 256 read at Rack size; 525 and 1050 are the broadcast counts.
constexpr int kLineChoices[4] = {128, 256, 525, 1050};
constexpr int kUsePreset = 7; // detent immediately below the minimum of eight lines

struct ScanCountQuantity : ParamQuantity {
	std::string getDisplayValueString() override {
		const int count = static_cast<int>(std::round(getValue()));
		return count <= kUsePreset ? "Use LINES" : std::to_string(count);
	}
};
}

struct ScanProcessor : Module {
	enum ParamId {
		LUMA_GAIN_PARAM,   // vertical lift per unit luma, bipolar (-1..1), in screen heights
		H_POS_PARAM,       // horizontal offset (-1..1)
		H_WIDTH_PARAM,     // horizontal scale (-2..2); negative mirrors the picture
		V_POS_PARAM,       // vertical offset (-1..1)
		V_HEIGHT_PARAM,    // vertical scale (0..2); 0 collapses the lines to one thin line
		LINES_PARAM,       // 0..3: 128, 256, 525, 1050 lines
		INTENSITY_PARAM,   // beam energy, 0..3
		ROTATE_PARAM,      // ROTATE 90
		COLOR_PARAM,       // beam colour from the source
		Z_INTENSITY_PARAM, // beam brightens with luma, 0..1
		PERSIST_PARAM,     // phosphor persistence, 0..1
		GLOW_PARAM,        // glow, 0..2
		// 2.8.0. Keep the first twelve params and ten inputs at their old ids.
		COUNT_PARAM, SPOT_PARAM, SLOW_PARAM, SURFACE_PARAM,
		TILT_PARAM, YAW_PARAM, ROLL_PARAM, DEPTH_PARAM, PERSPECTIVE_PARAM, DISTANCE_PARAM,
		PIVOT_X_PARAM, PIVOT_Y_PARAM, PIVOT_Z_PARAM, VISIBILITY_PARAM, TRANSMIT_PARAM,
		BLACK_PARAM, GAMMA_PARAM, BIPOLAR_PARAM, INVERT_PARAM, SMOOTH_PARAM, DETAIL_PARAM,
		SWEEP_PARAM, ANGLE_PARAM, SAMPLE_PARAM, TIMED_PARAM, R_TIME_PARAM, G_TIME_PARAM, B_TIME_PARAM,
		// One attenuverter per new CV input, in jack order.
		H_WIDTH_CV_PARAM, V_HEIGHT_CV_PARAM, COUNT_CV_PARAM, SPOT_CV_PARAM,
		PERSIST_CV_PARAM, GLOW_CV_PARAM, Z_INTENSITY_CV_PARAM, TILT_CV_PARAM,
		YAW_CV_PARAM, ROLL_CV_PARAM, DEPTH_CV_PARAM, PERSPECTIVE_CV_PARAM,
		DISTANCE_CV_PARAM, PIVOT_X_CV_PARAM, PIVOT_Y_CV_PARAM, PIVOT_Z_CV_PARAM,
		TRANSMIT_CV_PARAM, BLACK_CV_PARAM, GAMMA_CV_PARAM, SMOOTH_CV_PARAM,
		DETAIL_CV_PARAM, ANGLE_CV_PARAM,
		PARAMS_LEN
	};
	enum InputId {
		VIDEO_BUS_INPUT,
		LUMA_GAIN_INPUT,   // LUMA GAIN CV, +/-5 V = +/-1
		DEFLECT_X_INPUT,   // audio rate, +/-5 V full scale
		DEFLECT_Y_INPUT,   // audio rate, +/-5 V full scale
		BLANK_INPUT,       // beam off while above 1 V
		INTENSITY_INPUT,   // INTENSITY CV, 10 V = full knob travel
		H_POS_INPUT,       // horizontal position CV, +/-5 V = +/-1 screen width
		V_POS_INPUT,       // vertical position CV, +/-5 V = +/-1 screen height
		Z_INPUT,           // beam brightness at audio rate, -5 V off, 0 V unchanged, +5 V double
		LIFT_INPUT,        // video bus whose brightness lifts the lines; unpatched, BUS IN lifts itself
		H_WIDTH_INPUT, V_HEIGHT_INPUT, COUNT_INPUT, SPOT_INPUT,
		PERSIST_INPUT, GLOW_INPUT, Z_INTENSITY_INPUT, TILT_INPUT,
		YAW_INPUT, ROLL_INPUT, DEPTH_INPUT, PERSPECTIVE_INPUT,
		DISTANCE_INPUT, PIVOT_X_INPUT, PIVOT_Y_INPUT, PIVOT_Z_INPUT,
		TRANSMIT_INPUT, BLACK_INPUT, GAMMA_INPUT, SMOOTH_INPUT,
		DETAIL_INPUT, ANGLE_INPUT,
		INPUTS_LEN
	};
	enum OutputId {
		VIDEO_BUS_OUTPUT,
		VIDEO_BUS_2_OUTPUT,
		OUTPUTS_LEN
	};
	enum LightId {
		SIGNAL_LIGHT,
		LIGHTS_LEN
	};

	std::atomic<int> sourceBus {1};
	std::atomic<bool> hasSignal {false};
	// One coil filter per deflection channel, so each axis keeps its own state.
	crt::CoilFilter coilX;
	crt::CoilFilter coilY;
	int signalSlotId = 0;
	VideoBusOwner videoBus;
	ScanProcessorParams scanProc;
	std::atomic<int> displayedLines {128};
	unsigned controlTick = 0;

	// Knob, attenuverter and jack are one column on the panel. A full +5 V
	// spans the whole range. COUNT starts at the preset while its knob is parked.
	struct Control {
		ParamId knob;
		float lo, hi;
	};
	static constexpr Control controls[] = {
		{H_WIDTH_PARAM, -2, 2}, {V_HEIGHT_PARAM, 0, 2}, {COUNT_PARAM, 8, 1050},
		{SPOT_PARAM, 0.025f, 1.5f}, {PERSIST_PARAM, 0, 1}, {GLOW_PARAM, 0, 2}, {Z_INTENSITY_PARAM, 0, 1},
		{TILT_PARAM, -0.5f, 0.5f}, {YAW_PARAM, -0.5f, 0.5f}, {ROLL_PARAM, -0.5f, 0.5f},
		{DEPTH_PARAM, 0, 3}, {PERSPECTIVE_PARAM, 0, 1}, {DISTANCE_PARAM, 0.4f, 8},
		{PIVOT_X_PARAM, 0, 1}, {PIVOT_Y_PARAM, 0, 1}, {PIVOT_Z_PARAM, -1, 1},
		{TRANSMIT_PARAM, 0, 1}, {BLACK_PARAM, -0.5f, 0.95f}, {GAMMA_PARAM, 0.2f, 5},
		{SMOOTH_PARAM, 0, 1}, {DETAIL_PARAM, 0, 2}, {ANGLE_PARAM, -0.5f, 0.5f},
	};
	static_assert(std::size(controls) == INPUTS_LEN - H_WIDTH_INPUT);
	static_assert(std::size(controls) == PARAMS_LEN - H_WIDTH_CV_PARAM);

	ScanProcessor() {
		signalSlotId = signalRingAllocate();
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
		configParam(LUMA_GAIN_PARAM, -1.f, 1.f, 0.2f, "Luma gain", " screen heights per unit luma");
		configParam(H_POS_PARAM, -1.f, 1.f, 0.f, "Horizontal position", " screen widths");
		configParam(H_WIDTH_PARAM, -2.f, 2.f, 1.f, "Horizontal width");
		configParam(V_POS_PARAM, -1.f, 1.f, 0.f, "Vertical position", " screen heights");
		configParam(V_HEIGHT_PARAM, 0.f, 2.f, 1.f, "Vertical height");
		configSwitch(LINES_PARAM, 0.f, 3.f, 0.f, "Line preset", {"128 L", "256 L", "525 L", "1050 L"})->description =
			"Park COUNT fully left to use this preset. The number below includes COUNT and CV.";
		configParam(INTENSITY_PARAM, 0.f, 3.f, 0.6f, "Intensity");
		configSwitch(ROTATE_PARAM, 0.f, 1.f, 0.f, "Scan orientation", {"0 DEG", "90 DEG"});
		configSwitch(COLOR_PARAM, 0.f, 1.f, 0.f, "Beam colour", {"MONO", "RGB"});
		configParam(Z_INTENSITY_PARAM, 0.f, 1.f, 0.f, "Z-intensity");
		configParam(PERSIST_PARAM, 0.f, 1.f, 0.35f, "Persistence");
		configParam(GLOW_PARAM, 0.f, 2.f, 0.25f, "Glow");
		auto* count = configParam<ScanCountQuantity>(COUNT_PARAM, kUsePreset, 1050.f, kUsePreset, "Line count");
		count->snapEnabled = true;
		count->description = "Fully left uses the line preset. Turn right for 8 to 1050 lines. Double-click to return to the preset.";
		configParam(SPOT_PARAM, 0.025f, 1.5f, 0.22f, "Spot size", " line pitches");
		configSlow(this, SLOW_PARAM);
		configSwitch(SURFACE_PARAM, 0.f, 1.f, 0.f, "Projection", {"FLAT", "3D"})->description =
			"FLAT lifts the lines vertically. In 3D the lift becomes depth. Tilt, yaw, roll, depth, lens, distance and the pivot act in 3D.";
		configParam(TILT_PARAM, -0.5f, 0.5f, 0.125f, "3D tilt about X", " deg", 0.f, 360.f);
		configParam(YAW_PARAM, -0.5f, 0.5f, 0.f, "3D yaw about Y", " deg", 0.f, 360.f);
		configParam(ROLL_PARAM, -0.5f, 0.5f, 0.f, "3D roll about Z", " deg", 0.f, 360.f);
		configParam(DEPTH_PARAM, 0.f, 3.f, 1.f, "3D depth scale", "x");
		configParam(PERSPECTIVE_PARAM, 0.f, 1.f, 0.55f, "3D perspective", "%", 0.f, 100.f)->description =
			"At zero, parallel lines stay parallel and camera distance has no effect.";
		configParam(DISTANCE_PARAM, 0.4f, 8.f, 2.5f, "3D camera distance", " screen heights");
		configParam(PIVOT_X_PARAM, 0.f, 1.f, 0.5f, "3D pivot X", "%", 0.f, 100.f);
		configParam(PIVOT_Y_PARAM, 0.f, 1.f, 0.5f, "3D pivot Y", "%", 0.f, 100.f);
		configParam(PIVOT_Z_PARAM, -1.f, 1.f, 0.f, "3D pivot Z", " screen heights");
		configSwitch(VISIBILITY_PARAM, 0.f, 2.f, 0.f, "Line visibility", {"CLEAR", "HIDE", "VEIL"})->description =
			"CLEAR draws through other lines. HIDE removes strokes behind the surface. VEIL lets PASS set their brightness.";
		configParam(TRANSMIT_PARAM, 0.f, 1.f, 0.25f, "Light through the surface in VEIL", "%", 0.f, 100.f);
		configParam(BLACK_PARAM, -0.5f, 0.95f, 0.f, "Lift black level");
		configParam(GAMMA_PARAM, 0.2f, 5.f, 1.f, "Lift gamma");
		configSwitch(BIPOLAR_PARAM, 0.f, 1.f, 0.f, "Lift origin", {"UNI", "BI"})->description =
			"UNI starts at black. BI puts mid-grey at zero and moves darker and lighter areas in opposite directions.";
		configSwitch(INVERT_PARAM, 0.f, 1.f, 0.f, "Lift polarity", {"NORM", "INVERT"});
		configParam(SMOOTH_PARAM, 0.f, 1.f, 0.f, "Smooth lift along the sweep");
		configParam(DETAIL_PARAM, 0.f, 2.f, 0.f, "Lift detail");
		configSwitch(SWEEP_PARAM, 0.f, 5.f, 0.f, "Sweep", {"ROWS", "ZIGZAG", "RAYS", "RINGS", "SPIRAL", "XY"})->description =
			"ZIGZAG reverses signal time on odd rows. XY takes absolute coordinates from X and Y, with a raster on each open jack.";
		configParam(ANGLE_PARAM, -0.5f, 0.5f, 0.f, "Sweep angle", " deg", 0.f, 360.f);
		configSwitch(SAMPLE_PARAM, 0.f, 1.f, 0.f, "Picture sampling", {"WRAP", "TRACE"})->description =
			"WRAP bends picture rows along the sweep. TRACE reads the source where a rotated, polar or XY sweep passes.";
		configSwitch(TIMED_PARAM, 0.f, 1.f, 0.f, "Phosphor timebase", {"FRAME", "TIMED"})->description =
			"FRAME decays once per render. TIMED follows elapsed audio time and enables the three decay controls.";
		for (int c = 0; c < 3; ++c) {
			const std::string colour = c == 0 ? "Red" : c == 1 ? "Green" : "Blue";
			configParam(R_TIME_PARAM + c, -2.f, 2.f, 0.f, colour + " decay in TIMED", "x", 2.f);
		}
		for (int i = 0; i < INPUTS_LEN - H_WIDTH_INPUT; ++i) {
			const auto& name = getParamQuantity(controls[i].knob)->name;
			configParam(H_WIDTH_CV_PARAM + i, -1.f, 1.f, 1.f, name + " CV amount");
			configInput(H_WIDTH_INPUT + i, name + " CV (5 V spans the range at full AMT)");
		}
		configInput(VIDEO_BUS_INPUT, "Video bus token");
		configInput(LUMA_GAIN_INPUT, "Luma gain CV");
		configInput(DEFLECT_X_INPUT, "X (audio-rate deflection, absolute -5 to +5 V in XY)");
		configInput(DEFLECT_Y_INPUT, "Y (audio-rate deflection, absolute -5 to +5 V in XY)");
		configInput(BLANK_INPUT, "Blank (beam off above 1 V)");
		configInput(INTENSITY_INPUT, "Intensity CV (10 V = full knob travel)");
		configInput(H_POS_INPUT, "Horizontal position CV (+/-5 V = +/-1 screen width)");
		configInput(V_POS_INPUT, "Vertical position CV (+/-5 V = +/-1 screen height)");
		configInput(Z_INPUT, "Z: beam brightness, audio rate (-5 V off, 0 V unchanged, +5 V double)");
		configInput(LIFT_INPUT, "Lift from a second picture (open to use the brightness of BUS IN)");
		configOutput(VIDEO_BUS_OUTPUT, "Video bus token");
		configOutput(VIDEO_BUS_2_OUTPUT, "Video bus token (same picture as BUS 1)");
	}

	~ScanProcessor() override {
		signalRingRelease(signalSlotId);
	}

	float voltage(InputId input) {
		const float v = inputs[input].isConnected() ? inputs[input].getVoltage() : 0.f;
		return std::isfinite(v) ? v : 0.f;
	}

	float modulated(InputId input, float base) {
		if (!inputs[input].isConnected()) return base;
		const int i = input - H_WIDTH_INPUT;
		const auto& c = controls[i];
		const float cv = inputs[input].getVoltage();
		if (!std::isfinite(cv)) return base;
		return std::clamp(base + cv * 0.2f * params[H_WIDTH_CV_PARAM + i].getValue() * (c.hi - c.lo), c.lo, c.hi);
	}

	float modulated(InputId input) {
		return modulated(input, params[controls[input - H_WIDTH_INPUT].knob].getValue());
	}

	void refreshControls() {
		auto& v = scanProc.view;
		scanProc.slow = vclock::slowFromStep(params[SLOW_PARAM].getValue());
		scanProc.spot = modulated(SPOT_INPUT);
		v.surface = params[SURFACE_PARAM].getValue() > 0.5f;
		v.tilt = modulated(TILT_INPUT);
		v.yaw = modulated(YAW_INPUT);
		v.roll = modulated(ROLL_INPUT);
		v.depth = modulated(DEPTH_INPUT);
		v.perspective = modulated(PERSPECTIVE_INPUT);
		v.distance = modulated(DISTANCE_INPUT);
		v.pivotX = modulated(PIVOT_X_INPUT);
		v.pivotY = modulated(PIVOT_Y_INPUT);
		v.pivotZ = modulated(PIVOT_Z_INPUT);
		v.visibility = static_cast<int>(std::round(params[VISIBILITY_PARAM].getValue()));
		v.transmission = modulated(TRANSMIT_INPUT);
		v.black = modulated(BLACK_INPUT);
		v.gamma = modulated(GAMMA_INPUT);
		v.bipolar = params[BIPOLAR_PARAM].getValue() > 0.5f;
		v.invert = params[INVERT_PARAM].getValue() > 0.5f;
		v.smooth = modulated(SMOOTH_INPUT);
		v.detail = modulated(DETAIL_INPUT);
		v.sweep = static_cast<int>(std::round(params[SWEEP_PARAM].getValue()));
		v.angle = modulated(ANGLE_INPUT);
		v.trace = params[SAMPLE_PARAM].getValue() > 0.5f;
		scanProc.beam.timed = params[TIMED_PARAM].getValue() > 0.5f;
		if (scanProc.beam.timed) {
			for (int c = 0; c < 3; ++c) scanProc.beam.decay[c] = std::exp2(params[R_TIME_PARAM + c].getValue());
		}
	}

	void process(const ProcessArgs& args) override {
		// All audio and existing CV paths keep their original sample rate.
		// The extra camera, sweep and lift controls are read every 32 samples.
		if (controlTick == 0) refreshControls();
		controlTick = (controlTick + 1) & 31;
		const bool xy = scanProc.view.sweep == scan_surface::XY;
		scanProc.view.patchX = xy && inputs[DEFLECT_X_INPUT].isConnected();
		scanProc.view.patchY = xy && inputs[DEFLECT_Y_INPUT].isConnected();
		const int inputBusId = inputs[VIDEO_BUS_INPUT].isConnected() ? videoBusIdFromVoltage(inputs[VIDEO_BUS_INPUT].getVoltage()) : 1;
		const bool active = videoBusIsActive(inputBusId) && inputBusId != videoBus.id();

		// Deflection goes through the yoke filter. Blank is a gate: it is not filtered.
		coilX.setCutoff(kCoilHz, args.sampleRate);
		coilY.setCutoff(kCoilHz, args.sampleRate);
		const float xIn = std::clamp(voltage(DEFLECT_X_INPUT) / 5.f, -kSampleClamp, kSampleClamp);
		const float yIn = std::clamp(voltage(DEFLECT_Y_INPUT) / 5.f, -kSampleClamp, kSampleClamp);
		const bool blanked = voltage(BLANK_INPUT) > 1.f;
		// Z is audio rate, so it goes straight into the ring with no coil filter. Unpatched: 0, the beam is unchanged.
		const float zIn = std::clamp(voltage(Z_INPUT) / 5.f, -1.f, 2.f);
		// Keep the filters warm while XY addresses the screen directly.
		const float x = coilX.process(kDeflectFullScale * xIn);
		const float y = coilY.process(kDeflectFullScale * yIn);
		const float samples[kSignalRingChannels] = {
			xy ? kDeflectFullScale * xIn : x,
			xy ? kDeflectFullScale * yIn : y,
			blanked ? 1.f : 0.f,
			zIn,
		};
		signalRingSetSampleRate(signalSlotId, args.sampleRate);
		signalRingPushAt(signalSlotId, samples, args.frame);

		const float lumaCv = voltage(LUMA_GAIN_INPUT) / 5.f;
		const float intensityCv = voltage(INTENSITY_INPUT);
		const float hPosCv = voltage(H_POS_INPUT) / 5.f;
		const float vPosCv = voltage(V_POS_INPUT) / 5.f;
		const int lineIndex = static_cast<int>(std::clamp(std::round(params[LINES_PARAM].getValue()), 0.f, 3.f));

		scanProc.lumaGain = std::clamp(params[LUMA_GAIN_PARAM].getValue() + lumaCv, -1.f, 1.f);
		scanProc.hPos = std::clamp(params[H_POS_PARAM].getValue() + hPosCv, -1.f, 1.f);
		scanProc.hWidth = modulated(H_WIDTH_INPUT);
		scanProc.vPos = std::clamp(params[V_POS_PARAM].getValue() + vPosCv, -1.f, 1.f);
		scanProc.vHeight = modulated(V_HEIGHT_INPUT);
		const float count = params[COUNT_PARAM].getValue();
		const float base = count < 7.5f ? static_cast<float>(kLineChoices[lineIndex]) : count;
		scanProc.lines = static_cast<int>(std::round(modulated(COUNT_INPUT, base)));
		if (controlTick == 1) displayedLines.store(scanProc.lines, std::memory_order_relaxed);
		scanProc.intensity = std::clamp(params[INTENSITY_PARAM].getValue() + intensityCv * 0.3f, 0.f, 3.f);
		scanProc.rotate = params[ROTATE_PARAM].getValue() > 0.5f;
		scanProc.color = params[COLOR_PARAM].getValue() > 0.5f;
		scanProc.zIntensity = modulated(Z_INTENSITY_INPUT);
		scanProc.persist = modulated(PERSIST_INPUT);
		scanProc.glow = modulated(GLOW_INPUT);
		scanProc.signalSlotId = signalSlotId;

		// LIFT IN: its picture lifts the lines; the brightness and colour still come from BUS IN. An empty bus
		// or this module's own bus counts as no cable (the renderer also falls back when it cannot draw it).
		int liftBusId = 0;
		if (inputs[LIFT_INPUT].isConnected()) {
			const int id = videoBusIdFromVoltage(inputs[LIFT_INPUT].getVoltage());
			if (id > 0 && id != videoBus.id() && videoBusIsActive(id)) {
				liftBusId = id;
			}
		}
		scanProc.liftBusId = liftBusId;

		sourceBus.store(inputBusId, std::memory_order_relaxed);
		hasSignal.store(active, std::memory_order_relaxed);

		const int outputBusId = videoBus.id();
		if (active) {
			videoBusPublishScanProcessor(outputBusId, inputBusId, scanProc);
		}
		else {
			videoBusClear(outputBusId);
		}

		outputs[VIDEO_BUS_OUTPUT].setVoltage(videoBus.voltage());
		outputs[VIDEO_BUS_2_OUTPUT].setVoltage(videoBus.voltage());
		lights[SIGNAL_LIGHT].setBrightnessSmooth(active ? 1.f : 0.f, args.sampleTime);
	}

	json_t* dataToJson() override {
		json_t* rootJ = json_object();
		saveVideoBusId(rootJ, videoBus);
		return rootJ;
	}

	void dataFromJson(json_t* rootJ) override {
		loadVideoBusId(rootJ, videoBus, "outputBusVoltage");
		controlTick = 0;
	}
};

struct ScanProcessorWidget : ModuleWidget {
	rasterlab_panel::PanelText* count = nullptr;
	int previousCount = -1;

	ScanProcessorWidget(ScanProcessor* module) {
		using namespace rasterlab_panel;
		setModule(module);
		setPanel(createPanel(asset::plugin(pluginInstance, "res/ScanProcessor.svg")));
		addPanelHeader(this, kScanProcessorPanelWidth, "02", "SCAN PROCESSOR");
		PANEL_PLACE_ALL(SCAN_PROCESSOR_LAYOUT)
		quickenSlowKnob(this, ScanProcessor::SLOW_PARAM);
		count = createPanelText(Vec(kScanReadout[0] + kScanReadout[2] / 2, kScanReadout[1] + kScanReadout[3] / 2),
			"128", READOUT_MM);
		addChild(count);
	}

	void step() override {
		if (module) {
			const int n = static_cast<ScanProcessor*>(module)->displayedLines.load(std::memory_order_relaxed);
			if (n != previousCount) {
				count->text = std::to_string(n);
				previousCount = n;
			}
		}
		ModuleWidget::step();
	}
};

Model* modelScanProcessor = createModel<ScanProcessor, ScanProcessorWidget>("ScanProcessor");
