// Exercise the real module headlessly against Rack's SDK.
#include "../src/DualLfoChaos.cpp"
#include <cstdio>
#include <cstdlib>

Plugin* pluginInstance = nullptr;

using Lfo = DualLfoChaos;
const Module::ProcessArgs args{48000.f, 1.f / 48000.f, 0};

void check(bool result, const char* message) {
	if (!result) {
		std::fprintf(stderr, "FAIL: %s\n", message);
		std::exit(1);
	}
}

void input(Lfo& m, Lfo::InputId id, float voltage) {
	m.inputs[id].channels = 1;
	m.inputs[id].setVoltage(voltage);
}

void testRatesAndClock() {
	Lfo slow;
	slow.params[Lfo::RATE_A_PARAM].setValue(0.f);
	slow.phaseA = 0.9;
	input(slow, Lfo::RATE_A_INPUT, -20.f);
	for (int n = 0; n < 48000; ++n)
		slow.process(args);
	check(std::abs(slow.phaseA - (0.9 + 0.01 / 1024.)) < 1e-10, "slow negative CV advances through the whole cycle");

	Lfo fast;
	fast.params[Lfo::RATE_B_PARAM].setValue(1.f);
	input(fast, Lfo::RATE_B_INPUT, 10.f);
	fast.process(args);
	check(std::abs(fast.phaseB - (0.25 + 40. / 48000.)) < 1e-14, "positive CV caps the rate at 40 Hz");

	for (float range : {0.f, 1.f}) {
		Lfo m;
		m.params[Lfo::BIPOLAR_PARAM].setValue(range);
		for (int n = 1; n < 192000; ++n) {
			m.process(args);
			check(m.outputs[Lfo::CLOCK_OUTPUT].getVoltage() == 0.f, "CLK stays low until the first wrap");
		}
		int edge = 192000;
		m.process(args);
		if (m.outputs[Lfo::CLOCK_OUTPUT].getVoltage() == 0.f) {
			++edge;
			m.process(args);
		}
		check(edge <= 192001 && m.outputs[Lfo::CLOCK_OUTPUT].getVoltage() == 10.f, "default A wraps within one sample of four seconds");
		check(m.sh == m.outX && m.outputs[Lfo::SH_OUTPUT].getVoltage() == m.outputs[Lfo::X_OUTPUT].getVoltage(), "S&H samples smoothed X on the CLK edge");
		const float held = m.sh;
		for (int n = 1; n < 48; ++n) {
			m.process(args);
			check(m.outputs[Lfo::CLOCK_OUTPUT].getVoltage() == 10.f && m.sh == held, "CLK remains high for 48 samples and S&H holds");
		}
		m.process(args);
		check(m.outputs[Lfo::CLOCK_OUTPUT].getVoltage() == 0.f && m.sh == held, "CLK falls after 1 ms in either range");
	}
}

