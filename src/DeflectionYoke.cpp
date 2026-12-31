#include "plugin.hpp"
#include "video_clock.hpp"
#include "panel_style.hpp"
#include "hz_param.hpp"
#include "signal_ring.hpp"
#include "crt_beam.hpp"
#include "video_bus.hpp"
#include "deflection_yoke_math.hpp"
#include "slow_param.hpp"
#include "rotator_spin_quantity.hpp"
#include "panel_items.hpp"
#include "deflection_yoke_layout.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>

namespace {
// Full-scale deflection (+/-5 V) moves the beam half a picture width or height
// at unity zoom and before winding effects.
constexpr float kDeflectFullScale = 0.5f;
constexpr float kSampleClamp = 2.f;  // +/-10 V is already well past full scale

// The zoom oscillator is a slow modulator. The three coil oscillators (H, V and S) use the 0.1 Hz to
// 20 kHz mapping in deflection_yoke_math.hpp.
constexpr float kZoomMinHz = 0.01f;
constexpr float kZoomMaxHz = 20.f;

// Yoke cutoff for the coil signals (the coil's inductance rolls off high tones).
constexpr float kCoilMinHz = 500.f;
constexpr float kCoilMaxHz = 8000.f;
constexpr float kCoilDefaultHz = 3000.f;

// A fresh module's coil oscillators run at the field rate, 60000/1001 Hz (59.94006), which the video clock
// (src/video_clock.hpp) makes hold the pattern exactly still. It was 60 Hz, which crept once in about 17 s.
// Only the default of a new module: a patch stores its own knob values and loads unchanged.
constexpr float kHomeHz = static_cast<float>(vclock::kDefaultFieldRateHz);

// Everything that changes slowly (knob-derived rates, LINES, SPOT, PERSIST, GLOW, CURL, TWIST, SIZE, FLIP,
// the COIL cutoff) is refreshed, and the node on the video bus is republished, every this many samples:
// 0.7 ms at 48 kHz, far finer than a video frame. Audio-rate paths (sources, V/OCT, amounts, DEPTH,
// phases) run every sample.
constexpr uint32_t kControlDivision = 32;

// A coil RATE knob stores 0..kRateTop and shows Hz. The shared ExpHzParamQuantity clamps its knob to 0..1
// (8 kHz), so this one maps through the unclamped helper in deflection_yoke_math.hpp.
struct DeflectionYokeRateQuantity : ExpHzParamQuantity {
	float getDisplayValue() override {
		return deflection_yoke::rateHzFromKnob(getValue());
	}

	void setDisplayValue(float displayValue) override {
		setValue(deflection_yoke::rateKnobFromHz(displayValue));
	}
};
}

struct DeflectionYoke : Module {
	// Ids are saved in patches: new ones go at the end, existing ones never move. The X_ and Y_ ids are the
	// H and V coils (the panel says H and V).
	enum ParamId {
		X_BEND_PARAM,     // H coil amount (-1..1)
		Y_BEND_PARAM,     // V coil amount (-1..1)
		DEPTH_PARAM,      // master depth of the three coils (0..1)
		RATE_PARAM,       // H coil oscillator, exponential Hz
		PHASE_PARAM,      // oscillator phase offset, all oscillators
		LINE_CURL_PARAM,  // static line bow
		TWIST_PARAM,      // static twist
		FLIP_H_PARAM,
		FLIP_V_PARAM,
		Y_RATE_PARAM,     // V coil oscillator, exponential Hz
		FINE_PARAM,       // fine detune of the H, V and S oscillators, +/-50 cents
		ZOOM_PARAM,       // zoom amount (-1..1): zoom = 1 + 2 x amount x signal, clamped to 0.02..4
		Z_RATE_PARAM,     // zoom oscillator, exponential Hz
		EDGE_PARAM,       // 0 clamp, 1 wrap, 2 black
		LINES_PARAM,      // visible scanlines per field, 120..600 (NTSC line rate; the field rate follows)
		SPOT_PARAM,       // spot size across the line, in units of the scanline pitch
		COIL_PARAM,       // yoke cutoff, exponential Hz: the coil lowpass
		PERSIST_PARAM,    // phosphor persistence, 0..1
		GLOW_PARAM,       // glow (bloom) amount, 0..2
		S_BEND_PARAM,     // S coil amount (-1..1)
		S_RATE_PARAM,     // S coil oscillator, exponential Hz
		H_SIZE_PARAM,     // size of the normal horizontal scan (0..1); 0 collapses it to a vertical line
		V_SIZE_PARAM,     // size of the normal vertical scan (0..1); 0 collapses it to a horizontal line
		X_WAVE_PARAM,     // H coil waveform: 0 sine, 1 triangle, 2 square, 3 DC
		Y_WAVE_PARAM,     // V coil waveform
		S_WAVE_PARAM,     // S coil waveform
		Y_PHASE_PARAM,    // V coil phase against the H coil, -0.5..0.5 cycles (0 keeps the quarter-cycle lead)
		S_PHASE_PARAM,    // S coil phase, -0.5..0.5 cycles
		// 2.7.0. Axis order matches the signal channels, with zoom before S.
		H_REF_PARAM, V_REF_PARAM, Z_REF_PARAM, S_REF_PARAM,
		H_RATIO_PARAM, V_RATIO_PARAM, Z_RATIO_PARAM, S_RATIO_PARAM,
		H_DRIFT_PARAM, V_DRIFT_PARAM, Z_DRIFT_PARAM, S_DRIFT_PARAM,
		DETAIL_PARAM, SLOW_PARAM, X_MOD_PARAM, Y_MOD_PARAM,
		RESPONSE_PARAM, RESONANCE_PARAM, SATURATION_PARAM, COUPLING_PARAM, HYSTERESIS_PARAM, ASYMMETRY_PARAM,
		RETRACE_PARAM, COMPENSATE_PARAM, SPOT_X_PARAM,
		R_SHIFT_PARAM, G_SHIFT_PARAM, B_SHIFT_PARAM,
		TIMED_PARAM, R_TIME_PARAM, G_TIME_PARAM, B_TIME_PARAM,
		SPIN_PARAM,
		PARAMS_LEN
	};
	enum InputId {
		VIDEO_BUS_INPUT,
		X_BEND_INPUT,     // H coil in: audio rate, +/-5 V full scale, replaces the oscillator
		Y_BEND_INPUT,     // V coil in
		DEPTH_INPUT,
		RATE_INPUT,       // H coil oscillator, 1 V/oct
		RESET_INPUT,
		ZOOM_INPUT,       // zoom in: audio rate, +/-5 V full scale, replaces the oscillator
		S_BEND_INPUT,     // S coil in
		Y_RATE_INPUT,     // V coil oscillator, 1 V/oct
		S_RATE_INPUT,     // S coil oscillator, 1 V/oct
		Z_RATE_INPUT,     // zoom oscillator, 1 V/oct
		X_AMOUNT_INPUT,   // coil amounts, +/-5 V = +/-1
		Y_AMOUNT_INPUT,
		S_AMOUNT_INPUT,
		FINE_INPUT,       // +/-5 V = +/-50 cents
		PHASE_INPUT,      // 5 V = one cycle
		Y_PHASE_INPUT,
		S_PHASE_INPUT,
		CURL_INPUT,       // +/-5 V = +/-1 (the total is limited to +/-3)
		TWIST_INPUT,
		H_SIZE_INPUT,     // +/-5 V = the knob's whole range
		V_SIZE_INPUT,
		LINES_INPUT,      // 5 V = one octave
		SPOT_INPUT,
		COIL_INPUT,       // 1 V/oct on the cutoff
		PERSIST_INPUT,
		GLOW_INPUT,
		FLIP_H_INPUT,     // gate: above 1 V inverts the switch
		FLIP_V_INPUT,
		X_MOD_INPUT, Y_MOD_INPUT, Z_INPUT, BLANK_INPUT,
		RESPONSE_INPUT, RESONANCE_INPUT, SATURATION_INPUT, COUPLING_INPUT, RETRACE_INPUT, COMPENSATE_INPUT,
		SPIN_INPUT, ANGLE_INPUT,
		INPUTS_LEN
	};
	enum OutputId {
		VIDEO_BUS_OUTPUT,
		OUTPUTS_LEN
	};
	enum LightId {
		SIGNAL_LIGHT,
		LIGHTS_LEN
	};

