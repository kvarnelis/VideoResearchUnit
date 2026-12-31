#include "plugin.hpp"
#include "cv_param.hpp"
#include "panel_items.hpp"
#include "signal_frame.hpp"
#include "waveform_sampler_layout.hpp"

struct WaveformSampler : Module {
	enum ParamId { LENGTH_PARAM, CAPTURE_PARAM, AXIS_PARAM, EDGE_PARAM, INTERP_PARAM, CONTOUR_PARAM,
		SCALE_PARAM, PHASE_PARAM, GAIN_PARAM, OFFSET_PARAM, PARAMS_LEN };
	enum InputId { SIGNAL_INPUT, TRIG_INPUT, HOLD_INPUT, X_INPUT, Y_INPUT,
		LENGTH_CV, AXIS_CV, SCALE_CV, PHASE_CV, GAIN_CV, OFFSET_CV, INPUTS_LEN };
	enum OutputId { BUS_OUTPUT, CONTOUR_OUTPUT, OUTPUTS_LEN };

	struct AxisQuantity : SwitchQuantity {
		float getDisplayValue() override {
			return static_cast<float>(static_cast<WaveformSampler*>(module)->shownAxis.load(std::memory_order_relaxed));
		}
		std::string getDisplayValueString() override { return labels[static_cast<size_t>(getDisplayValue())]; }
	};

	WaveformBank bank;
	VideoBusOwner videoBus;
	VideoOutputTaps taps;
	std::atomic<int> shownAxis{0};
	dsp::SchmittTrigger trigger;
	bool holdHigh = false;
	bool zeroArmed = false;
	double waitedSeconds = 0.0;
	float sampleRate = 0.f;
	float lastLength = -1.f;
	int targetSamples = 0;
	bool loadingPreset = false;

