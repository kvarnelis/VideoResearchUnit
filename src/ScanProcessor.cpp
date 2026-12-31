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
		DCU_MODE_PARAM, DCU_SPLIT_PARAM, DCU_A_HEIGHT_PARAM, DCU_A_ZOOM_PARAM,
		DCU_A_CENTER_X_PARAM, DCU_A_CENTER_Y_PARAM, DCU_A_PHASE_PARAM,
		DCU_B_WIDTH_PARAM, DCU_B_HEIGHT_PARAM, DCU_B_X_PARAM, DCU_B_Y_PARAM,
		DCU_B_ZOOM_PARAM, DCU_B_INTENSITY_PARAM, DCU_B_CENTER_X_PARAM,
		DCU_B_CENTER_Y_PARAM, DCU_B_PHASE_PARAM,
		DCU_RESCAN_PARAM, DCU_PEDESTAL_PARAM, DCU_COMPENSATION_PARAM, DCU_INVERT_BLANK_PARAM,
		DCU_CUE_PARAM, DCU_CUE_CV_PARAM, DCU_CUE_INDEPENDENT_PARAM,
		DCU_A_END_WIDTH_PARAM, DCU_A_END_HEIGHT_PARAM, DCU_A_END_X_PARAM, DCU_A_END_Y_PARAM,
		DCU_A_END_ZOOM_PARAM, DCU_A_END_LEVEL_PARAM, DCU_A_END_PIVOT_X_PARAM, DCU_A_END_PIVOT_Y_PARAM,
		DCU_A_END_PHASE_PARAM,
		DCU_B_END_WIDTH_PARAM, DCU_B_END_HEIGHT_PARAM, DCU_B_END_X_PARAM, DCU_B_END_Y_PARAM,
		DCU_B_END_ZOOM_PARAM, DCU_B_END_LEVEL_PARAM, DCU_B_END_PIVOT_X_PARAM, DCU_B_END_PIVOT_Y_PARAM,
		DCU_B_END_PHASE_PARAM,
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
	int sinceSlotRetry = 0;
	VideoBusOwner videoBus;
	ScanProcessorParams scanProc;
	std::atomic<int> displayedLines {128};
	unsigned controlTick = 0;
	bool dcuCapturing = false;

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
	static_assert(std::size(controls) == DCU_MODE_PARAM - H_WIDTH_CV_PARAM);

	ScanProcessor() {
		signalSlotId = signalRingAllocateYoke();
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
		configParam(LUMA_GAIN_PARAM, -1.f, 1.f, 0.2f, "Luma gain", " screen heights per unit luma");
		configParam(H_POS_PARAM, -1.f, 1.f, 0.f, "Horizontal position", " screen widths");
		configParam(H_WIDTH_PARAM, -2.f, 2.f, 1.f, "Horizontal width");
		configParam(V_POS_PARAM, -1.f, 1.f, 0.f, "Vertical position", " screen heights");
		configParam(V_HEIGHT_PARAM, 0.f, 2.f, 1.f, "Vertical height");
		configSwitch(LINES_PARAM, 0.f, 3.f, 0.f, "Line preset", {"128 L", "256 L", "525 L", "1050 L"})->description =
			"Park COUNT fully left to use this preset. The number below includes COUNT and CV.";
		configParam(INTENSITY_PARAM, 0.f, 3.f, 0.6f, "Intensity");
		configSwitch(ROTATE_PARAM, 0.f, 1.f, 0.f, "Scan orientation", {"0 DEG", "90 DEG"})->description =
			"90 DEG exchanges the output axes. ANGLE turns the sweep in its own scan space.";
		configSwitch(COLOR_PARAM, 0.f, 1.f, 0.f, "Beam colour", {"MONO", "RGB"});
		configParam(Z_INTENSITY_PARAM, 0.f, 1.f, 0.f, "Z-intensity");
		configParam(PERSIST_PARAM, 0.f, 1.f, 0.35f, "Persistence");
		configParam(GLOW_PARAM, 0.f, 2.f, 0.25f, "Glow");
		auto* count = configParam<ScanCountQuantity>(COUNT_PARAM, kUsePreset, 1050.f, kUsePreset, "Line count");
		count->snapEnabled = true;
		count->description = "Fully left uses the line preset. Turn right for 8 to 1050 lines. Double-click to return to the preset.";
		configParam(SPOT_PARAM, 0.025f, 1.5f, 0.22f, "Spot size", " line pitches")->description =
			"Spot width scales with line spacing, with a 0.3 pixel minimum. The row kernel spans at most 9 rows. The round spot is capped at 3 pixels sigma and 17 taps per axis.";
		configSlow(this, SLOW_PARAM);
		getParamQuantity(SLOW_PARAM)->description =
			"Lengthens the X, Y, Z and BLANK scan by up to 128 times. The video pictures keep updating at the render rate.";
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
		configSwitch(DCU_MODE_PARAM, 0.f, 3.f, 0.f, "Display Control Unit", {"Off", "A only", "Top / bottom", "Alternate lines"});
		configParam(DCU_SPLIT_PARAM, 0.f, 1.f, 0.5f, "Split line", "%", 0.f, 100.f);
		configParam(DCU_A_HEIGHT_PARAM, -1.f, 1.f, 1.f, "A height multiplier", "x");
		configParam(DCU_A_ZOOM_PARAM, 0.f, 3.f, 1.f, "A zoom", "x");
		configParam(DCU_A_CENTER_X_PARAM, 0.f, 1.f, 0.f, "A horizontal pivot", "%", 0.f, 100.f);
		configParam(DCU_A_CENTER_Y_PARAM, 0.f, 1.f, 0.f, "A vertical pivot", "%", 0.f, 100.f);
		configParam(DCU_A_PHASE_PARAM, -1.f, 1.f, 0.f, "A horizontal picture phase", " turns");
		configParam(DCU_B_WIDTH_PARAM, -2.f, 2.f, 1.f, "B width", "x");
		configParam(DCU_B_HEIGHT_PARAM, -2.f, 2.f, 1.f, "B height", "x");
		configParam(DCU_B_X_PARAM, -1.f, 1.f, 0.f, "B horizontal position", " screen widths");
		configParam(DCU_B_Y_PARAM, -1.f, 1.f, 0.f, "B vertical position", " screen heights");
		configParam(DCU_B_ZOOM_PARAM, 0.f, 3.f, 1.f, "B zoom", "x");
		configParam(DCU_B_INTENSITY_PARAM, 0.f, 3.f, 0.6f, "B intensity");
		configParam(DCU_B_CENTER_X_PARAM, 0.f, 1.f, 0.f, "B horizontal pivot", "%", 0.f, 100.f);
		configParam(DCU_B_CENTER_Y_PARAM, 0.f, 1.f, 0.f, "B vertical pivot", "%", 0.f, 100.f);
		configParam(DCU_B_PHASE_PARAM, -1.f, 1.f, 0.f, "B horizontal picture phase", " turns");
		configSwitch(DCU_RESCAN_PARAM, 0.f, 1.f, 0.f, "White luma rescan", {"Off", "On"});
		configParam(DCU_PEDESTAL_PARAM, 0.f, 1.f, 0.f, "Black pedestal", "%", 0.f, 100.f);
		configParam(DCU_COMPENSATION_PARAM, 0.f, 1.f, 0.f, "Squeeze compensation", "%", 0.f, 100.f);
		configSwitch(DCU_INVERT_BLANK_PARAM, 0.f, 1.f, 0.f, "Historical BLANK polarity", {"Off", "On"});
		configParam(DCU_CUE_PARAM, 0.f, 1.f, 0.f, "Cue A ↔ B", "%", 0.f, 100.f);
		configSwitch(DCU_CUE_CV_PARAM, 0.f, 1.f, 0.f, "ANGLE CV as cue", {"Off", "On"});
		configSwitch(DCU_CUE_INDEPENDENT_PARAM, 0.f, 1.f, 0.f, "Use independent cue offsets", {"Off", "On"});
		for (int group : {DCU_A_END_WIDTH_PARAM, DCU_B_END_WIDTH_PARAM}) {
			configParam(group + 0, -4.f, 4.f, 0.f, "Width change", "x");
			configParam(group + 1, -4.f, 4.f, 0.f, "Height change", "x");
			configParam(group + 2, -2.f, 2.f, 0.f, "Horizontal position change", " screen widths");
			configParam(group + 3, -2.f, 2.f, 0.f, "Vertical position change", " screen heights");
			configParam(group + 4, -3.f, 3.f, 0.f, "Zoom change", "x");
			configParam(group + 5, -3.f, 3.f, 0.f, "Intensity change");
			configParam(group + 6, -1.f, 1.f, 0.f, "Horizontal pivot change", "%", 0.f, 100.f);
			configParam(group + 7, -1.f, 1.f, 0.f, "Vertical pivot change", "%", 0.f, 100.f);
			configParam(group + 8, -1.f, 1.f, 0.f, "Horizontal picture phase change", " turns");
		}
		for (int id = DCU_MODE_PARAM; id < PARAMS_LEN; ++id) getParamQuantity(id)->randomizeEnabled = false;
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

	float voltage(InputId input, int channel = 0) {
		const float v = inputs[input].getNormalPolyVoltage(0.f, channel);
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

	void captureDcu(float* auxiliary) {
		using namespace scan_dcu;
		auto& dcu = scanProc.dcu;
		dcu.split = params[DCU_SPLIT_PARAM].getValue();
		dcu.compensation = params[DCU_COMPENSATION_PARAM].getValue();
		dcu.pedestal = params[DCU_PEDESTAL_PARAM].getValue();
		dcu.rescan = params[DCU_RESCAN_PARAM].getValue() > 0.5f;
		dcu.invertBlank = params[DCU_INVERT_BLANK_PARAM].getValue() > 0.5f;
		dcu.cue = std::clamp(params[DCU_CUE_PARAM].getValue()
			+ (params[DCU_CUE_CV_PARAM].getValue() > 0.5f ? voltage(ANGLE_INPUT) * 0.1f : 0.f), 0.f, 1.f);
		auxiliary[kCue] = dcu.cue;

		dcu.group[0] = {{params[H_WIDTH_PARAM].getValue(),
			params[V_HEIGHT_PARAM].getValue() * params[DCU_A_HEIGHT_PARAM].getValue(),
			params[H_POS_PARAM].getValue(), params[V_POS_PARAM].getValue(),
			params[DCU_A_ZOOM_PARAM].getValue(), params[INTENSITY_PARAM].getValue()},
			params[DCU_A_CENTER_X_PARAM].getValue(), params[DCU_A_CENTER_Y_PARAM].getValue(),
			params[DCU_A_PHASE_PARAM].getValue()};
		dcu.group[1] = {{params[DCU_B_WIDTH_PARAM].getValue(), params[DCU_B_HEIGHT_PARAM].getValue(),
			params[DCU_B_X_PARAM].getValue(), params[DCU_B_Y_PARAM].getValue(),
			params[DCU_B_ZOOM_PARAM].getValue(), params[DCU_B_INTENSITY_PARAM].getValue()},
			params[DCU_B_CENTER_X_PARAM].getValue(), params[DCU_B_CENTER_Y_PARAM].getValue(),
			params[DCU_B_PHASE_PARAM].getValue()};

		static constexpr InputId jacks[Controls] = {
			H_WIDTH_INPUT, V_HEIGHT_INPUT, H_POS_INPUT, V_POS_INPUT, DEPTH_INPUT, INTENSITY_INPUT,
		};
		static constexpr float lo[Controls] = {-2.f, -2.f, -1.f, -1.f, 0.f, 0.f};
		static constexpr float hi[Controls] = { 2.f,  2.f,  1.f,  1.f, 3.f, 3.f};
		const float amount[Controls] = {
			0.8f * params[H_WIDTH_CV_PARAM].getValue(), 0.4f * params[V_HEIGHT_CV_PARAM].getValue(),
			0.2f, 0.2f, 0.6f * params[DEPTH_CV_PARAM].getValue(), 0.3f,
		};
		for (int g = 0; g < kGroups; ++g) {
			for (int c = 0; c < Controls; ++c)
				auxiliary[g * Controls + c] = voltage(jacks[c], g) * amount[c];
			dcu.group[g].centerX = std::clamp(dcu.group[g].centerX + 0.2f * voltage(PIVOT_X_INPUT, g)
				* params[PIVOT_X_CV_PARAM].getValue(), 0.f, 1.f);
			dcu.group[g].centerY = std::clamp(dcu.group[g].centerY + 0.2f * voltage(PIVOT_Y_INPUT, g)
				* params[PIVOT_Y_CV_PARAM].getValue(), 0.f, 1.f);
		}
		// Keep A and B's unmodulated endpoints available for phase and pivot
		// interpolation. Store the six final scan controls in the capture bank.
		const bool independent = params[DCU_CUE_INDEPENDENT_PARAM].getValue() > 0.5f;
		for (int g = 0; g < kGroups; ++g) {
			const auto& base = dcu.group[g];
			auto& end = dcu.end[g];
			end = dcu.group[1 - g];
			if (independent) {
				const int offset = g == 0 ? DCU_A_END_WIDTH_PARAM : DCU_B_END_WIDTH_PARAM;
				for (int c = 0; c < Controls; ++c)
					end.value[c] = std::clamp(base.value[c] + params[offset + c].getValue(), lo[c], hi[c]);
				end.centerX = std::clamp(base.centerX + params[offset + 6].getValue(), 0.f, 1.f);
				end.centerY = std::clamp(base.centerY + params[offset + 7].getValue(), 0.f, 1.f);
				end.phase = base.phase + params[offset + 8].getValue();
			}
			for (int c = 0; c < Controls; ++c) {
				const float a = base.value[c], b = end.value[c];
				auto& value = auxiliary[g * Controls + c];
				value = std::clamp(a + dcu.cue * (b - a) + value, lo[c], hi[c]);
			}
		}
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
		const int previousMode = scanProc.dcu.mode;
		scanProc.dcu.mode = static_cast<int>(params[DCU_MODE_PARAM].getValue());
		const bool dcuActive = scanProc.dcu.mode != scan_dcu::Off;
		if (controlTick == 0 || previousMode != scanProc.dcu.mode) refreshControls();
		if (dcuActive) {
			if (params[DCU_CUE_CV_PARAM].getValue() > 0.5f)
				scanProc.view.angle = params[ANGLE_PARAM].getValue();
			scanProc.view.pivotX = params[PIVOT_X_PARAM].getValue();
			scanProc.view.pivotY = params[PIVOT_Y_PARAM].getValue();
			scanProc.view.depth = params[DEPTH_PARAM].getValue();
		}
		controlTick = (controlTick + 1) & 31;
		const bool xy = scanProc.view.sweep == scan_surface::XY;
		scanProc.view.patchX = xy && inputs[DEFLECT_X_INPUT].isConnected();
		scanProc.view.patchY = xy && inputs[DEFLECT_Y_INPUT].isConnected();
		const bool hasCable = inputs[VIDEO_BUS_INPUT].isConnected();
		const int inputBusId = hasCable ? videoBusIdFromVoltage(inputs[VIDEO_BUS_INPUT].getVoltage()) : 1;
		const int outputBusId = videoBus.id();
		const bool active = inputBusId != outputBusId && videoBusIsActive(inputBusId);
		const bool selfPatch = hasCable && outputBusId > 0 && inputBusId == outputBusId;
		scanProc.requiresSignal = inputs[DEFLECT_X_INPUT].isConnected() || inputs[DEFLECT_Y_INPUT].isConnected()
			|| inputs[BLANK_INPUT].isConnected() || inputs[Z_INPUT].isConnected();
		if (signalSlotId == 0 && ++sinceSlotRetry >= static_cast<int>(args.sampleRate)) {
			sinceSlotRetry = 0;
			signalSlotId = signalRingTryAllocate();
		}

		// Deflection goes through the yoke filter. Blank is a gate: it is not filtered.
		coilX.setCutoff(kCoilHz, args.sampleRate);
		coilY.setCutoff(kCoilHz, args.sampleRate);
		const float xIn = std::clamp(voltage(DEFLECT_X_INPUT) / 5.f, -kSampleClamp, kSampleClamp);
		const float yIn = std::clamp(voltage(DEFLECT_Y_INPUT) / 5.f, -kSampleClamp, kSampleClamp);
		float auxiliary[kYokeAuxChannels] {};
		if (dcuActive) captureDcu(auxiliary);
		const bool capture = dcuActive && signalRingHasAux(signalSlotId);
		if (capture != dcuCapturing) signalRingClear(signalSlotId);
		dcuCapturing = scanProc.dcu.capture = capture;
		if (capture) {
			scanProc.requiresSignal = scanProc.requiresSignal || inputs[H_WIDTH_INPUT].isConnected()
				|| inputs[V_HEIGHT_INPUT].isConnected() || inputs[H_POS_INPUT].isConnected()
				|| inputs[V_POS_INPUT].isConnected() || inputs[DEPTH_INPUT].isConnected()
				|| inputs[INTENSITY_INPUT].isConnected() || (params[DCU_CUE_CV_PARAM].getValue() > 0.5f
					&& inputs[ANGLE_INPUT].isConnected());
		}
		const float blankCv = voltage(BLANK_INPUT);
		const bool blanked = dcuActive && scanProc.dcu.invertBlank
			? inputs[BLANK_INPUT].isConnected() && blankCv <= 3.f
			: blankCv > 1.f;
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
		if (capture) signalRingPushYokeAt(signalSlotId, samples, auxiliary, args.frame);
		else signalRingPushAt(signalSlotId, samples, args.frame);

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

		if (active || selfPatch) {
			videoBusPublishScanProcessor(outputBusId, inputBusId, scanProc);
		}
		else if (hasCable && inputBusId > 0) {
			videoBusPublishWaitingProcessor(outputBusId, inputBusId);
		}
		else {
			videoBusClear(outputBusId);
		}

		outputs[VIDEO_BUS_OUTPUT].setVoltage(videoBus.voltage());
		outputs[VIDEO_BUS_2_OUTPUT].setVoltage(videoBus.voltage());
		lights[SIGNAL_LIGHT].setBrightnessSmooth(active ? 1.f : 0.f, args.sampleTime);
	}

	// Old patches and presets have no menu controls. Rack only restores
	// parameter IDs listed in the file, so supply default DCU settings first.
	void paramsFromJson(json_t* rootJ) override {
		for (int id = DCU_MODE_PARAM; id < PARAMS_LEN; ++id)
			params[id].setValue(getParamQuantity(id)->getDefaultValue());
		Module::paramsFromJson(rootJ);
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

	void appendContextMenu(ui::Menu* menu) override {
		auto* scan = static_cast<ScanProcessor*>(module);
		if (!scan) return;
		using S = ScanProcessor;
		menu->addChild(new MenuSeparator);
		menu->addChild(createSubmenuItem("Display Control Unit", "", [scan](ui::Menu* dcu) {
			auto slider = [scan](ui::Menu* parent, int id) {
				auto* item = new ui::Slider;
				item->quantity = scan->getParamQuantity(id);
				item->box.size.x = 230.f;
				parent->addChild(item);
			};
			auto toggle = [scan](ui::Menu* parent, int id) {
				auto* q = scan->getParamQuantity(id);
				parent->addChild(createBoolMenuItem(q->name, "", [q] { return q->getValue() > 0.5f; },
					[q](bool enabled) { q->setValue(enabled ? 1.f : 0.f); }));
			};
			auto* mode = scan->getParamQuantity(S::DCU_MODE_PARAM);
			const char* names[] = {"Off (legacy)", "A only", "Top / bottom split", "Alternate lines"};
			for (int i = 0; i < 4; ++i) {
				dcu->addChild(createCheckMenuItem(names[i], "", [=] { return mode->getValue() == i; },
					[=] { mode->setValue(i); }));
			}
			slider(dcu, S::DCU_SPLIT_PARAM);
			dcu->addChild(createSubmenuItem("Group A", "", [=](ui::Menu* a) {
				for (int id : {S::H_WIDTH_PARAM, S::V_HEIGHT_PARAM, S::DCU_A_HEIGHT_PARAM,
						S::H_POS_PARAM, S::V_POS_PARAM, S::DCU_A_ZOOM_PARAM, S::INTENSITY_PARAM,
						S::DCU_A_CENTER_X_PARAM, S::DCU_A_CENTER_Y_PARAM, S::DCU_A_PHASE_PARAM})
					slider(a, id);
			}));
			dcu->addChild(createSubmenuItem("Group B", "", [=](ui::Menu* b) {
				for (int id = S::DCU_B_WIDTH_PARAM; id <= S::DCU_B_PHASE_PARAM; ++id) slider(b, id);
			}));
			dcu->addChild(createSubmenuItem("Cue", "", [=](ui::Menu* cue) {
				auto* value = scan->getParamQuantity(S::DCU_CUE_PARAM);
				auto* cueCv = scan->getParamQuantity(S::DCU_CUE_CV_PARAM);
				auto preview = [=](float endpoint) {
					cueCv->setValue(0.f);
					value->setValue(endpoint);
				};
				cue->addChild(createMenuItem("Preview 0% (manual)", "", [=] { preview(0.f); }));
				cue->addChild(createMenuItem("Preview 100% (manual)", "", [=] { preview(1.f); }));
				slider(cue, S::DCU_CUE_PARAM);
				toggle(cue, S::DCU_CUE_CV_PARAM);
				toggle(cue, S::DCU_CUE_INDEPENDENT_PARAM);
				cue->addChild(createSubmenuItem("Group A end offsets", "", [=](ui::Menu* offsets) {
					for (int id = S::DCU_A_END_WIDTH_PARAM; id <= S::DCU_A_END_PHASE_PARAM; ++id) slider(offsets, id);
				}));
				cue->addChild(createSubmenuItem("Group B end offsets", "", [=](ui::Menu* offsets) {
					for (int id = S::DCU_B_END_WIDTH_PARAM; id <= S::DCU_B_END_PHASE_PARAM; ++id) slider(offsets, id);
				}));
			}));
			toggle(dcu, S::DCU_RESCAN_PARAM);
			slider(dcu, S::DCU_PEDESTAL_PARAM);
			slider(dcu, S::DCU_COMPENSATION_PARAM);
			toggle(dcu, S::DCU_INVERT_BLANK_PARAM);
		}));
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