	std::atomic<int> sourceBus {1};
	std::atomic<bool> hasSignal {false};
	std::atomic<bool> reverseScan {false};
	std::atomic<bool> recoverField {false};
	std::atomic<bool> wideSCoil {false};
	dsp::SchmittTrigger resetTrigger;
	dsp::ClockDivider controlDivider;
	// One coil filter per coil channel (H, V and S), so each has its own state.
	crt::CoilFilter coilX;
	crt::CoilFilter coilY;
	crt::CoilFilter coilS;
	// Oscillator phases, 0..1. The phase offsets (PHASE, Y PHASE, S PHASE) are added when a sample is computed.
	double xPhase = 0.0;
	double yPhase = 0.0;
	double zPhase = 0.0;
	double sPhase = 0.0;
	double spinPhase = 0.0;
	int signalSlotId = 0;
	VideoBusOwner videoBus;

	// Control-rate state, refreshed every kControlDivision samples (and at once after load or a sample
	// rate change). The knob rates are cached in Hz so the audio path needs no pow() for a knob.
	bool refreshNow = true;
	float xKnobHz = kHomeHz;
	float yKnobHz = kHomeHz;
	float sKnobHz = kHomeHz;
	float zKnobHz = 1.f;
	float fineKnobRatio = 1.f;
	DeflectionYokeParams wobble;
	vclock::Clock scanClock;
	yoke_drive::Motion motion[4];
	bool lastActive = false;
	bool lastWaiting = false;
	int64_t lastDetailedFrame = -1;
	int lastInputBusId = 0;
	int lastOutputBusId = 0;

	DeflectionYoke() {
		signalSlotId = signalRingAllocateYoke();
		controlDivider.setDivision(kControlDivision);
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);

		// A fresh module is set up to work at once: DEPTH 0.5, the H coil at 0.75 and all three coil
		// oscillators at the field rate. Saved patches store their own values, and the new params default to neutral
		// (the S coil and both SIZE knobs, which are 1, do nothing), so old patches sound as they did.
		configParam(X_BEND_PARAM, -1.f, 1.f, 0.75f, "H coil amount");
		configParam(Y_BEND_PARAM, -1.f, 1.f, 0.f, "V coil amount");
		configParam(S_BEND_PARAM, -1.f, 1.f, 0.f, "S coil amount");
		configParam(DEPTH_PARAM, 0.f, 1.f, 0.5f, "Depth");
		configRate(RATE_PARAM, "H coil rate");
		configRate(Y_RATE_PARAM, "V coil rate");
		configRate(S_RATE_PARAM, "S coil rate");
		configParam(FINE_PARAM, -1.f, 1.f, 0.f, "Fine tune", " ct", 0.f, 50.f);
		configParam(PHASE_PARAM, 0.f, 1.f, 0.f, "Phase (all oscillators)", " deg", 0.f, 360.f);
		configParam(Y_PHASE_PARAM, -0.5f, 0.5f, 0.f, "V coil phase offset", " deg", 0.f, 360.f);
		configParam(S_PHASE_PARAM, -0.5f, 0.5f, 0.f, "S coil phase", " deg", 0.f, 360.f);
		const std::vector<std::string> waves = {"Sine", "Triangle", "Square", "DC"};
		configSwitch(X_WAVE_PARAM, 0.f, 3.f, 0.f, "H coil wave", waves);
		configSwitch(Y_WAVE_PARAM, 0.f, 3.f, 0.f, "V coil wave", waves);
		configSwitch(S_WAVE_PARAM, 0.f, 3.f, 0.f, "S coil wave", waves);
		configParam(H_SIZE_PARAM, 0.f, 1.f, 1.f, "H size", "%", 0.f, 100.f);
		configParam(V_SIZE_PARAM, 0.f, 1.f, 1.f, "V size", "%", 0.f, 100.f);
		configParam(ZOOM_PARAM, -1.f, 1.f, 0.f, "Zoom amount");
		auto* zRate = configParam<ExpHzParamQuantity>(Z_RATE_PARAM, 0.f, 1.f, normalizedFromExpHz(0.5f, kZoomMinHz, kZoomMaxHz), "Zoom oscillator rate");
		zRate->minHz = kZoomMinHz;
		zRate->maxHz = kZoomMaxHz;
		configParam(LINE_CURL_PARAM, -1.f, 1.f, 0.f, "Line curl");
		configParam(TWIST_PARAM, -1.f, 1.f, 0.f, "Twist");
		configSwitch(FLIP_H_PARAM, 0.f, 1.f, 0.f, "Flip horizontal", {"Off", "On"});
		configSwitch(FLIP_V_PARAM, 0.f, 1.f, 0.f, "Flip vertical", {"Off", "On"});
		// Black is the default for new modules. Saved patches keep the value they were saved with.
		configSwitch(EDGE_PARAM, 0.f, 2.f, 2.f, "Edge", {"Clamp", "Wrap", "Black"});
		configParam(LINES_PARAM, static_cast<float>(crt::kMinLines), static_cast<float>(crt::kMaxLines), static_cast<float>(crt::kDefaultLines), "Scanlines", " lines");
		configParam(SPOT_PARAM, 0.1f, 0.6f, 0.20f, "Spot size (fraction of line pitch)");
		auto* coil = configParam<ExpHzParamQuantity>(COIL_PARAM, 0.f, 1.f, normalizedFromExpHz(kCoilDefaultHz, kCoilMinHz, kCoilMaxHz), "Coil cutoff");
		coil->minHz = kCoilMinHz;
		coil->maxHz = kCoilMaxHz;
		configParam(PERSIST_PARAM, 0.f, 1.f, 0.35f, "Persistence");
		configParam(GLOW_PARAM, 0.f, 2.f, 0.4f, "Glow");

