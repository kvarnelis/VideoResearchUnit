#include "../src/Shapes.cpp"

#include <cstdio>
#include <vector>

Plugin* pluginInstance = nullptr;

// The module widget's OpenGL initialization is outside this headless test.
void shapes_gpu::uiStep() {}

int main() {
	int failures = 0;
	int checks = 0;
	auto check = [&](bool condition, const char* message) {
		++checks;
		if (!condition) {
			++failures;
			std::fprintf(stderr, "FAIL: %s\n", message);
		}
	};
	Module::ProcessArgs args {48000.f, 1.f / 48000.f, 0};
	Shapes module;
	const int bus = module.videoBus.id();
	auto& token = module.outputs[Shapes::VIDEO_BUS_OUTPUT];
	module.params[Shapes::ASPECT_PARAM].setValue(0.25f);
	module.inputs[Shapes::ASPECT_INPUT].channels = 1;
	module.inputs[Shapes::ASPECT_INPUT].setVoltage(1.25f);
	module.params[Shapes::MATTE_PARAM].setValue(1.f);
	module.process(args);
	VideoBusNode node;
	check(bus > 0 && token.getVoltage() == bus && videoBusReadNode(bus, node)
		&& node.type == VideoBusNodeType::Shapes && node.shapes.aspect == 2.f && node.shapes.matte == 1,
		"process publishes the knob and CV settings on the output bus");

	check(node.shapes.coordXBus == 0 && node.shapes.coordYBus == 0, "open Shapes axes never default to bus 1");
	VideoBusOwner axis;
	module.inputs[Shapes::COORD_X_INPUT].channels = 1;
	module.inputs[Shapes::COORD_X_INPUT].setVoltage(axis.voltage());
	module.process(args);
	check(videoBusReadNode(bus, node) && node.shapes.coordXBus == axis.id() && node.shapes.coordYBus == 0,
		"Shapes publishes the connected axis by its appended id");

	module.onBypass({});
	check(token.getVoltage() == 0.f && !videoBusIsActive(bus), "entering bypass immediately clears the bus and token");
	module.process(args);
	module.processBypass(args);
	check(token.getVoltage() == 0.f && !videoBusIsActive(bus), "bypass processing clears the bus and token");
	module.process(args);
	check(token.getVoltage() == bus && videoBusIsActive(bus), "normal processing restores the same bus");

	std::vector<int> claimed;
	while (const int id = videoBusAllocate()) {
		claimed.push_back(id);
	}
	Shapes exhausted;
	exhausted.process(args);
	auto& exhaustedToken = exhausted.outputs[Shapes::VIDEO_BUS_OUTPUT];
	check(exhausted.videoBus.id() == 0 && exhaustedToken.getVoltage() == 0.f, "an exhausted owner has no output");
	const int released = claimed.back();
	claimed.pop_back();
	videoBusRelease(released);
	args.frame = 256;
	exhausted.process(args);
	check(exhaustedToken.getVoltage() == released && videoBusIsActive(released), "process retries and publishes on a released bus");
	for (int id : claimed) {
		videoBusRelease(id);
	}
	std::printf("shapes module: %d checks, %d failures\n", checks, failures);
	return failures ? 1 : 0;
}
