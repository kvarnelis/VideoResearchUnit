// Headless Scope Trace module check against Rack's real Module/Port/JSON code. No GUI or running Rack.
// CV on DWELL and on the other new jacks changes the value process() publishes; an old patch's JSON, which
// has none of the new ids, loads with the same values for the old controls and no CV effect.
#include "../src/ScopeTrace.cpp"
#include "../src/signal_ring.hpp"
#include "../src/video_graph_renderer.hpp"
#include <cstdio>

Plugin* pluginInstance = nullptr;

struct VideoGraphRendererTestAccess {
	static bool readScopeWindow(VideoGraphRenderer& renderer, const ScopeTrace& scope, SignalWindow& window) {
		return renderer.readScopeWindow(scope.scopeTraceSlotId, scope.lastScope, window);
	}
};

void connect(ScopeTrace& scope, int input, float volts) {
	scope.inputs[input].channels = 1;
	scope.inputs[input].setVoltage(volts);
}

int main() {
	int fails = 0, checks = 0;
	auto check = [&](bool v, const char* msg) { ++checks; if (!v) { ++fails; std::fprintf(stderr, "FAIL: %s\n", msg); } };
	auto near = [](float a, float b) { return std::fabs(a - b) < 1e-5f; };
	rack::engine::Module::ProcessArgs args{};
	args.sampleRate = 48000.f;
	args.sampleTime = 1.f / 48000.f;

	// Module::toJson and fromJson reach params through APP->engine, so give the context a real Engine.
	rack::Context context;
	context.engine = new rack::engine::Engine;
	rack::contextSet(&context);

	// toJson and fromJson read the module's model and plugin, which Rack sets when it creates a module.
	Plugin plugin;
	plugin.slug = "VideoResearchUnit";
	modelScopeTrace->plugin = &plugin;
	modelScopeTrace->slug = "ScopeTrace";

	ScopeTrace m;
	check(m.params.size() == 28 && m.inputs.size() == 18, "28 params and 18 inputs");

	// No CV: the published values are the knobs.
	m.process(args);
	check(near(m.lastScope.dwell, 0.5f) && near(m.lastScope.decay, 0.65f) && near(m.lastScope.thickness, 0.4f) &&
		near(m.lastScope.intensity, 1.2f) && near(m.lastScope.bloom, 0.f), "no CV: the knobs");

	// DWELL: 0..10 V sweeps the whole knob (1/10 per volt).
	m.inputs[ScopeTrace::DWELL_INPUT].setVoltage(2.f);
	m.process(args);
	check(near(m.lastScope.dwell, 0.7f), "DWELL +2 V adds 0.2");
	m.inputs[ScopeTrace::DWELL_INPUT].setVoltage(10.f);
	m.process(args);
	check(near(m.lastScope.dwell, 1.f), "DWELL clamps at 1");
	m.inputs[ScopeTrace::DWELL_INPUT].setVoltage(-10.f);
	m.process(args);
	check(near(m.lastScope.dwell, 0.f), "DWELL clamps at 0");
	m.inputs[ScopeTrace::DWELL_INPUT].setVoltage(5.f);
	m.params[ScopeTrace::DWELL_CV_PARAM].setValue(-1.f);
	m.process(args);
	check(near(m.lastScope.dwell, 0.f), "DWELL attenuverter at -100% inverts");
	m.params[ScopeTrace::DWELL_CV_PARAM].setValue(0.5f);
	m.process(args);
	check(near(m.lastScope.dwell, 0.75f), "DWELL attenuverter at 50% halves the CV");
	m.inputs[ScopeTrace::DWELL_INPUT].setVoltage(0.f);
	m.params[ScopeTrace::DWELL_CV_PARAM].setValue(1.f);

	// INTENSITY (0..2, 1/5 per volt), BLOOM, DECAY, BEAM and the trigger level.
	m.inputs[ScopeTrace::INTENSITY_INPUT].setVoltage(2.5f);
	m.inputs[ScopeTrace::BLOOM_INPUT].setVoltage(5.f);
	m.inputs[ScopeTrace::DECAY_INPUT].setVoltage(-3.f);
	m.inputs[ScopeTrace::BEAM_INPUT].setVoltage(3.f);
	m.inputs[ScopeTrace::TRIG_LEVEL_INPUT].setVoltage(2.f);
	m.params[ScopeTrace::TRIG_LEVEL_PARAM].setValue(1.f);
	m.process(args);
	check(near(m.lastScope.intensity, 1.7f), "INTENSITY +2.5 V adds 0.5");
	check(near(m.lastScope.bloom, 1.f), "BLOOM +5 V adds 1");
	check(near(m.lastScope.decay, 0.35f), "DECAY -3 V subtracts 0.3");
	check(near(m.lastScope.thickness, 0.7f), "BEAM +3 V adds 0.3");
	check(near(m.lastScope.triggerLevel, 3.f / 5.f), "trigger level +2 V on a 1 V knob is 3 V");
	m.inputs[ScopeTrace::TRIG_LEVEL_INPUT].setVoltage(10.f);
	m.process(args);
	check(near(m.lastScope.triggerLevel, 1.f), "trigger level clamps at +5 V");
	m.inputs[ScopeTrace::INTENSITY_INPUT].setVoltage(10.f);
	m.process(args);
	check(near(m.lastScope.intensity, 2.f), "INTENSITY clamps at 2");

	// ROTATE wraps instead of clamping. Knob 1.0 with +1 V (0.2 units) is 1.2, which wraps to -0.8.
	m.inputs[ScopeTrace::INTENSITY_INPUT].setVoltage(0.f);
	m.params[ScopeTrace::ROTATION_PARAM].setValue(1.f);
	m.inputs[ScopeTrace::ROTATION_INPUT].setVoltage(1.f);
	m.process(args);
	check(near(m.lastScope.rotation, -0.8f), "ROTATE knob 1.0 with +1 V wraps to -0.8");
	m.params[ScopeTrace::ROTATION_PARAM].setValue(0.f);
	m.inputs[ScopeTrace::ROTATION_INPUT].setVoltage(5.f);
	m.process(args);
	check(near(m.lastScope.rotation, -1.f) || near(m.lastScope.rotation, 1.f), "+5 V from 0 is half a turn (+-180 degrees, the same angle)");
	// A 0..20 V sweep is two full turns: the unwrapped angle never goes backwards and never jumps.
	{
		const float pi = 3.14159265358979f;
		float previousAngle = 0.f, unwrapped = 0.f;
		bool monotonic = true, continuous = true, first = true;
		for (int step = 0; step <= 2000; ++step) {
			m.inputs[ScopeTrace::ROTATION_INPUT].setVoltage(20.f * step / 2000.f);
			m.process(args);
			const float angle = m.lastScope.rotation * pi;
			if (m.lastScope.rotation < -1.f || m.lastScope.rotation >= 1.f) {
				continuous = false;
			}
			if (!first) {
				float delta = angle - previousAngle;
				if (delta < -pi) {
					delta += 2.f * pi;  // the wrap from +180 to -180 degrees is the same angle
				}
				if (delta < 0.f) {
					monotonic = false;
				}
				if (delta > 0.05f) {
					continuous = false;  // one step is 0.01 V = 0.0063 rad; anything big is a jump
				}
				unwrapped += delta;
			}
			previousAngle = angle;
			first = false;
		}
		check(monotonic, "0 to 20 V sweep: the angle only advances");
		check(continuous, "0 to 20 V sweep: no jump, and the value stays in [-1, 1)");
		check(near(unwrapped, 4.f * pi) || std::fabs(unwrapped - 4.f * pi) < 0.01f, "0 to 20 V sweep: two full turns");
	}
	check(rasterlab_cv::wrapTurn(std::nanf("")) == 0.f && rasterlab_cv::wrapTurn(INFINITY) == 0.f, "wrapTurn: NaN and infinity give 0");
	check(near(rasterlab_cv::wrapTurn(-1.f), -1.f) && near(rasterlab_cv::wrapTurn(1.f), -1.f) && near(rasterlab_cv::wrapTurn(-3.4f), 0.6f) &&
		near(rasterlab_cv::wrapTurn(101.f), -1.f), "wrapTurn: floor-based for negatives and large values");
	m.params[ScopeTrace::ROTATION_PARAM].setValue(0.f);
	m.inputs[ScopeTrace::ROTATION_INPUT].setVoltage(0.f);

	// An old patch: only params 0..21, no CV params. Build its JSON from a fresh module, strip the new ids.
	ScopeTrace saver;
	saver.model = modelScopeTrace;
	saver.params[ScopeTrace::DWELL_PARAM].setValue(0.9f);
	saver.params[ScopeTrace::INTENSITY_PARAM].setValue(1.5f);
	saver.params[ScopeTrace::DECAY_PARAM].setValue(0.2f);
	saver.params[ScopeTrace::TRIG_LEVEL_PARAM].setValue(-2.f);
	json_t* paramsJ = saver.paramsToJson();
	json_t* oldParams = json_array();
	size_t i;
	json_t* entry;
	json_array_foreach(paramsJ, i, entry) {
		if (json_integer_value(json_object_get(entry, "id")) < 22) {
			json_array_append(oldParams, entry);
		}
	}
	json_t* patch = oldParams;  // Module::paramsFromJson takes the params array itself
	check(json_array_size(oldParams) == 22, "the old patch has 22 params");

	ScopeTrace loaded;
	loaded.model = modelScopeTrace;
	loaded.paramsFromJson(patch);
	check(near(loaded.params[ScopeTrace::DWELL_PARAM].getValue(), 0.9f) && near(loaded.params[ScopeTrace::INTENSITY_PARAM].getValue(), 1.5f) &&
		near(loaded.params[ScopeTrace::DECAY_PARAM].getValue(), 0.2f) && near(loaded.params[ScopeTrace::TRIG_LEVEL_PARAM].getValue(), -2.f),
		"old patch: the old params load with the same values");
	check(near(loaded.params[ScopeTrace::DWELL_CV_PARAM].getValue(), 1.f) && near(loaded.params[ScopeTrace::TRIG_LEVEL_CV_PARAM].getValue(), 1.f),
		"old patch: the new attenuverters stay at +100%");
	loaded.process(args);
	check(near(loaded.lastScope.dwell, 0.9f) && near(loaded.lastScope.intensity, 1.5f) && near(loaded.lastScope.decay, 0.2f) &&
		near(loaded.lastScope.triggerLevel, -2.f / 5.f), "old patch: the published values equal the saved knobs");

	// Before DWELL existed, a missing id 21 selects the even beam law.
	json_array_remove(oldParams, 21);
	loaded.paramsFromJson(oldParams);
	loaded.process(args);
	check(loaded.lastScope.dwell == 0.f, "a patch without DWELL uses the legacy even beam law");
	json_decref(oldParams);

	{
		ScopeTrace scope;
		VideoGraphRenderer renderer;
		SignalWindow window;
		scope.params[ScopeTrace::MODE_PARAM].setValue(1.f);
		scope.params[ScopeTrace::TIME_PARAM].setValue(1.f);
		connect(scope, ScopeTrace::X_INPUT, -2.f);
		connect(scope, ScopeTrace::Y_INPUT, 0.f);
		connect(scope, ScopeTrace::TRIG_INPUT, 0.f);
		for (int n = 0; n < 800; ++n) scope.process(args);
		check(!VideoGraphRendererTestAccess::readScopeWindow(renderer, scope, window),
			"the 100 ms time mode waits for a complete startup window");
		for (int n = 800; n < 9600; ++n) {
			scope.inputs[ScopeTrace::TRIG_INPUT].setVoltage(n % 48 == 0 ? 10.f : 0.f);
			scope.inputs[ScopeTrace::Y_INPUT].setVoltage(n / 2000.f);
			scope.process(args);
		}
		check(VideoGraphRendererTestAccess::readScopeWindow(renderer, scope, window) && window.length == 4800 &&
			near(window.sampleAt(1, 0), 4800.f / 10000.f), "1 kHz TRIG retains the newest complete 100 ms window");
		scope.inputs[ScopeTrace::TRIG_INPUT].channels = 0;
		scope.process(args);
		connect(scope, ScopeTrace::TRIG_INPUT, 10.f);
		scope.process(args);
		check(!scopeCaptureRead(scope.scopeTraceSlotId, scope.captureId, args.sampleRate, 4800, true, window) &&
			VideoGraphRendererTestAccess::readScopeWindow(renderer, scope, window) &&
			window.sampleAt(1, 0) > 4800.f / 10000.f, "unplug and replug discards old edges and a held-high TRIG does not fire");
	}

	{
		ScopeTrace scope;
		VideoGraphRenderer renderer;
		SignalWindow window;
		scope.params[ScopeTrace::MODE_PARAM].setValue(2.f);
		scope.params[ScopeTrace::TIME_PARAM].setValue(1.f);
		for (float rate : {192000.f, 384000.f, 96000.f, 768000.f}) {
			auto captureArgs = args;
			captureArgs.sampleRate = rate;
			captureArgs.sampleTime = 1.f / rate;
			const int W = std::min(kScopeMaxWindowSamples, static_cast<int>(rate / 10.f));
			const int edge = W / 4;
			connect(scope, ScopeTrace::X_INPUT, -2.f);
			for (int n = 0; n < W - 1; ++n) {
				if (n == edge) scope.inputs[ScopeTrace::X_INPUT].setVoltage(2.f);
				scope.process(captureArgs);
			}
			check(!VideoGraphRendererTestAccess::readScopeWindow(renderer, scope, window),
				"a sample-rate change discards earlier samples and awaits the full new window");
			for (int n = W - 1; n < W + edge; ++n) scope.process(captureArgs);
			connect(scope, ScopeTrace::X_INPUT, 4.f);
			for (int n = W + edge; n < 2 * W; ++n) scope.process(captureArgs);
			check(VideoGraphRendererTestAccess::readScopeWindow(renderer, scope, window) && window.length == W &&
				near(window.sampleAt(0, 0), 0.4f) && near(window.sampleAt(0, W - 1), 0.4f),
				"long TIME windows search the entire 2W high-rate history and honor the sample limit");
			connect(scope, ScopeTrace::RESET_INPUT, 0.f);
			scope.process(captureArgs);
			scope.inputs[ScopeTrace::RESET_INPUT].setVoltage(10.f);
			scope.process(captureArgs);
			check(!VideoGraphRendererTestAccess::readScopeWindow(renderer, scope, window) &&
				scope.outputs[ScopeTrace::SWEEP_OUTPUT].getVoltage() == -5.f &&
				scope.outputs[ScopeTrace::SYNC_OUTPUT].getVoltage() == 10.f,
				"RESET waits for a fresh time window and restarts the sweep on the edge sample");
		}
	}

	{
		ScopeTrace scope;
		SignalWindow window;
		for (int n = 0; n < 3000; ++n) scope.process(args);
		check(scopeCaptureRead(scope.scopeTraceSlotId, scope.captureId, args.sampleRate, 3000, false, window),
			"fallback XY captures a continuous window");
		float maxYStep = 0.f;
		int yFallsThroughZero = 0;
		for (int i = 1; i < window.length; ++i) {
			const float now = window.sampleAt(1, i);
			const float prev = window.sampleAt(1, i - 1);
			maxYStep = std::max(maxYStep, std::abs(now - prev));
			if (prev >= 0 && now < 0) ++yFallsThroughZero;
		}
		check(maxYStep < 0.08f && yFallsThroughZero == 38, "fallback Y is continuous at 1.51x the X frequency");

		json_t* data = json_pack("{s:f}", "phase", 0.875);
		scope.dataFromJson(data);
		json_decref(data);
		check(std::abs(scope.internalYPhase - wrapScopePhase(0.875 * kScopeFallbackYRatio)) < 1e-10,
			"legacy phase seeds the old Y position");
		scope.process(args);
		data = scope.dataToJson();
		ScopeTrace restored;
		restored.dataFromJson(data);
		json_decref(data);
		check(restored.internalPhase == scope.internalPhase && restored.internalYPhase == scope.internalYPhase,
			"both fallback phases survive a JSON round trip");
	}

	{
		ScopeTrace scope;
		int last = -1, count = 0;
		bool previousHigh = false, steady = true;
		for (int n = 0; n < 4000; ++n) {
			scope.process(args);
			const bool high = scope.outputs[ScopeTrace::SYNC_OUTPUT].getVoltage() > 0.f;
			if (high && !previousHigh) {
				if (last >= 0) steady &= n - last == 241;
				last = n;
				++count;
			}
			previousHigh = high;
		}
		check(steady && count > 15, "default unpatched SYNC has a steady 241-sample period");
		connect(scope, ScopeTrace::TIME_INPUT, std::nanf(""));
		connect(scope, ScopeTrace::DECAY_INPUT, INFINITY);
		connect(scope, ScopeTrace::HUE_INPUT, -INFINITY);
		connect(scope, ScopeTrace::Z_INPUT, std::nanf(""));
		scope.process(args);
		check(std::isfinite(scope.internalPhase) && near(scope.lastScope.timebase, 0.35f) &&
			near(scope.lastScope.decay, 0.65f) && near(scope.lastScope.hue, 0.32f),
			"nonfinite TIME, DECAY and HUE CV contribute zero volts");
		SignalWindow w;
		check(scopeCaptureRead(scope.scopeTraceSlotId, scope.captureId, args.sampleRate, 2, false, w) &&
			w.sampleAt(2, 1) == 0.f, "nonfinite Z behaves as zero volts on a patched jack");
	}

	{
		auto expose = [&](ScopeTrace& scope) {
			scope.params[ScopeTrace::DECAY_PARAM].setValue(1.f);
			scope.params[ScopeTrace::MODE_PARAM].setValue(1.f);
			connect(scope, ScopeTrace::X_INPUT, 2.f);
			for (int n = 0; n < 800; ++n) scope.process(args);
		};
		VideoGraphRenderer renderer, fresh;
		int bus;
		uint64_t oldCapture;
		{
			ScopeTrace scope;
			expose(scope);
			bus = scope.videoBus.id();
			oldCapture = scope.captureId;
			auto initial = renderer.renderBus(bus, 160, 120);
			for (int n = 0; n < 8; ++n) renderer.renderBus(bus, 160, 120);
			json_t* data = scope.dataToJson();
			scope.dataFromJson(data);
			json_decref(data);
			scope.process(args);
			check(renderer.renderBus(bus, 160, 120) != initial, "same-instance data load preserves accumulated phosphor");
		}
		ScopeTrace replacement;
		expose(replacement);
		check(bus == replacement.videoBus.id() && replacement.clearSerial == 0 && replacement.captureId != oldCapture,
			"replacement module reuses the previous bus and RESET serial with a distinct capture id");
		const auto expected = fresh.renderBus(bus, 160, 120);
		check(!expected.empty() && renderer.renderBus(bus, 160, 120) == expected,
			"replacement Scope Trace starts with fresh phosphor");
	}

	{
		std::vector<int> slots;
		for (uint64_t id = 1; id <= 64; ++id) {
			const int slot = scopeCaptureAllocate(10000 + id);
			if (!slot) break;
			slots.push_back(slot);
		}
		check(!slots.empty() && scopeCaptureTryAllocate(20000) == 0, "a full scope pool cannot claim the same slot twice");
		const int freed = slots.back();
		slots.pop_back();
		scopeCaptureRelease(freed);
		const int reclaimed = scopeCaptureTryAllocate(20000);
		check(reclaimed == freed && scopeCaptureRate(reclaimed, 10000 + slots.size() + 1) == 0.f,
			"the audio-thread retry reuses a released bank under the new owner");
		scopeCaptureRelease(reclaimed);
		for (int slot : slots) scopeCaptureRelease(slot);
	}

	rack::contextSet(nullptr);
	std::printf("Scope Trace module: %d checks, %d failures\n", checks, fails);
	return fails ? 1 : 0;
}