		const char* names[] = {"H", "V", "Z", "S"};
		std::vector<std::string> ratios;
		for (int i = -15; i <= 15; ++i)
			ratios.push_back((i < 0 ? "/" : "x") + std::to_string(1 + std::abs(i)));
		for (int i = 0; i < 4; ++i) {
			const std::string axis(names[i]);
			const std::string name = i == 2 ? "Zoom" : axis + " coil";
			configSwitch(H_REF_PARAM + i, 0.f, 2.f, 0.f, name + " reference",
				{axis + " FREE", axis + " FIELD", axis + " LINE"})->description =
				"FREE uses RATE. FIELD follows the picture clock. LINE follows the horizontal sweep. A cable in the source jack replaces the oscillator.";
			configSwitch(H_RATIO_PARAM + i, -15.f, 15.f, 0.f, name + " clock ratio", ratios)->description =
				"Divide or multiply the field or line rate. Ignored in FREE.";
			configParam(H_DRIFT_PARAM + i, -2.f, 2.f, 0.f, name + " drift", " Hz")->description =
				"Adds up to 2 Hz after pitch and fine tune. Centre holds the selected rate.";
		}
		configSwitch(DETAIL_PARAM, 0.f, 1.f, 0.f, "Free oscillator resolution", {"AUTO", "HI RES"})->description =
			"HI RES samples phase at 256 steps per line. Clock lock and coil shaping enable this automatically. Cables stay at Rack rate.";
		configSlow(this, SLOW_PARAM);
		configParam(X_MOD_PARAM, -1.f, 1.f, 0.f, "X picture displacement", " widths");
		configParam(Y_MOD_PARAM, -1.f, 1.f, 0.f, "Y picture displacement", " heights");
		configParam(RESPONSE_PARAM, 0.f, 1.f, 1.f, "Coil filter mix")->description = "0 bypasses the winding low-pass and its resonance. 1 applies both fully.";
		configParam(RESONANCE_PARAM, 0.f, 1.f, 0.f, "Coil resonance")->description = "Ringing near the COIL cutoff.";
		configParam(SATURATION_PARAM, 0.f, 1.f, 0.f, "Coil saturation")->description =
			"Rounds peaks and increases small-signal gain. At full SAT the gain near zero approaches 5x.";
		configParam(COUPLING_PARAM, -1.f, 1.f, 0.f, "Coupling between H and V");
		configParam(HYSTERESIS_PARAM, 0.f, 1.f, 0.f, "Coil hysteresis")->description = "How far a drive must reverse before the coil follows.";
		configParam(ASYMMETRY_PARAM, -1.f, 1.f, 0.f, "Coil asymmetry");
		configParam(RETRACE_PARAM, 0.f, 1.f, 0.f, "Visible retrace")->description = "Light on the return from the end of each line to the next start. It tiles with EDGE set to Wrap.";
		configParam(COMPENSATE_PARAM, 0.f, 1.f, 1.f, "Collapse compensation")->description = "Turn down for a hotter beam when the raster collapses.";
		configParam(SPOT_X_PARAM, 0.f, 1.5f, 0.f, "Horizontal spot size", " pitches")->description =
			"Horizontal Gaussian spread in scanline pitches, capped at 8 pixels.";
		configSwitch(TIMED_PARAM, 0.f, 1.f, 0.f, "Phosphor timebase", {"FRAME", "TIMED"})->description =
			"FRAME retains the original decay per render. TIMED uses elapsed audio time and the RGB decay controls.";
		for (int c = 0; c < 3; ++c) {
			const std::string colour = c == 0 ? "Red" : c == 1 ? "Green" : "Blue";
			configParam(R_SHIFT_PARAM + c, -0.03f, 0.03f, 0.f, colour + " convergence", "%", 0.f, 100.f);
			configParam(R_TIME_PARAM + c, -2.f, 2.f, 0.f, colour + " decay in TIMED", "x", 2.f);
		}

		describeParam(X_BEND_PARAM, "How hard the H coil pushes the beam sideways. Negative reverses the push.");
		describeParam(Y_BEND_PARAM, "How hard the V coil pushes the beam up and down. Negative reverses the push.");
		describeParam(S_BEND_PARAM, "How far the S coil turns the picture's deflection about the screen centre. The angle follows the coil signal, so lines bend into an S.");
		describeParam(DEPTH_PARAM, "Master level of the three coils. Also scales line curl and twist.");
		describeParam(RATE_PARAM, "H coil FREE oscillator rate, 0.1 Hz to 20 kHz. 30, 60 and 90 Hz sit near multiples of the field rate and hold almost still.");
		describeParam(Y_RATE_PARAM, "V coil FREE oscillator rate, 0.1 Hz to 20 kHz.");
		describeParam(S_RATE_PARAM, "S coil FREE oscillator rate, 0.1 Hz to 20 kHz.");
		describeParam(FINE_PARAM, "Detunes the H, V and S coil rates together, up to 50 cents either way.");
		describeParam(PHASE_PARAM, "Phase offset added to the H, V, S and zoom oscillators.");
		describeParam(Y_PHASE_PARAM, "Offset from V's built-in +90° lead. At equal rates, 0° gives quadrature and −90° puts H and V in phase.");
		describeParam(S_PHASE_PARAM, "Shifts the S coil oscillator.");
		const char* waveText = "Oscillator waveform. DC holds the coil steady: it shifts the raster, or turns it by a fixed angle for the S coil. A cable in the jack below replaces the oscillator.";
		describeParam(X_WAVE_PARAM, waveText);
		describeParam(Y_WAVE_PARAM, waveText);
		describeParam(S_WAVE_PARAM, waveText);
		describeParam(H_SIZE_PARAM, "Size of the normal horizontal scan. Turned down, the raster collapses to a vertical line while the coils keep working on it.");
		describeParam(V_SIZE_PARAM, "Size of the normal vertical scan. Turned down, the raster collapses to a horizontal line while the coils keep working on it.");
		describeParam(ZOOM_PARAM, "How far the zoom oscillator scales the picture.");
		describeParam(Z_RATE_PARAM, "Zoom FREE oscillator rate, 0.01 to 20 Hz.");
		describeParam(LINE_CURL_PARAM, "Bows the scanlines. Scaled by Depth.");
		describeParam(TWIST_PARAM, "Twists the picture about its centre. Scaled by Depth.");
		describeParam(EDGE_PARAM, "What shows past the picture border: its edge pixels stretched (Clamp), the picture repeated (Wrap) or black.");
		describeParam(LINES_PARAM, "Scanlines per field, 120 to 600. The field rate follows the line count.");
		describeParam(SPOT_PARAM, "Width of the beam spot as a fraction of the line spacing.");
		describeParam(COIL_PARAM, "Cutoff of the filter on the coil signals, 500 Hz to 8 kHz. Lower values round off fast bends.");
		describeParam(PERSIST_PARAM, "How long the trail of earlier fields lasts.");
		describeParam(GLOW_PARAM, "Bloom around bright areas.");