void testModulationAndReset() {
	Lfo m;
	Lfo silentA;
	silentA.params[Lfo::DEPTH_A_PARAM].setValue(0.f);
	for (int n = 0; n < 9000; ++n) {
		m.process(args);
		silentA.process(args);
	}
	const double expectedB = 5. * std::sin(2. * M_PI * m.phaseB + 1.7f * std::sin(2. * M_PI * m.phaseA));
	check(std::abs(m.outputs[Lfo::B_OUTPUT].getVoltage() - expectedB) < 1e-6, "B uses the original A phase modulation depth");
	check(silentA.outputs[Lfo::A_OUTPUT].getVoltage() == 0.f &&
		silentA.outputs[Lfo::B_OUTPUT].getVoltage() == m.outputs[Lfo::B_OUTPUT].getVoltage(), "B phase modulation bypasses DEP A");
	check(silentA.chaos.x == m.chaos.x && silentA.chaos.y == m.chaos.y && silentA.chaos.z == m.chaos.z, "initial chaos is deterministic");

	m.sh = 0.375f;
	m.clockRemaining = .0005;
	silentA.sh = m.sh;
	silentA.clockRemaining = m.clockRemaining;
	input(m, Lfo::RESET_INPUT, 10.f);
	m.process(args);
	silentA.process(args);
	check(m.phaseA < 0.001 && std::abs(m.phaseB - 0.25) < 0.001, "RESET restores the two start phases");
	check(m.sh == silentA.sh && m.clockRemaining == silentA.clockRemaining
		&& m.chaos.x == silentA.chaos.x && m.outX == silentA.outX, "RESET operates on phases only");
	const double newPhase = m.phaseA;
	m.process(args);
	check(m.phaseA > newPhase, "held-high RESET does not retrigger");
	m.inputs[Lfo::RESET_INPUT].channels = 0;
	m.process(args);
	input(m, Lfo::RESET_INPUT, 10.f);
	m.process(args);
	check(m.phaseA == newPhase, "disconnect and reconnect high RESET rearms it");

	m.onReset({});
	check(m.phaseA == 0. && m.phaseB == 0.25 && m.chaos.x == 1. && m.chaos.y == 1. && m.chaos.z == 20.
		&& m.outX == 0.f && m.outY == 0.f && m.sh == 0.f && m.clockRemaining == 0.
		&& m.lights[Lfo::CLOCK_LIGHT].getBrightness() == 0.f, "Initialize clears all transient state");
}

void testSaveAndRestore() {
	Lfo m;
	m.phaseA = 0.123456789123456;
	m.phaseB = 0.912345678912345;
	m.sh = 0.234f;
	m.outX = -0.24f;
	m.outY = 0.45f;
	m.clockRemaining = 0.000541666666666;
	m.chaos = {.7995, -8.5, 18.};
	json_t* saved = m.dataToJson();
	char* serialized = json_dumps(saved, JSON_COMPACT);
	json_decref(saved);
	saved = json_loads(serialized, 0, nullptr);
	std::free(serialized);
	Lfo restored;
	restored.dataFromJson(saved);
	json_decref(saved);

	for (int n = 0; n < 100; ++n) {
		m.process(args);
		restored.process(args);
		check(m.phaseA == restored.phaseA && m.phaseB == restored.phaseB, "phase precision survives JSON text round trip");
		check(m.chaos.x == restored.chaos.x && m.chaos.y == restored.chaos.y && m.chaos.z == restored.chaos.z, "Lorenz crossing survives JSON");
		for (int output = 0; output < Lfo::OUTPUTS_LEN; ++output)
			check(m.outputs[output].getVoltage() == restored.outputs[output].getVoltage(), "all outputs continue through save/load");
	}

	json_t* older = json_loads(R"({"x":0.3,"y":0.8,"phaseA":0.5,"sh":0.2})", 0, nullptr);
	restored.dataFromJson(older);
	json_decref(older);
	check(restored.phaseA == 0.5 && restored.sh == .2f && restored.chaos.x == 1. && restored.chaos.z == 20.
		&& restored.outX == 0.f && restored.outY == 0.f && restored.clockRemaining == 0., "legacy two-dimensional state starts at the deterministic seed");

	json_t* invalid = json_loads(R"({"x":"oops","y":0,"z":70,"phaseA":1e200,"phaseB":-1,"sh":25,"outX":9,"outY":-29,"clockRemaining":12})", 0, nullptr);
	restored.dataFromJson(invalid);
	json_decref(invalid);
	check(restored.phaseA == 0. && restored.phaseB == 0.25 && restored.sh == 0.f && restored.chaos.z == 20.
		&& restored.outX == 0.f && restored.outY == 0.f && restored.clockRemaining == 0., "malformed data falls back to finite initial state");
}

int main() {
	rack::Context context;
	context.engine = new rack::engine::Engine;
	rack::contextSet(&context);
	testRatesAndClock();
	testModulationAndReset();
	testSaveAndRestore();
	std::puts("Dual LFO Chaos module checks passed");
}