	WaveformSampler() {
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, 0);
		configParam(LENGTH_PARAM, 0.f, 1.f, 0.5f, "Length", " ms", 400.f, 0.5f)->description =
			"Time per capture. The picture holds the previous capture until the new one fills. Limited to 32,768 samples.";
		configSwitch(CAPTURE_PARAM, 0.f, 2.f, 1.f, "Capture", {"Free", "Trig", "Hold"})->description =
			"Free records continuously. Trig records on a trigger or a rising zero crossing with TRIG open. Hold freezes the last capture.";
		configSwitch<AxisQuantity>(AXIS_PARAM, 0.f, 3.f, 0.f, "Axis", {"ACROSS", "DOWN", "RADIAL", "ANGLE"});
		configSwitch(EDGE_PARAM, 0.f, 2.f, 0.f, "Edge", {"Wrap", "Clamp", "Mirror"});
		configSwitch(INTERP_PARAM, 0.f, 1.f, 0.f, "Interpolation", {"Smooth", "Step"});
		configSwitch(CONTOUR_PARAM, 0.f, 2.f, 0.f, "Contour", {"Fill", "Line", "Signed"});
		configParam(SCALE_PARAM, -2.f, 3.f, 0.f, "Scale", "×", 2.f);
		configParam(PHASE_PARAM, -1.f, 1.f, 0.f, "Phase", " waveform widths");
		configParam(GAIN_PARAM, -2.f, 2.f, 0.5f, "Gain", "×");
		configParam(OFFSET_PARAM, -1.f, 1.f, 0.5f, "Offset");
		configInput(SIGNAL_INPUT, "Audio or CV")->description = "5 V supplies a waveform level of 1.";
		configInput(TRIG_INPUT, "Capture trigger")->description =
			"With this jack open, Trig uses rising zero crossings and also captures steady inputs after a short wait.";
		configInput(HOLD_INPUT, "Hold gate")->description = "While high, discards any unfinished capture and holds the last complete one.";
		configInput(X_INPUT, "X picture")->description = "Open jack uses position across the picture.";
		configInput(Y_INPUT, "Y picture")->description = "Open jack uses position down the picture.";
		configInput(LENGTH_CV, "Length CV (10 V spans the range)");
		configInput(AXIS_CV, "Axis CV (1 V moves one setting)");
		configInput(SCALE_CV, "Scale CV (2 V doubles the scale)");
		configInput(PHASE_CV, "Phase CV (5 V adds one waveform width)");
		configInput(GAIN_CV, "Gain CV (5 V adds 1)");
		configInput(OFFSET_CV, "Offset CV (5 V adds 1)");
		configOutput(BUS_OUTPUT, "Waveform")->description =
			"Signed waveform with gain and offset. Ordinary modules and the Display limit it to black through white.";
		configOutput(CONTOUR_OUTPUT, "Contour")->description = "The area under the waveform, its outline, or signed distance from it.";
	}

	float volts(int input) {
		return inputs[input].isConnected() ? waveform_sampler::finiteOrZero(inputs[input].getVoltage()) : 0.f;
	}

	float valueWithCv(int knob, int input, float perVolt, float minimum, float maximum) {
		const float base = waveform_sampler::finiteOrZero(params[knob].getValue());
		return rasterlab_cv::modulated(base, volts(input), 1.f, perVolt, minimum, maximum);
	}

	static int clampedSwitch(float value, int maximum) {
		return std::clamp(static_cast<int>(std::lround(waveform_sampler::finiteOrZero(value))), 0, maximum);
	}

	int effectiveAxis() {
		return clampedSwitch(valueWithCv(AXIS_PARAM, AXIS_CV, 1.f, 0.f, 3.f), 3);
	}

	void captureSample(const ProcessArgs& args) {
		const float length = valueWithCv(LENGTH_PARAM, LENGTH_CV, 0.1f, 0.f, 1.f);
		const float newRate = waveform_sampler::finiteOrZero(args.sampleRate) > 0.f ? args.sampleRate : 48000.f;
		const bool restart = bank.recording() && newRate != sampleRate;
		if (restart) bank.abort();
		if (length != lastLength || newRate != sampleRate) {
			targetSamples = waveform_sampler::captureSamples(length, newRate);
			lastLength = length;
			sampleRate = newRate;
		}

		const float sample = storeSignal(volts(SIGNAL_INPUT) * 0.2f);
		const bool edge = trigger.process(volts(TRIG_INPUT), 0.1f, 2.f);
		const float hold = volts(HOLD_INPUT);
		holdHigh = holdHigh ? hold >= 0.1f : hold >= 2.f;
		if (sample < -0.01f) zeroArmed = true;
		const bool crossing = zeroArmed && sample >= 0.f;
		if (crossing) zeroArmed = false;

		const auto mode = static_cast<WaveformCaptureMode>(clampedSwitch(params[CAPTURE_PARAM].getValue(), 2));
		if (mode == WaveformCaptureMode::Hold || holdHigh) {
			bank.abort();
			waitedSeconds = 0.0;
			return;
		}
		if (!bank.recording()) {
			bool start = restart || mode == WaveformCaptureMode::Free;
			if (mode == WaveformCaptureMode::Trig) {
				if (inputs[TRIG_INPUT].isConnected()) start |= edge;
				else {
					waitedSeconds += 1.0 / sampleRate;
					const double timeout = std::max(2.0 * targetSamples / sampleRate, 0.05);
					start |= crossing || waitedSeconds + 1e-12 >= timeout;
				}
			}
			if (start) {
				bank.start(targetSamples, sampleRate);
				waitedSeconds = 0.0;
			}
		}
		bank.push(sample);
	}

	void process(const ProcessArgs& args) override {
		if (args.frame % 256 == 0) {
			if (!videoBus.id()) videoBus.tryClaimIfMissing();
			if (!bank.slot()) bank.tryClaim();
		}
		captureSample(args);
		const int axis = effectiveAxis();
		shownAxis.store(axis, std::memory_order_relaxed);
		WaveformSamplerParams p;
		for (int i = 0; i < OUTPUTS_LEN; ++i)
			if (outputs[i].isConnected()) p.wantedOutputs |= 1u << i;
		p.coordXBus = videoBusIdFromVoltage(volts(X_INPUT));
		p.coordYBus = videoBusIdFromVoltage(volts(Y_INPUT));
		p.storeSlotId = bank.slot();
		p.ownerId = bank.owner();
		p.captureId = bank.capture();
		p.axis = static_cast<WaveformAxis>(axis);
		p.edge = static_cast<WaveformEdge>(clampedSwitch(params[EDGE_PARAM].getValue(), 2));
		p.contour = static_cast<WaveformContour>(clampedSwitch(params[CONTOUR_PARAM].getValue(), 2));
		p.scale = valueWithCv(SCALE_PARAM, SCALE_CV, 0.5f, -2.f, 3.f);
		p.phase = rasterlab_cv::modulatedTurn(waveform_sampler::finiteOrZero(params[PHASE_PARAM].getValue()), volts(PHASE_CV), 1.f, 0.2f);
		p.gain = valueWithCv(GAIN_PARAM, GAIN_CV, 0.2f, -2.f, 2.f);
		p.offset = valueWithCv(OFFSET_PARAM, OFFSET_CV, 0.2f, -1.f, 1.f);
		p.stepInterp = params[INTERP_PARAM].getValue() >= 0.5f;
		videoBusPublishWaveformSampler(videoBus.id(), p);
		outputs[BUS_OUTPUT].setVoltage(videoBus.voltage());
		outputs[CONTOUR_OUTPUT].setVoltage(taps.publish(1, videoBus.id(), outputs[CONTOUR_OUTPUT].isConnected()));
	}

	void onBypass(const BypassEvent&) override {
		bank.abort();
		waitedSeconds = 0.0;
		zeroArmed = false;
		holdHigh = false;
		trigger.reset();
		taps.clear();
		videoBusClear(videoBus.id());
	}
	void processBypass(const ProcessArgs&) override {
		shownAxis.store(effectiveAxis(), std::memory_order_relaxed);
		for (auto& output : outputs) output.setVoltage(0.f);
	}
	void clearCapture() {
		bank.clear();
		waitedSeconds = 0.0;
		zeroArmed = false;
		holdHigh = false;
		trigger.reset();
	}
	void onReset(const ResetEvent& e) override {
		Module::onReset(e);
		clearCapture();
		shownAxis.store(effectiveAxis(), std::memory_order_relaxed);
	}
	void fromJson(json_t* root) override {
		loadingPreset = !json_object_get(root, "id");
		Module::fromJson(root);
		loadingPreset = false;
		shownAxis.store(effectiveAxis(), std::memory_order_relaxed);
	}
	json_t* dataToJson() override {
		json_t* root = json_object();
		saveVideoBusId(root, videoBus);
		return root;
	}
	void dataFromJson(json_t* root) override {
		if (!loadingPreset) loadVideoBusId(root, videoBus, "outputBusVoltage", &taps);
		const bool hasBusKey = json_object_get(root, "busId") || json_object_get(root, "outputBusVoltage");
		if (!loadingPreset && hasBusKey) clearCapture();
		shownAxis.store(effectiveAxis(), std::memory_order_relaxed);
	}
};

struct WaveformSamplerWidget : ModuleWidget {
	WaveformSamplerWidget(WaveformSampler* module) {
		setModule(module);
		setPanel(createPanel(asset::plugin(pluginInstance, "res/WaveformSampler.svg")));
		rasterlab_panel::addPanelHeader(this, kWaveformSamplerPanelWidth, "38", "WAVEFORM SAMPLER");
		PANEL_PLACE_ALL(WAVEFORM_SAMPLER_LAYOUT)
	}
};

Model* modelWaveformSampler = createModel<WaveformSampler, WaveformSamplerWidget>("WaveformSampler");