		configParam<RotatorSpinQuantity>(SPIN_PARAM, -1.f, 1.f, 0.f, "Spin", " turns/s")->description =
			"Turns the whole raster about its centre. Positive rates turn counterclockwise. Zero holds the current angle.";
		configInput(VIDEO_BUS_INPUT, "Video bus token");
		configInput(X_BEND_INPUT, "H coil in (audio rate)");
		configInput(Y_BEND_INPUT, "V coil in (audio rate)");
		configInput(S_BEND_INPUT, "S coil in (audio rate)");
		configInput(DEPTH_INPUT, "Depth CV");
		configInput(RATE_INPUT, "H coil rate (1 V/oct)");
		configInput(Y_RATE_INPUT, "V coil rate (1 V/oct)");
		configInput(S_RATE_INPUT, "S coil rate (1 V/oct)");
		configInput(Z_RATE_INPUT, "Zoom rate (1 V/oct)");
		configInput(RESET_INPUT, "Phase reset");
		configInput(ZOOM_INPUT, "Zoom in (audio rate)");
		configInput(X_AMOUNT_INPUT, "H coil amount CV");
		configInput(Y_AMOUNT_INPUT, "V coil amount CV");
		configInput(S_AMOUNT_INPUT, "S coil amount CV");
		configInput(FINE_INPUT, "Fine tune CV");
		configInput(PHASE_INPUT, "Phase CV (all oscillators)");
		configInput(Y_PHASE_INPUT, "V coil phase CV");
		configInput(S_PHASE_INPUT, "S coil phase CV");
		configInput(CURL_INPUT, "Line curl CV");
		configInput(TWIST_INPUT, "Twist CV");
		configInput(H_SIZE_INPUT, "H size CV");
		configInput(V_SIZE_INPUT, "V size CV");
		configInput(LINES_INPUT, "Scanlines CV (5 V per octave)");
		configInput(SPOT_INPUT, "Spot size CV");
		configInput(COIL_INPUT, "Coil cutoff CV (1 V/oct)");
		configInput(PERSIST_INPUT, "Persistence CV");
		configInput(GLOW_INPUT, "Glow CV");
		configInput(FLIP_H_INPUT, "Flip horizontal gate");
		configInput(FLIP_V_INPUT, "Flip vertical gate");
		configInput(X_MOD_INPUT, "X modulation picture (mid-grey is neutral)");
		configInput(Y_MOD_INPUT, "Y modulation picture (mid-grey is neutral)");
		configInput(Z_INPUT, "Beam Z, audio rate (-5 V off, 0 V unchanged, +5 V double)");
		configInput(BLANK_INPUT, "Beam blanking gate (above 1 V)");
		configInput(RESPONSE_INPUT, "Coil filter mix CV");
		configInput(RESONANCE_INPUT, "Resonance CV");
		configInput(SATURATION_INPUT, "Saturation CV");
		configInput(COUPLING_INPUT, "Coupling CV");
		configInput(RETRACE_INPUT, "Retrace CV");
		configInput(COMPENSATE_INPUT, "Collapse compensation CV");
		configInput(SPIN_INPUT, "Spin CV")->description =
			"Adds to the Spin knob. Positive voltage turns counterclockwise at zero knob setting. 5 V is full scale.";
		configInput(ANGLE_INPUT, "Angle")->description =
			"Adds a fixed angle. 10 V is one turn, and positive voltage turns counterclockwise.";
		configOutput(VIDEO_BUS_OUTPUT, "Video bus token");

		describeInput(X_BEND_INPUT, "Audio-rate signal for the H coil, +/-5 V full scale. A cable here replaces the oscillator.");
		describeInput(Y_BEND_INPUT, "Audio-rate signal for the V coil, +/-5 V full scale. A cable here replaces the oscillator.");
		describeInput(S_BEND_INPUT, "Audio-rate signal for the S coil, +/-5 V full scale. A cable here replaces the oscillator.");
		describeInput(ZOOM_INPUT, "Audio-rate signal for the zoom, +/-5 V full scale. A cable here replaces the zoom oscillator.");
		describeInput(DEPTH_INPUT, "0.1 per volt, added to the Depth knob.");
		describeInput(X_AMOUNT_INPUT, "+/-5 V sweeps the amount from -1 to 1, added to the knob.");
		describeInput(Y_AMOUNT_INPUT, "+/-5 V sweeps the amount from -1 to 1, added to the knob.");
		describeInput(S_AMOUNT_INPUT, "+/-5 V sweeps the amount from -1 to 1, added to the knob.");
		describeInput(FINE_INPUT, "+/-5 V is the knob's full +/-50 cents.");
		describeInput(PHASE_INPUT, "5 V is one cycle, added to the knob.");
		describeInput(Y_PHASE_INPUT, "5 V is one cycle, added to the knob.");
		describeInput(S_PHASE_INPUT, "5 V is one cycle, added to the knob.");
		describeInput(CURL_INPUT, "+/-5 V is +/-1, added to the knob. The total is limited to +/-3.");
		describeInput(TWIST_INPUT, "+/-5 V is +/-1, added to the knob. The total is limited to +/-3.");
		describeInput(H_SIZE_INPUT, "+/-5 V sweeps the knob's whole range, added to the knob.");
		describeInput(V_SIZE_INPUT, "+/-5 V sweeps the knob's whole range, added to the knob.");
		describeInput(LINES_INPUT, "5 V doubles the line count, rounded to whole lines.");
		describeInput(SPOT_INPUT, "+/-5 V sweeps the knob's whole range, added to the knob.");
		describeInput(COIL_INPUT, "1 V per octave on the cutoff.");
		describeInput(PERSIST_INPUT, "+/-5 V sweeps the knob's whole range, added to the knob.");
		describeInput(GLOW_INPUT, "+/-5 V sweeps the knob's whole range, added to the knob.");
		describeInput(FLIP_H_INPUT, "Above 1 V inverts the Flip horizontal switch.");
		describeInput(FLIP_V_INPUT, "Above 1 V inverts the Flip vertical switch.");
	}

	~DeflectionYoke() override {
		signalRingRelease(signalSlotId);
	}

	void configRate(int paramId, const char* name) {
		auto* rate = configParam<DeflectionYokeRateQuantity>(paramId, 0.f, deflection_yoke::kRateTop, deflection_yoke::rateKnobFromHz(kHomeHz), name);
		rate->minHz = deflection_yoke::kRateMinHz;
		rate->maxHz = deflection_yoke::kRateMaxHz;
	}

	void describeParam(int paramId, const char* text) {
		paramQuantities[paramId]->description = text;
	}

	void describeInput(int portId, const char* text) {
		inputInfos[portId]->description = text;
	}

	void onSampleRateChange(const SampleRateChangeEvent& e) override {
		Module::onSampleRateChange(e);
		refreshNow = true;
	}

	// An input's voltage, 0 when nothing is patched. A non-finite voltage reads as 0, so no NaN gets into
	// a phase, a filter or the ring.
	float cv(int inputId) {
		Input& in = inputs[inputId];
		if (!in.isConnected()) {
			return 0.f;
		}
		const float volts = in.getVoltage();
		return std::isfinite(volts) ? volts : 0.f;
	}

	// An audio-rate cable as a coil source: +/-5 V is +/-1, limited to +/-kSampleClamp.
	float cable(int inputId) {
		return clamp(cv(inputId) / 5.f, -kSampleClamp, kSampleClamp);
	}

	// One coil's source: the cable if one is patched, else its oscillator at `phase` (cycles).
	float coilSource(int inputId, int waveParam, double phase) {
		if (inputs[inputId].isConnected()) {
			return cable(inputId);
		}
		return deflection_yoke::wave(static_cast<int>(std::lround(params[waveParam].getValue())), phase);
	}

	// One oscillator's frequency: the knob (and fine tune) in Hz, plus the 1 V/oct cable if patched.
	float oscillatorRate(float knobHz, int octaveInputId, float sampleRate, int oscillator) {
		if (inputs[octaveInputId].isConnected()) {
			knobHz *= deflection_yoke::octaveRatio(cv(octaveInputId));
		}
		const auto& o = wobble.drive.osc[oscillator];
		return deflection_yoke::oscillatorHz(knobHz + (o.reference == yoke_drive::Free ? o.drift : 0.f), sampleRate);
	}

	// The slow controls. Runs every kControlDivision samples, and at once after load or a sample rate change.
	void refreshControls(float sampleRate) {
		refreshNow = false;
		xKnobHz = deflection_yoke::rateHzFromKnob(params[RATE_PARAM].getValue());
		yKnobHz = deflection_yoke::rateHzFromKnob(params[Y_RATE_PARAM].getValue());
		sKnobHz = deflection_yoke::rateHzFromKnob(params[S_RATE_PARAM].getValue());
		zKnobHz = expHzFromNormalized(params[Z_RATE_PARAM].getValue(), kZoomMinHz, kZoomMaxHz);
		fineKnobRatio = deflection_yoke::fineRatio(params[FINE_PARAM].getValue(), 0.f);

		// The yoke cutoff is shared by the three coil channels.
		const float coilKnobHz = expHzFromNormalized(params[COIL_PARAM].getValue(), kCoilMinHz, kCoilMaxHz);
		const float cutoff = deflection_yoke::coilCutoffWithCv(coilKnobHz, cv(COIL_INPUT), sampleRate);
		coilX.setCutoff(cutoff, sampleRate);
		coilY.setCutoff(cutoff, sampleRate);
		coilS.setCutoff(cutoff, sampleRate);
		signalRingSetSampleRate(signalSlotId, sampleRate);

		wobble.lineCurl = deflection_yoke::shapeWithCv(params[LINE_CURL_PARAM].getValue(), cv(CURL_INPUT));
		wobble.twist = deflection_yoke::shapeWithCv(params[TWIST_PARAM].getValue(), cv(TWIST_INPUT));
		wobble.reverseScan = reverseScan.load(std::memory_order_relaxed);
		wobble.recoverField = recoverField.load(std::memory_order_relaxed);
		wobble.wideSCoil = wideSCoil.load(std::memory_order_relaxed);
		wobble.flipH = deflection_yoke::flipWithGate(params[FLIP_H_PARAM].getValue() > 0.5f, cv(FLIP_H_INPUT));
		wobble.flipV = deflection_yoke::flipWithGate(params[FLIP_V_PARAM].getValue() > 0.5f, cv(FLIP_V_INPUT));
		wobble.edge = static_cast<int>(clamp(std::round(params[EDGE_PARAM].getValue()), 0.f, 2.f));
		wobble.signalSlotId = signalSlotId;
		wobble.hasDriveBank = true;
		wobble.lines = deflection_yoke::linesWithCv(params[LINES_PARAM].getValue(), cv(LINES_INPUT), crt::kMinLines, crt::kMaxLines);
		wobble.spot = deflection_yoke::rangeWithCv(params[SPOT_PARAM].getValue(), cv(SPOT_INPUT), 0.1f, 0.6f);
		wobble.persist = deflection_yoke::rangeWithCv(params[PERSIST_PARAM].getValue(), cv(PERSIST_INPUT), 0.f, 1.f);
		wobble.glow = deflection_yoke::rangeWithCv(params[GLOW_PARAM].getValue(), cv(GLOW_INPUT), 0.f, 2.f);
		wobble.hSize = deflection_yoke::rangeWithCv(params[H_SIZE_PARAM].getValue(), cv(H_SIZE_INPUT), 0.f, 1.f);
		wobble.vSize = deflection_yoke::rangeWithCv(params[V_SIZE_PARAM].getValue(), cv(V_SIZE_INPUT), 0.f, 1.f);
		wobble.slow = vclock::slowFromStep(params[SLOW_PARAM].getValue());
		scanClock = vclock::Clock(sampleRate, wobble.lines, wobble.slow);
		auto& drive = wobble.drive;
		drive.cutoff = cutoff;
		drive.beamInput = inputs[Z_INPUT].isConnected() || inputs[BLANK_INPUT].isConnected();
		drive.highResolution = params[DETAIL_PARAM].getValue() >= 0.5f;
		constexpr int source[4] = {X_BEND_INPUT, Y_BEND_INPUT, ZOOM_INPUT, S_BEND_INPUT};
		constexpr int wave[4] = {X_WAVE_PARAM, Y_WAVE_PARAM, -1, S_WAVE_PARAM};
		for (int i = 0; i < 4; ++i) {
			auto& o = drive.osc[i];
			o.reference = static_cast<int>(std::lround(params[H_REF_PARAM + i].getValue()));
			o.step = static_cast<int>(std::lround(params[H_RATIO_PARAM + i].getValue()));
			o.drift = params[H_DRIFT_PARAM + i].getValue();
			o.external = inputs[source[i]].isConnected();
			o.wave = wave[i] < 0 ? 0 : static_cast<int>(std::lround(params[wave[i]].getValue()));
			o.hz = yoke_drive::ratio(o.step) * (o.reference == yoke_drive::Line
				? 1.0 / scanClock.lineSeconds() : scanClock.fieldRateHz());
		}
		auto adjusted = [&](int id, int input) { return clamp(params[id].getValue() + 0.2f * cv(input), 0.f, 1.f); };
		drive.response = adjusted(RESPONSE_PARAM, RESPONSE_INPUT);
		drive.resonance = adjusted(RESONANCE_PARAM, RESONANCE_INPUT);
		drive.saturation = adjusted(SATURATION_PARAM, SATURATION_INPUT);
		drive.coupling = deflection_yoke::amountWithCv(params[COUPLING_PARAM].getValue(), cv(COUPLING_INPUT));
		drive.hysteresis = params[HYSTERESIS_PARAM].getValue();
		drive.asymmetry = params[ASYMMETRY_PARAM].getValue();
		wobble.retrace = adjusted(RETRACE_PARAM, RETRACE_INPUT);
		wobble.compensation = adjusted(COMPENSATE_PARAM, COMPENSATE_INPUT);
		wobble.beam.spotX = params[SPOT_X_PARAM].getValue();
		wobble.beam.timed = params[TIMED_PARAM].getValue() >= 0.5f;
		for (int c = 0; c < 3; ++c) {
			wobble.beam.offset[c] = params[R_SHIFT_PARAM + c].getValue();
			wobble.beam.decay[c] = std::exp2(params[R_TIME_PARAM + c].getValue());
		}
		for (int a = 0; a < 2; ++a) {
			const int id = videoBusIdFromVoltage(cv(X_MOD_INPUT + a));
			wobble.modBus[a] = id == videoBus.id() ? 0 : id;
			wobble.modAmount[a] = params[X_MOD_PARAM + a].getValue();
		}
	}

	// Keep the extra drive products out of the original winding calculation.
	// Combining them changes the order of the float products under Rack's optimizer.
	void pushDrive(const float* samples, const ProcessArgs& args, bool reset, float fine, float depth,
			float xAmount, float yAmount, float sAmount, float zoomAmount,
			float phaseOffset, float yPhaseOffset, float sPhaseOffset) {
		// The original four channels stay unchanged. The side bank lets the renderer
		// reconstruct a carrier between audio samples and keeps Z and BLANK synchronous.
		float aux[kYokeAuxChannels] {};
		constexpr int pitchInput[4] = {RATE_INPUT, Y_RATE_INPUT, Z_RATE_INPUT, S_RATE_INPUT};
		constexpr int sources[4] = {X_BEND_INPUT, Y_BEND_INPUT, ZOOM_INPUT, S_BEND_INPUT};
		const double phases[4] = {xPhase, yPhase, zPhase, sPhase};
		const double offsets[4] = {phaseOffset, phaseOffset + 0.25 + yPhaseOffset, phaseOffset, phaseOffset + sPhaseOffset};
		for (int i = 0; i < 4; ++i) {
			auto o = wobble.drive.osc[i];
			o.external = inputs[sources[i]].isConnected();
			double pitch = i == 2 ? 1.0 : fine;
			if (o.reference != yoke_drive::Free && inputs[pitchInput[i]].isConnected())
				pitch *= deflection_yoke::octaveRatio(cv(pitchInput[i]));
			const float phase = motion[i].push(o, phases[i], offsets[i], pitch, reset, args.frame, scanClock);
			aux[i] = o.external ? cable(sources[i]) : phase;
			aux[10 + i] = o.encoding();
		}
		aux[4] = depth * xAmount * kDeflectFullScale;
		aux[5] = depth * yAmount * kDeflectFullScale;
		aux[6] = 2.f * zoomAmount;
		aux[7] = depth * sAmount;
		aux[8] = cable(Z_INPUT);
		aux[9] = cv(BLANK_INPUT) > 1.f ? 1.f : 0.f;
		signalRingPushYokeAt(signalSlotId, samples, aux, args.frame);
	}

	void process(const ProcessArgs& args) override {
		const bool hasCable = inputs[VIDEO_BUS_INPUT].isConnected();
		const int inputBusId = hasCable ? videoBusIdFromVoltage(inputs[VIDEO_BUS_INPUT].getVoltage()) : 1;
		const bool active = videoBusIsActive(inputBusId) && inputBusId != videoBus.id() && videoBus.id() > 0;
		const int outputBusId = videoBus.id();

		const bool reset = resetTrigger.process(cv(RESET_INPUT), 0.1f, 2.f);
		const bool resetSpin = reset && spinPhase != 0.0;
		if (reset) {
			spinPhase = 0.0;
			wobble.phaseResetFrame = args.frame;
			xPhase = 0.0;
			yPhase = 0.0;
			zPhase = 0.0;
			sPhase = 0.0;
		}

		const bool tick = controlDivider.process() || refreshNow;
		if (tick) {
			refreshControls(args.sampleRate);
		}

		// Oscillator frequencies. Fine detune is the same ratio on H, V and S, so circles stay circles.
		const float fine = inputs[FINE_INPUT].isConnected()
			? deflection_yoke::fineRatio(params[FINE_PARAM].getValue(), cv(FINE_INPUT))
			: fineKnobRatio;
		const float xHz = oscillatorRate(xKnobHz * fine, RATE_INPUT, args.sampleRate, 0);
		const float yHz = oscillatorRate(yKnobHz * fine, Y_RATE_INPUT, args.sampleRate, 1);
		const float sHz = oscillatorRate(sKnobHz * fine, S_RATE_INPUT, args.sampleRate, 3);
		const float zHz = oscillatorRate(zKnobHz, Z_RATE_INPUT, args.sampleRate, 2);
		xPhase += static_cast<double>(xHz) * args.sampleTime;
		yPhase += static_cast<double>(yHz) * args.sampleTime;
		sPhase += static_cast<double>(sHz) * args.sampleTime;
		zPhase += static_cast<double>(zHz) * args.sampleTime;
		xPhase -= std::floor(xPhase);
		yPhase -= std::floor(yPhase);
		sPhase -= std::floor(sPhase);
		zPhase -= std::floor(zPhase);

		const float phaseOffset = deflection_yoke::phaseWithCv(params[PHASE_PARAM].getValue(), cv(PHASE_INPUT));
		const float yPhaseOffset = deflection_yoke::phaseWithCv(params[Y_PHASE_PARAM].getValue(), cv(Y_PHASE_INPUT));
		const float sPhaseOffset = deflection_yoke::phaseWithCv(params[S_PHASE_PARAM].getValue(), cv(S_PHASE_INPUT));
		const float xSource = coilSource(X_BEND_INPUT, X_WAVE_PARAM, xPhase + phaseOffset);
		// V is a quarter cycle ahead of H when it runs on its own: H = sin, V = cos, so circles and spirals.
		const float ySource = coilSource(Y_BEND_INPUT, Y_WAVE_PARAM, yPhase + phaseOffset + 0.25 + yPhaseOffset);
		const float sSource = coilSource(S_BEND_INPUT, S_WAVE_PARAM, sPhase + phaseOffset + sPhaseOffset);
		const float zSource = inputs[ZOOM_INPUT].isConnected()
			? cable(ZOOM_INPUT)
			: deflection_yoke::wave(deflection_yoke::kWaveSine, zPhase + phaseOffset);

		const float depth = deflection_yoke::depthWithCv(params[DEPTH_PARAM].getValue(), cv(DEPTH_INPUT));
		const float xAmount = deflection_yoke::amountWithCv(params[X_BEND_PARAM].getValue(), cv(X_AMOUNT_INPUT));
		const float yAmount = deflection_yoke::amountWithCv(params[Y_BEND_PARAM].getValue(), cv(Y_AMOUNT_INPUT));
		const float sAmount = deflection_yoke::amountWithCv(params[S_BEND_PARAM].getValue(), cv(S_AMOUNT_INPUT));
		const float zoomAmount = clamp(params[ZOOM_PARAM].getValue(), -1.f, 1.f);

		// Coil and zoom signals for this sample, stored for the renderer's scan-time lookup. The coil
		// filters the three coil channels only. The zoom term is 1 + value, clamped by the renderer to
		// 0.02..4, so the raster can collapse to a point or overscan. The S channel is a turn: the renderer
		// scales it to radians.
		float samples[kSignalRingChannels] = {};
		samples[kDeflectionYokeDeflectX] = coilX.process(depth * xAmount * xSource * kDeflectFullScale);
		samples[kDeflectionYokeDeflectY] = coilY.process(depth * yAmount * ySource * kDeflectFullScale);
		samples[kDeflectionYokeZoom] = 2.f * zoomAmount * zSource;
		samples[kDeflectionYokeSCoil] = coilS.process(depth * sAmount * sSource);
		pushDrive(samples, args, reset, fine, depth, xAmount, yAmount, sAmount, zoomAmount, phaseOffset, yPhaseOffset, sPhaseOffset);
		sourceBus.store(inputBusId, std::memory_order_relaxed);
		hasSignal.store(active, std::memory_order_relaxed);

		// Integrate the rigid turn in audio time, slowed by the scan's SLOW factor.
		const float spinKnob = rotatorCv(params[SPIN_PARAM].getValue(), cv(SPIN_INPUT), 0.2f, -1.f, 1.f);
		if (!reset && spinKnob != 0.f) {
			spinPhase += rotatorSpinRate(spinKnob) * args.sampleTime / wobble.slow;
			spinPhase -= std::floor(spinPhase);
		}

		// Publish with the control-rate refresh, and at once when the bus wiring changes.
		const bool waiting = !active && hasCable && inputBusId > 0 && inputBusId != outputBusId;
		const bool wiringChanged = waiting != lastWaiting || active != lastActive || inputBusId != lastInputBusId || outputBusId != lastOutputBusId;
		if (tick || wiringChanged || resetSpin || (reset && wobble.recoverField)) {
			wobble.spinAngle = rotatorAngle(0.f, cv(ANGLE_INPUT), spinPhase, 0.0);
			wobble.depth = depth;
			wobble.drive.retainedDetail = false;
			if (wobble.drive.detailed()) lastDetailedFrame = args.frame;
			wobble.drive.retainedDetail = lastDetailedFrame >= 0 && args.frame >= lastDetailedFrame &&
				args.frame - lastDetailedFrame < 2.0 * scanClock.samplesPerField();
			if (active) {
				videoBusPublishDeflectionYoke(outputBusId, inputBusId, wobble);
			}
			else if (waiting) {
				videoBusPublishWaitingYoke(outputBusId, inputBusId);
			}
			else {
				videoBusClear(outputBusId);
			}
			lastActive = active;
			lastWaiting = waiting;
			lastInputBusId = inputBusId;
			lastOutputBusId = outputBusId;
		}

		outputs[VIDEO_BUS_OUTPUT].setVoltage(videoBus.voltage());
		lights[SIGNAL_LIGHT].setBrightnessSmooth(active ? 1.f : 0.f, args.sampleTime);
	}

	void onReset(const ResetEvent& e) override {
		Module::onReset(e);
		spinPhase = 0.0;
		reverseScan.store(false);
		recoverField.store(false);
		wideSCoil.store(false);
		refreshNow = true;
	}

	// Old patches and presets omit SPIN. Rack only restores parameter IDs listed in the file,
	// so restore SPIN to its default before applying saved parameters.
	void paramsFromJson(json_t* rootJ) override {
		params[SPIN_PARAM].setValue(getParamQuantity(SPIN_PARAM)->getDefaultValue());
		Module::paramsFromJson(rootJ);
	}

	// Also zero spinPhase when loading module JSON that has no data block at all.
	void fromJson(json_t* rootJ) override {
		spinPhase = 0.0;
		refreshNow = true;
		Module::fromJson(rootJ);
	}

	json_t* dataToJson() override {
		json_t* rootJ = json_object();
		json_object_set_new(rootJ, "reverseScan", json_boolean(reverseScan.load()));
		json_object_set_new(rootJ, "recoverField", json_boolean(recoverField.load()));
		json_object_set_new(rootJ, "wideSCoil", json_boolean(wideSCoil.load()));
		json_object_set_new(rootJ, "phase", json_real(xPhase));
		json_object_set_new(rootJ, "yPhase", json_real(yPhase));
		json_object_set_new(rootJ, "zPhase", json_real(zPhase));
		json_object_set_new(rootJ, "sPhase", json_real(sPhase));
		json_object_set_new(rootJ, "spinPhase", json_real(spinPhase));
		json_t* locked = json_array();
		for (const auto& m : motion) json_array_append_new(locked, json_real(m.offset));
		json_object_set_new(rootJ, "lockedOffsets", locked);
		saveVideoBusId(rootJ, videoBus);
		return rootJ;
	}

	void dataFromJson(json_t* rootJ) override {
		reverseScan.store(json_is_true(json_object_get(rootJ, "reverseScan")));
		recoverField.store(json_is_true(json_object_get(rootJ, "recoverField")));
		wideSCoil.store(json_is_true(json_object_get(rootJ, "wideSCoil")));
		if (json_t* phaseJ = json_object_get(rootJ, "phase")) {
			xPhase = json_number_value(phaseJ);
			xPhase -= std::floor(xPhase);
		}
		if (json_t* phaseJ = json_object_get(rootJ, "yPhase")) {
			yPhase = json_number_value(phaseJ);
			yPhase -= std::floor(yPhase);
		}
		if (json_t* phaseJ = json_object_get(rootJ, "zPhase")) {
			zPhase = json_number_value(phaseJ);
			zPhase -= std::floor(zPhase);
		}
		if (json_t* phaseJ = json_object_get(rootJ, "sPhase")) {
			sPhase = json_number_value(phaseJ);
			sPhase -= std::floor(sPhase);
		}

		const double savedSpinPhase = json_number_value(json_object_get(rootJ, "spinPhase"));
		spinPhase = std::isfinite(savedSpinPhase) ? savedSpinPhase - std::floor(savedSpinPhase) : 0.0;

		const json_t* locked = json_object_get(rootJ, "lockedOffsets");
		for (int i = 0; i < 4; ++i) {
			const double offset = json_number_value(json_array_get(locked, i));
			const int reference = static_cast<int>(std::lround(params[H_REF_PARAM + i].getValue()));
			motion[i].reference = reference;
			motion[i].offset = reference != yoke_drive::Free && std::isfinite(offset) ? std::fmod(offset, 256.0) : 0.0;
		}
		loadVideoBusId(rootJ, videoBus, "outputBusVoltage");
		refreshNow = true;
	}
};

// The 37 HP panel is split into three blocks by vertical rules at x = 50.8 and x = 101.6 in
// res/DeflectionYoke.svg (along with the header rule and band rules):
//   Left block (0..50.8 mm, in YOKE_LAYOUT): one column for each coil (H, V, S) and an ALL column
//   for shared settings. Rows 1–3 are amount, rate and wave/phase. Row 4 holds V and S phase,
//   SPIN (y = 109.7) with its CV jack (y = 120.6) separated from H COIL by a short horizontal rule
//   at y = 100.6, and RESET (y = 108.0) over ANGLE (y = 120.6) in the ALL column.
//   Middle block (50.8..101.6 mm, placed below): four titled bands for RASTER, SHAPE, TUBE and VIDEO.
//   Right extension (101.6..187.96 mm, in YOKE_LAYOUT): clock lock, X/Y picture modulation, coil
//   shaping and beam/phosphor controls.
// A jack under its knob that takes plain CV has no label (its tooltip names it). A jack that takes
// something else has one: V/OCT, IN, RESET, ANGLE and BUS IN.
struct DeflectionYokeWidget : ModuleWidget {
	// A knob or switch with its label above it. radiusMm is half the control's height (R_KNOB, R_SMALL,
	// R_SWITCH), which sets how far above the control the label sits.
	template <typename TControl>
	void addLabelledControl(Vec centreMm, const std::string& label, float radiusMm, int paramId) {
		rasterlab_panel::addKnobLabel(this, centreMm, label, radiusMm);
		addParam(createParamCentered<TControl>(mm2px(centreMm), module, paramId));
	}

	// An input jack, with a label above it unless label is empty.
	void addLabelledInput(Vec centreMm, const std::string& label, int inputId) {
		if (!label.empty()) {
			rasterlab_panel::addJackLabel(this, centreMm, label);
		}
		addInput(createInputCentered<PJ301MPort>(mm2px(centreMm), module, inputId));
	}

	DeflectionYokeWidget(DeflectionYoke* module) {
		using namespace rasterlab_panel;
		const float W = kYokePanelWidth;
		setModule(module);
		setPanel(createPanel(asset::plugin(pluginInstance, "res/DeflectionYoke.svg")));
		addPanelHeader(this, W, "01", "DEFLECTION YOKE", TITLE_MM, 3.f);
		PANEL_PLACE_ALL(YOKE_LAYOUT)
		quickenSlowKnob(this, DeflectionYoke::SLOW_PARAM);

		// ---- Middle block (50.8..101.6 mm): four bands, four columns ----
		const float c1 = 57.1f;
		const float c2 = 69.5f;
		const float c3 = 81.9f;
		const float c4 = 94.3f;
		const float bandX = 52.4f;	// left edge of the band titles

		// RASTER: the size of the scanned area and the mirror switches, each with a jack under it.
		const float rasterTitleY = 18.4f;
		const float rasterY = 28.14f;
		const float rasterJackY = 37.38f;
		addChild(createPanelTextAt(Vec(bandX, rasterTitleY), "RASTER", LABEL_MM, NVG_ALIGN_LEFT));
		addLabelledControl<RoundSmallBlackKnob>(Vec(c1, rasterY), "H SIZE", R_SMALL, DeflectionYoke::H_SIZE_PARAM);
		addLabelledInput(Vec(c1, rasterJackY), "", DeflectionYoke::H_SIZE_INPUT);
		addLabelledControl<RoundSmallBlackKnob>(Vec(c2, rasterY), "V SIZE", R_SMALL, DeflectionYoke::V_SIZE_PARAM);
		addLabelledInput(Vec(c2, rasterJackY), "", DeflectionYoke::V_SIZE_INPUT);
		addLabelledControl<CKSS>(Vec(c3, rasterY), "FLIP H", R_SMALL, DeflectionYoke::FLIP_H_PARAM);
		addLabelledInput(Vec(c3, rasterJackY), "", DeflectionYoke::FLIP_H_INPUT);
		addLabelledControl<CKSS>(Vec(c4, rasterY), "FLIP V", R_SMALL, DeflectionYoke::FLIP_V_PARAM);
		addLabelledInput(Vec(c4, rasterJackY), "", DeflectionYoke::FLIP_V_INPUT);

		// SHAPE: zoom with its own oscillator, then the line shape. The four jacks share one row.
		const float shapeTitleY = 44.14f;
		const float shapeY = 53.88f;
		const float shapeJackY = 66.5f;
		addChild(createPanelTextAt(Vec(bandX, shapeTitleY), "SHAPE", LABEL_MM, NVG_ALIGN_LEFT));
		addLabelledControl<RoundSmallBlackKnob>(Vec(c1, shapeY), "ZOOM", R_SMALL, DeflectionYoke::ZOOM_PARAM);
		addLabelledInput(Vec(c1, shapeJackY), "IN", DeflectionYoke::ZOOM_INPUT);
		addLabelledControl<RoundSmallBlackKnob>(Vec(c2, shapeY), "Z RATE", R_SMALL, DeflectionYoke::Z_RATE_PARAM);
		addLabelledInput(Vec(c2, shapeJackY), "V/OCT", DeflectionYoke::Z_RATE_INPUT);
		addLabelledControl<RoundSmallBlackKnob>(Vec(c3, shapeY), "CURL", R_SMALL, DeflectionYoke::LINE_CURL_PARAM);
		addLabelledInput(Vec(c3, shapeJackY), "", DeflectionYoke::CURL_INPUT);
		addLabelledControl<RoundSmallBlackKnob>(Vec(c4, shapeY), "TWIST", R_SMALL, DeflectionYoke::TWIST_PARAM);
		addLabelledInput(Vec(c4, shapeJackY), "", DeflectionYoke::TWIST_INPUT);

		// TUBE: spot size, yoke cutoff, phosphor trail and bloom.
		const float tubeTitleY = 72.82f;
		const float tubeY = 82.56f;
		const float tubeJackY = 91.8f;
		addChild(createPanelTextAt(Vec(bandX, tubeTitleY), "TUBE", LABEL_MM, NVG_ALIGN_LEFT));
		addLabelledControl<RoundSmallBlackKnob>(Vec(c1, tubeY), "SPOT", R_SMALL, DeflectionYoke::SPOT_PARAM);
		addLabelledInput(Vec(c1, tubeJackY), "", DeflectionYoke::SPOT_INPUT);
		addLabelledControl<RoundSmallBlackKnob>(Vec(c2, tubeY), "COIL", R_SMALL, DeflectionYoke::COIL_PARAM);
		addLabelledInput(Vec(c2, tubeJackY), "", DeflectionYoke::COIL_INPUT);
		addLabelledControl<RoundSmallBlackKnob>(Vec(c3, tubeY), "PERSIST", R_SMALL, DeflectionYoke::PERSIST_PARAM);
		addLabelledInput(Vec(c3, tubeJackY), "", DeflectionYoke::PERSIST_INPUT);
		addLabelledControl<RoundSmallBlackKnob>(Vec(c4, tubeY), "GLOW", R_SMALL, DeflectionYoke::GLOW_PARAM);
		addLabelledInput(Vec(c4, tubeJackY), "", DeflectionYoke::GLOW_INPUT);

		// VIDEO: scanline count, the edge rule, and the bus in and out. EDGE is a taller switch than the
		// knobs are, so it sits a little lower and its label stays on the row's line.
		const float videoTitleY = 98.56f;
		const float videoY = 108.3f;
		const float edgeY = 109.26f;
		const float sigY = 108.7f;
		const float videoJackY = 117.54f;
		addChild(createPanelTextAt(Vec(bandX, videoTitleY), "VIDEO", LABEL_MM, NVG_ALIGN_LEFT));
		addLabelledControl<RoundSmallBlackKnob>(Vec(c1, videoY), "LINES", R_SMALL, DeflectionYoke::LINES_PARAM);
		addLabelledInput(Vec(c1, videoJackY), "", DeflectionYoke::LINES_INPUT);
		addThreeWaySwitch(this, module, Vec(c2, edgeY), DeflectionYoke::EDGE_PARAM,
			"EDGE", {"CLAMP", "WRAP", "BLACK"}, 15.2f);
		addLabelledInput(Vec(c3, videoJackY), "BUS\nIN", DeflectionYoke::VIDEO_BUS_INPUT);
		addKnobLabel(this, Vec(c4, videoY), "SIG", R_SMALL);
		addChild(createLightCentered<MediumLight<GreenLight>>(mm2px(Vec(c4, sigY)), module, DeflectionYoke::SIGNAL_LIGHT));
		addPlatedOutput<PJ301MPort>(this, Vec(c4, videoJackY), "BUS", module, DeflectionYoke::VIDEO_BUS_OUTPUT);
	}

	void appendContextMenu(ui::Menu* menu) override {
		auto* yoke = dynamic_cast<DeflectionYoke*>(module);
		if (!yoke) return;
		menu->addChild(new MenuSeparator);
		auto addOption = [&](const char* label, std::atomic<bool> DeflectionYoke::*member) {
			menu->addChild(createCheckMenuItem(label, "", [=]() { return (yoke->*member).load(); },
				[=]() { auto& option = yoke->*member; option.store(!option.load()); }));
		};
		addOption("FLIP reverses scan direction", &DeflectionYoke::reverseScan);
		addOption("Recover previous field with persistence", &DeflectionYoke::recoverField);
		addOption("Wide S coil range (2×)", &DeflectionYoke::wideSCoil);
	}
};

Model* modelDeflectionYoke = createModel<DeflectionYoke, DeflectionYokeWidget>("DeflectionYoke");
