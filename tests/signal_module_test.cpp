#include "../src/CoordinateProcessor.cpp"
#include "../src/VideoArithmetic.cpp"
#include "../src/ColorComponents.cpp"
#include "../src/MatrixMixer.cpp"
#include "../src/BandSeparator.cpp"
#include "../src/ChromaKeyer.cpp"
#include "../src/TextureGenerator.cpp"
#include "../src/VideoRouter.cpp"
#include "../src/VideoFilter.cpp"
#include "../src/VideoLogic.cpp"
#include "../src/WaveformSampler.cpp"
#include "../src/FrameDelay.cpp"
#include "../src/BusMixer.cpp"
#include "video_graph_renderer.hpp"

#include <cmath>
#include <cstdio>
#include <limits>
#include <thread>

Plugin* pluginInstance = nullptr;

namespace {
int checks = 0;
int failures = 0;

void check(bool passed, const char* message) {
	++checks;
	if (!passed) {
		++failures;
		std::fprintf(stderr, "FAIL: %s\n", message);
	}
}

void patch(Input& input, float volts) {
	input.channels = 1;
	input.setVoltage(volts);
}

void processModules(bool coordinateFirst) {
	VideoBusOwner legacySource;
	videoBusPublishShapes(legacySource.id(), {});
	CoordinateProcessor coord;
	VideoArithmetic arithmetic;
	Module::ProcessArgs args{48000.f, 1.f / 48000.f, 0};
	coord.outputs[coord.X_OUTPUT].channels = 1;
	arithmetic.outputs[arithmetic.BUS_OUTPUT].channels = 1;
	coord.process(args);
	arithmetic.process(args);
	VideoBusNode node;
	check(videoBusReadNode(coord.videoBus.id(), node) && node.coordinate.xBus == 0 && node.coordinate.yBus == 0 &&
		node.coordinate.wantedOutputs == 1 && coord.outputs[coord.Y_OUTPUT].getVoltage() == 0.f,
		"coordinate cold start uses no default bus and does not allocate an open tap");
	check(videoBusReadNode(arithmetic.videoBus.id(), node) && node.arithmetic.aBus == 0 && node.arithmetic.bBus == 0 &&
		node.arithmetic.gainBus == 0 && node.arithmetic.wantedOutputs == 1,
		"arithmetic cold start uses no default bus");

	patch(coord.inputs[coord.SCALE_Y_CV], -2.5f);
	patch(coord.inputs[coord.OFFSET_X_CV], 2.5f);
	patch(arithmetic.inputs[arithmetic.GAIN_CV], -2.5f);
	patch(arithmetic.inputs[arithmetic.MODE_CV], 1.f);
	arithmetic.params[arithmetic.RECTIFY_PARAM].setValue(2.f);
	coord.outputs[coord.Y_OUTPUT].channels = 1;

	auto runArith = [&] {
		patch(arithmetic.inputs[arithmetic.A_INPUT], coord.outputs[coord.X_OUTPUT].getVoltage());
		patch(arithmetic.inputs[arithmetic.B_INPUT], coord.outputs[coord.Y_OUTPUT].getVoltage());
		arithmetic.process(args);
	};
	for (args.frame = 1; args.frame <= 2; ++args.frame) {
		if (coordinateFirst) {
			coord.process(args);
			runArith();
		}
		else {
			runArith();
			coord.process(args);
		}
	}
	const int tapId = videoBusIdFromVoltage(coord.outputs[coord.Y_OUTPUT].getVoltage());
	check(videoBusReadNode(tapId, node) && node.type == VideoBusNodeType::OutputTap && node.outputTap.index == 1 &&
		node.sourceBusId == coord.videoBus.id(), "real process publishes Y as a tap");
	check(videoBusReadNode(coord.videoBus.id(), node) && node.coordinate.wantedOutputs == 3 &&
		node.coordinate.scaleY == 0.5f && node.coordinate.offsetX == 0.5f, "both coordinate CV inputs reach the owner");
	check(videoBusReadNode(arithmetic.videoBus.id(), node) && node.arithmetic.aBus == coord.videoBus.id() &&
		node.arithmetic.bBus == tapId && node.arithmetic.mode == VideoArithmeticMode::Subtract &&
		node.arithmetic.rectify == VideoRectify::Full && node.arithmetic.gain == 0.5f, "arithmetic CV and routes reach the owner");
	VideoGraphRenderer renderer;
	renderer.beginPass();
	SignalView view;
	const auto status = renderer.renderSignal(arithmetic.videoBus.id(), SignalRead::Native, 8, 8, 0, view);
	check(status == VideoGraphRenderer::Status::Ok && view.c[0][0] == 0.03125f,
		"the same arithmetic value reaches the graph in either processing order");

	coord.onBypass({});
	arithmetic.onBypass({});
	patch(coord.inputs[coord.Y_INPUT], legacySource.voltage());
	coord.processBypass(args);
	arithmetic.processBypass(args);
	check(coord.outputs[coord.X_OUTPUT].getVoltage() == 0.f &&
		coord.outputs[coord.Y_OUTPUT].getVoltage() == legacySource.voltage() &&
		!videoBusIsActive(coord.videoBus.id()) && !videoBusIsActive(tapId), "coordinate bypass clears both buses and passes both inputs");
	check(arithmetic.outputs[arithmetic.BUS_OUTPUT].getVoltage() == coord.videoBus.voltage() &&
		!videoBusIsActive(arithmetic.videoBus.id()), "arithmetic bypass clears its bus and passes A");

	coord.process(args);
	check(coord.outputs[coord.Y_OUTPUT].getVoltage() == static_cast<float>(tapId), "leaving bypass republishes the same tap");
}

void coldSignedLoop(bool delayFirst) {
	VideoArithmetic arithmetic;
	FrameDelay delay;
	Module::ProcessArgs args {48000.f, 1.f / 48000.f, 0};
	delay.outputs[delay.VIDEO_BUS_OUTPUT].channels = 1;
	arithmetic.outputs[arithmetic.BUS_OUTPUT].channels = 1;
	arithmetic.params[arithmetic.GAIN_PARAM].setValue(0.9f);
	arithmetic.params[arithmetic.OFFSET_PARAM].setValue(-0.5f);
	auto runDelay = [&] {
		patch(delay.inputs[delay.VIDEO_BUS_INPUT], arithmetic.outputs[arithmetic.BUS_OUTPUT].getVoltage());
		delay.process(args);
	};
	auto runArithmetic = [&] {
		patch(arithmetic.inputs[arithmetic.A_INPUT], delay.outputs[delay.VIDEO_BUS_OUTPUT].getVoltage());
		arithmetic.process(args);
	};
	for (; args.frame < 4; ++args.frame) {
		if (delayFirst) {
			runDelay();
			runArithmetic();
		}
		else {
			runArithmetic();
			runDelay();
		}
	}
	VideoBusNode node;
	check(videoBusReadNode(delay.videoBus.id(), node) && node.sourceBusId == arithmetic.videoBus.id() &&
		videoBusReadNode(arithmetic.videoBus.id(), node) && node.arithmetic.aBus == delay.videoBus.id(),
		"real modules publish both ends of a signed loop from cold");
	VideoGraphRenderer renderer;
	SignalView view;
	renderer.beginPass();
	check(renderer.renderSignalInPass(delay.videoBus.id(), SignalRead::Native, 4, 4, view) ==
		VideoGraphRenderer::Status::Ok && view.fromSignal && view.c[0][0] == 0.f, "the real delay starts at signed zero");
	for (; args.frame < 810; ++args.frame) {
		if (delayFirst) {
			runDelay();
			runArithmetic();
		}
		else {
			runArithmetic();
			runDelay();
		}
	}
	renderer.beginPass();
	check(renderer.renderSignalInPass(delay.videoBus.id(), SignalRead::Native, 4, 4, view) ==
		VideoGraphRenderer::Status::Ok && view.fromSignal && view.c[0][0] == -0.5f,
		"the real delay completes the signed loop one audio tick later");
}

struct TestFrameDelayWidget : FrameDelayWidget {
	explicit TestFrameDelayWidget(FrameDelay* m) { module = m; }
	~TestFrameDelayWidget() override { module = nullptr; }
};

void delayNotice() {
	static const std::string kExpected =
		"The history is too large, so levels below black and above white are cut off. Fewer FRAMES or a smaller picture avoids this.";
	FrameDelay delay;
	TestFrameDelayWidget widget(&delay);
	auto menuNotice = [&] {
		ui::Menu menu;
		widget.appendContextMenu(&menu);
		std::string found;
		for (auto* child : menu.children) {
			if (auto* label = dynamic_cast<ui::MenuLabel*>(child)) found = label->text;
		}
		return found;
	};
	const auto* info = delay.getParamQuantity(delay.FRAMES_PARAM);
	check(info->description.find("history is too large") == std::string::npos && menuNotice().empty(),
		"the clipping notice is conditional in both the tooltip and context menu");
	const std::vector<unsigned char> rgba {0, 0, 0, 255};
	frameRingPushDelayClippedSignal(delay.ringId(), 0, 1, rgba, 1, 1);
	check(delay.getParamQuantity(delay.FRAMES_PARAM)->getDescription().find(kExpected) != std::string::npos,
		"the FRAMES tooltip explains signed overflow in plain words");
	check(menuNotice() == kExpected,
		"the Frame Delay context menu shows the same signed clipping notice");
	float zero = 0.f;
	SignalView sig {{&zero, &zero, &zero}, 1, true, 1};
	frameRingPushDelaySignal(delay.ringId(), 0, 2, 1, sig, 1, 1);
	check(delay.getParamQuantity(delay.FRAMES_PARAM)->getDescription().find("history is too large") == std::string::npos &&
		menuNotice().empty(), "storing signed again clears both the tooltip and context-menu notices");
}

void controlReadouts() {
	CoordinateProcessor coord;
	VideoArithmetic arithmetic;
	const Module::ProcessArgs args{48000.f, 1.f / 48000.f, 0};
	VideoBusNode node;
	for (const auto [volts, expected] : {std::pair{12.5f, 0.25f}, {-12.5f, -0.25f}, {10.f, 0.f}}) {
		patch(coord.inputs[coord.ROTATE_CV], volts);
		coord.process(args);
		check(videoBusReadNode(coord.videoBus.id(), node) && node.coordinate.rotate == expected,
			"Rotate CV wraps at ten volts per turn and gives exact zero for whole turns");
	}
	const float inf = std::numeric_limits<float>::infinity();
	const float nan = std::numeric_limits<float>::quiet_NaN();
	coord.params[coord.ROTATE_PARAM].setValue(0.75f);
	for (float volts : {0.f, inf, -inf, nan}) {
		patch(coord.inputs[coord.ROTATE_CV], volts);
		patch(coord.inputs[coord.SCALE_X_CV], volts);
		patch(arithmetic.inputs[arithmetic.GAIN_CV], volts);
		coord.process(args);
		arithmetic.process(args);
		check(videoBusReadNode(coord.videoBus.id(), node) && node.coordinate.rotate == 0.75f &&
			node.coordinate.scaleX == 1.f, "zero and nonfinite CV preserve the Coordinate Processor knobs");
		check(videoBusReadNode(arithmetic.videoBus.id(), node) && node.arithmetic.gain == 1.f,
			"nonfinite Gain CV preserves the Video Arithmetic knob");
	}
	panel_items::ModeLabel modeLabel;
	modeLabel.quantity = arithmetic.getParamQuantity(arithmetic.MODE_PARAM);
	modeLabel.step();
	check(modeLabel.text == "ADD", "the live Mode readout starts at ADD");
	patch(arithmetic.inputs[arithmetic.MODE_CV], 3.f);
	arithmetic.process(args);
	modeLabel.step();
	check(modeLabel.text == "DIFFERENCE" && videoBusReadNode(arithmetic.videoBus.id(), node) &&
		node.arithmetic.mode == VideoArithmeticMode::Difference, "the Mode readout follows the published CV mode");
#define MODE_PREVIEW_ITEM(kind, x, y, label, id, extra) if (panel_items::Kind::kind == panel_items::Kind::MODE) preview = label;
	const char* preview = "";
	VIDEO_ARITHMETIC_LAYOUT(MODE_PREVIEW_ITEM)
#undef MODE_PREVIEW_ITEM
	check(std::string(preview) == "ADD", "the browser preview shows Add");
	check(coord.getParamQuantity(coord.MIRROR_X_PARAM)->description.find("right half onto the left") != std::string::npos &&
		coord.getParamQuantity(coord.MIRROR_Y_PARAM)->description.find("bottom half onto the top") != std::string::npos,
		"Mirror tooltips describe the half that is copied");
}

void movePrimaryBus() {
	CoordinateProcessor coord;
	const Module::ProcessArgs args{48000.f, 1.f / 48000.f, 0};
	coord.outputs[coord.Y_OUTPUT].channels = 1;
	coord.process(args);
	const int own = coord.videoBus.id();
	const int tap = videoBusIdFromVoltage(coord.outputs[coord.Y_OUTPUT].getVoltage());
	json_t* data = json_pack("{s:i}", "busId", 12);
	coord.dataFromJson(data);
	json_decref(data);
	check(own != 12 && coord.videoBus.id() == 12 && !videoBusIsActive(tap),
		"patch load clears a live tap before moving the primary id");
	coord.process(args);
	VideoBusNode node;
	check(videoBusReadNode(tap, node) && node.sourceBusId == 12, "the tap keeps its id and points to the new primary bus");
}

void exhaustedBuses() {
	std::array<int, kVideoBusCount> ids;
	for (auto& id : ids) id = videoBusAllocate();
	CoordinateProcessor coord;
	VideoArithmetic arithmetic;
	coord.outputs[coord.X_OUTPUT].channels = 1;
	coord.outputs[coord.Y_OUTPUT].channels = 1;
	arithmetic.outputs[arithmetic.BUS_OUTPUT].channels = 1;
	Module::ProcessArgs args{48000.f, 1.f / 48000.f, 0};
	coord.process(args);
	arithmetic.process(args);
	check(coord.outputs[coord.X_OUTPUT].getVoltage() == 0.f && coord.outputs[coord.Y_OUTPUT].getVoltage() == 0.f &&
		arithmetic.outputs[arithmetic.BUS_OUTPUT].getVoltage() == 0.f,
		"without primary ids the modules publish zero volts on every output");
	videoBusRelease(ids[0]);
	videoBusRelease(ids[1]);
	args.frame = 256;
	coord.process(args);
	arithmetic.process(args);
	// Coordinate Processor takes the lower id, and then its connected tap can take the last free id.
	check(coord.outputs[coord.X_OUTPUT].getVoltage() == 1.f && coord.outputs[coord.Y_OUTPUT].getVoltage() == 2.f &&
		arithmetic.outputs[arithmetic.BUS_OUTPUT].getVoltage() == 0.f, "the modules retry exhausted bus allocation");
	videoBusRelease(ids[2]);
	arithmetic.process(args);
	check(arithmetic.outputs[arithmetic.BUS_OUTPUT].getVoltage() == 3.f, "the arithmetic primary recovers when space is freed");
	for (size_t i = 3; i < ids.size(); ++i) videoBusRelease(ids[i]);
}

void gainPictureAndExhaustedTap() {
	CoordinateProcessor coord;
	VideoArithmetic arithmetic;
	VideoBusOwner aBus, gainBus;
	VideoArithmeticParams source;
	source.offset = 0.75f;
	videoBusPublishArithmetic(aBus.id(), source);
	source.offset = 0.25f;
	videoBusPublishArithmetic(gainBus.id(), source);
	std::array<int, kVideoBusCount - 4> ids;
	for (auto& id : ids) id = videoBusAllocate();
	coord.outputs[coord.X_OUTPUT].channels = 1;
	coord.outputs[coord.Y_OUTPUT].channels = 1;
	Module::ProcessArgs args{48000.f, 1.f / 48000.f, 0};
	coord.process(args);
	check(coord.outputs[coord.X_OUTPUT].getVoltage() == coord.videoBus.voltage() &&
		coord.outputs[coord.Y_OUTPUT].getVoltage() == 0.f, "a full bus pool disables the tap independently of the primary output");
	patch(arithmetic.inputs[arithmetic.A_INPUT], aBus.voltage());
	patch(arithmetic.inputs[arithmetic.GAIN_INPUT], gainBus.voltage());
	arithmetic.process(args);
	VideoGraphRenderer renderer;
	renderer.beginPass();
	SignalView view;
	check(renderer.renderSignalInPass(arithmetic.videoBus.id(), SignalRead::Native, 8, 8, view) ==
		VideoGraphRenderer::Status::Ok && view.c[0][0] == 0.1875f, "the module's GAIN IN picture multiplies A");
	for (const int id : ids) videoBusRelease(id);
}

void savedState() {
	json_t* coordParams;
	json_t* coordData;
	json_t* arithParams;
	json_t* arithData;
	{
		CoordinateProcessor coord;
		VideoArithmetic arithmetic;
		coord.videoBus.claimPreferred(12);
		arithmetic.videoBus.claimPreferred(13);
		coord.outputs[coord.Y_OUTPUT].channels = 1;
		coord.params[coord.MIRROR_Y_PARAM].setValue(1.f);
		coord.params[coord.ROTATE_PARAM].setValue(-0.25f);
		arithmetic.params[arithmetic.MODE_PARAM].setValue(5.f);
		arithmetic.params[arithmetic.GAMMA_PARAM].setValue(2.f);
		coord.process({48000.f, 1.f / 48000.f, 0});
		coordParams = coord.paramsToJson();
		coordData = coord.dataToJson();
		arithParams = arithmetic.paramsToJson();
		arithData = arithmetic.dataToJson();
		check(json_object_size(coordData) == 1 && json_integer_value(json_object_get(coordData, "busId")) == 12,
			"only the primary id is saved even when the tap is live");
		check(json_object_size(arithData) == 1 && json_integer_value(json_object_get(arithData, "busId")) == 13,
			"arithmetic saves its primary id");
	}
	VideoBusOwner other;
	other.claimPreferred(64);  // A new tap is assigned from the remaining ids after load.
	CoordinateProcessor coord;
	VideoArithmetic arithmetic;
	coord.paramsFromJson(coordParams);
	coord.dataFromJson(coordData);
	arithmetic.paramsFromJson(arithParams);
	arithmetic.dataFromJson(arithData);
	coord.outputs[coord.Y_OUTPUT].channels = 1;
	coord.process({48000.f, 1.f / 48000.f, 0});
	arithmetic.process({48000.f, 1.f / 48000.f, 0});
	VideoBusNode node;
	check(videoBusReadNode(12, node) && node.coordinate.mirrorY && node.coordinate.rotate == -0.25f &&
		coord.outputs[coord.Y_OUTPUT].getVoltage() == 63.f, "coordinate controls and primary id restore, and the tap is created anew");
	check(videoBusReadNode(13, node) && node.arithmetic.mode == VideoArithmeticMode::Maximum && node.arithmetic.gamma == 2.f,
		"arithmetic controls and primary id restore");
	for (auto* value : {coordParams, coordData, arithParams, arithData}) json_decref(value);
}

template <class Processor>
void batchModuleLifecycle(VideoBusNodeType type, int bypassedInputs, size_t dataFields = 1) {
	const Module::ProcessArgs begin {48000.f, 1.f / 48000.f, 0};
	VideoGraphRenderer renderer;
	SignalView view;
	int oldTap = 0;
	{
		VideoArithmetic source;
		Processor node;
		const int owner = node.videoBus.id();
		source.outputs[0].channels = 1;
		source.params[source.OFFSET_PARAM].setValue(0.625f);
		source.process(begin);
		check(source.videoBus.id() == 1, "cold batch check reserves bus one for a real source");
		for (auto& out : node.outputs) out.channels = 1;
		node.process(begin);
		VideoBusNode state;
		check(videoBusReadNode(owner, state) && state.type == type, "real batch callback publishes with all inputs open");
		renderer.beginPass();
		for (auto& out : node.outputs) {
			const int bus = videoBusIdFromVoltage(out.getVoltage());
			check(renderer.renderSignalInPass(bus, SignalRead::Native, 8, 8, view) == VideoGraphRenderer::Status::Ok &&
				view.c[0][0] == 0.f, "each cold batch output gets its default despite an occupied bus one");
		}
		oldTap = videoBusIdFromVoltage(node.outputs.back().getVoltage());

		if (bypassedInputs > 0) {
			for (bool sourceFirst : {true, false}) {
				source.outputs[0].setVoltage(0.f);
				node.inputs[0].channels = 0;
				Module::ProcessArgs args = begin;
				auto runReceiver = [&] {
					patch(node.inputs[0], source.outputs[0].getVoltage());
					node.process(args);
				};
				for (args.frame = 1; args.frame < 3; ++args.frame) {
					if (sourceFirst) {
						source.process(args);
						runReceiver();
					}
					else {
						runReceiver();
						source.process(args);
					}
				}
				renderer.beginPass();
				check(renderer.renderSignalInPass(owner, SignalRead::Native, 8, 8, view) == VideoGraphRenderer::Status::Ok &&
					view.c[0][0] > 0.5f, "real batch processing orders converge to the same input after two samples");
			}
		}

		std::vector<float> busBefore;
		for (auto& out : node.outputs) busBefore.push_back(out.getVoltage());
		for (int i = 0; i < bypassedInputs; ++i) patch(node.inputs[i], source.videoBus.voltage());
		node.onBypass({});
		node.processBypass(begin);
		for (size_t i = 0; i < node.outputs.size(); ++i) {
			check(!videoBusIsActive(static_cast<int>(busBefore[i])) &&
				node.outputs[i].getVoltage() == (static_cast<int>(i) < bypassedInputs ? source.videoBus.voltage() : 0.f),
				"real batch bypass clears publications and forwards the designed input");
		}
		node.process(begin);
		for (size_t i = 0; i < node.outputs.size(); ++i)
			check(node.outputs[i].getVoltage() == busBefore[i], "leaving batch bypass restores the same reservations");

		renderer.beginPass();
		check(renderer.renderSignalInPass(oldTap, SignalRead::Native, 8, 8, view) == VideoGraphRenderer::Status::Ok,
			"batch tap is cached before primary relocation");
		json_t* data = json_pack("{s:i}", "busId", 18);
		node.dataFromJson(data);
		json_decref(data);
		check(!videoBusIsActive(oldTap) && node.videoBus.id() == 18 &&
			renderer.renderSignalInPass(oldTap, SignalRead::Native, 8, 8, view) == VideoGraphRenderer::Status::Empty,
			"JSON relocation invalidates already cached batch taps");
		node.process(begin);
		check(videoBusReadNode(oldTap, state) && state.sourceBusId == 18, "batch tap republishes against the relocated primary");
		data = node.dataToJson();
		check(json_object_size(data) == dataFields && json_integer_value(json_object_get(data, "busId")) == 18,
			"batch data saves the primary ID and expected module data");
		json_decref(data);
		renderer.beginPass();
		check(renderer.renderSignalInPass(oldTap, SignalRead::Native, 8, 8, view) == VideoGraphRenderer::Status::Ok,
			"batch tap renders again before owner deletion");
	}
	VideoBusOwner reuse;
	reuse.claimPreferred(oldTap);
	VideoArithmeticParams p;
	p.offset = -0.875f;
	videoBusPublishArithmetic(reuse.id(), p);
	check(reuse.id() == oldTap && renderer.renderSignalInPass(oldTap, SignalRead::Native, 8, 8, view) ==
		VideoGraphRenderer::Status::Ok && view.c[0][0] == -0.875f, "batch owner deletion and ID reuse cannot return its old component");
}

template <class Processor>
void batchModuleExhaustion() {
	std::array<int, kVideoBusCount> ids;
	for (auto& id : ids) id = videoBusAllocate();
	Processor node;
	for (auto& out : node.outputs) out.channels = 1;
	Module::ProcessArgs args {48000.f, 1.f / 48000.f, 0};
	node.process(args);
	for (auto& out : node.outputs)
		check(out.getVoltage() == 0.f, "exhausted primary silences every batch output");
	videoBusRelease(ids[0]);
	args.frame = 255;
	node.process(args);
	check(node.outputs[0].getVoltage() == 0.f, "batch primary does not retry early");
	++args.frame;
	node.process(args);
	check(node.outputs[0].getVoltage() == 1.f, "batch primary recovers at the 256-sample retry");
	videoBusRelease(ids.back());
	for (int i = 0; i < 255; ++i) {
		++args.frame;
		node.process(args);
	}
	check(node.outputs[1].getVoltage() == 0.f, "batch tap does not retry early");
	++args.frame;
	node.process(args);
	check(node.outputs[1].getVoltage() == 64.f, "batch tap recovers independently at the high end of the pool");
	for (size_t i = 2; i < node.outputs.size(); ++i)
		check(node.outputs[i].getVoltage() == 0.f, "other batch taps stay unavailable without a free slot");
	node.outputs[1].channels = 0;
	node.process(args);
	check(!videoBusIsActive(64) && videoBusAllocate() == 0, "unplugged tap keeps its reservation");
	node.outputs[1].channels = 1;
	node.process(args);
	check(node.outputs[1].getVoltage() == 64.f, "repatched batch tap recovers its previous bus");
	for (size_t i = 1; i + 1 < ids.size(); ++i) videoBusRelease(ids[i]);
}

void batchControls() {
	MatrixMixer matrix;
	const Module::ProcessArgs args {48000.f, 1.f / 48000.f, 0};
	VideoBusNode snapshot;
	for (int i = 0; i < matrix.PARAMS_LEN; ++i) {
		patch(matrix.inputs[matrix.A1_CV + i], -2.5f);
		matrix.process(args);
		check(videoBusReadNode(matrix.videoBus.id(), snapshot), "matrix controls reach the bus");
		for (int j = 0; j < matrix.PARAMS_LEN; ++j) {
			const int row = j / 4;
			const int col = j % 4;
			const float value = col == 3 ? snapshot.matrixMixer.offset[row] : snapshot.matrixMixer.weight[row][col];
			check(value == (row == col ? 1.f : 0.f) - (i == j ? 0.5f : 0.f),
				"each matrix CV affects only its own weight or offset");
		}
		matrix.inputs[matrix.A1_CV + i].channels = 0;
	}
	patch(matrix.inputs[matrix.A1_CV], 5.f);
	patch(matrix.inputs[matrix.B1_CV], std::numeric_limits<float>::infinity());
	matrix.process(args);
	check(videoBusReadNode(matrix.videoBus.id(), snapshot) && snapshot.matrixMixer.weight[0][0] == 2.f &&
		snapshot.matrixMixer.weight[0][1] == 0.f, "matrix clamps gains and ignores nonfinite CV");

	ChromaKeyer chroma;
	panel_items::ModeLabel label;
	label.quantity = chroma.getParamQuantity(chroma.KEY_PARAM);
	label.step();
	check(label.text == "GREEN", "effective chroma key starts at GREEN");
	for (int mode = 0; mode < 4; ++mode) {
		patch(chroma.inputs[chroma.KEY_CV], static_cast<float>(mode - 1));
		chroma.process(args);
		label.step();
		const char* labels[] = {"RED", "GREEN", "BLUE", "HUE"};
		check(label.text == labels[mode] && videoBusReadNode(chroma.videoBus.id(), snapshot) &&
			static_cast<int>(snapshot.chromaKeyer.mode) == mode, "chroma key label follows each step selected with CV");
	}
	chroma.params[chroma.HUE_PARAM].setValue(0.95f);
	patch(chroma.inputs[chroma.HUE_CV], 1.f);
	patch(chroma.inputs[chroma.TOLERANCE_CV], 2.5f);
	patch(chroma.inputs[chroma.SOFT_CV], -2.5f);
	patch(chroma.inputs[chroma.MIN_SAT_CV], std::numeric_limits<float>::quiet_NaN());
	chroma.process(args);
	check(videoBusReadNode(chroma.videoBus.id(), snapshot) && std::abs(snapshot.chromaKeyer.hue - 0.05f) < 1e-6f &&
		snapshot.chromaKeyer.tolerance == 0.5f && snapshot.chromaKeyer.softness == 0.f &&
		snapshot.chromaKeyer.minSaturation == 0.15f, "chroma CV wraps hue, clamps softness and ignores nonfinite voltage");

	BandSeparator separator;
	patch(separator.inputs[separator.LOW_CV], 5.f);
	patch(separator.inputs[separator.HIGH_CV], -5.f);
	patch(separator.inputs[separator.SOFT_CV], 7.f);
	separator.process(args);
	check(videoBusReadNode(separator.videoBus.id(), snapshot) && snapshot.bandSeparator.low > snapshot.bandSeparator.high &&
		std::abs(snapshot.bandSeparator.softness - 0.78f) < 1e-6f, "band controls publish crossed thresholds and softness after CV");
	const float inf = std::numeric_limits<float>::infinity();
	const float nan = std::numeric_limits<float>::quiet_NaN();
	for (float bad : {nan, inf, -inf}) {
		patch(separator.inputs[separator.LOW_CV], bad);
		patch(separator.inputs[separator.HIGH_CV], bad);
		patch(separator.inputs[separator.SOFT_CV], bad);
		separator.process(args);
		check(videoBusReadNode(separator.videoBus.id(), snapshot) &&
			std::abs(snapshot.bandSeparator.low - 1.f / 3.f) < 1e-6f &&
			std::abs(snapshot.bandSeparator.high - 2.f / 3.f) < 1e-6f &&
			std::abs(snapshot.bandSeparator.softness - 0.08f) < 1e-6f,
			"Band Separator ignores non-finite CV and preserves its knobs");
	}
}

template <class Processor>
void batchParamsRoundTrip() {
	Processor source, restored;
	const int count = static_cast<int>(source.params.size());
	for (int i = 0; i < count; ++i) {
		auto* q = source.getParamQuantity(i);
		source.params[i].setValue(q->getValue() == q->getMaxValue() ? q->getMinValue() : q->getMaxValue());
	}
	json_t* parameters = source.paramsToJson();
	restored.paramsFromJson(parameters);
	json_decref(parameters);
	for (int i = 0; i < count; ++i)
		check(source.params[i].getValue() == restored.params[i].getValue(), "batch Rack parameter JSON preserves the saved IDs");
	for (int i = 0; i < count; ++i) {
		auto* q = source.getParamQuantity(i);
		if (!q->snapEnabled) continue;
		for (int setting = q->getMinValue(); setting <= q->getMaxValue(); ++setting) {
			source.params[i].setValue(static_cast<float>(setting));
			parameters = source.paramsToJson();
			restored.paramsFromJson(parameters);
			json_decref(parameters);
			check(restored.params[i].getValue() == setting, "each saved batch switch setting round-trips in its original order");
		}
	}
	restored.onReset({});
	for (int i = 0; i < count; ++i)
		check(restored.params[i].getValue() == restored.getParamQuantity(i)->getDefaultValue(), "Rack reset restores each batch control default");
}

void batchRealModules() {
	batchModuleLifecycle<ColorComponents>(VideoBusNodeType::ColorComponents, 1);
	batchModuleLifecycle<MatrixMixer>(VideoBusNodeType::MatrixMixer, 3);
	batchModuleLifecycle<BandSeparator>(VideoBusNodeType::BandSeparator, 1);
	batchModuleLifecycle<ChromaKeyer>(VideoBusNodeType::ChromaKeyer, 1);
	batchModuleExhaustion<ColorComponents>();
	batchModuleExhaustion<MatrixMixer>();
	batchModuleExhaustion<BandSeparator>();
	batchModuleExhaustion<ChromaKeyer>();
	batchParamsRoundTrip<ColorComponents>();
	batchParamsRoundTrip<MatrixMixer>();
	batchParamsRoundTrip<BandSeparator>();
	batchParamsRoundTrip<ChromaKeyer>();
	batchParamsRoundTrip<VideoFilter>();
	batchParamsRoundTrip<TextureGenerator>();
	batchParamsRoundTrip<VideoRouter>();
	batchParamsRoundTrip<VideoLogic>();
	batchParamsRoundTrip<WaveformSampler>();
	batchControls();
}

void colorRoundTripDelay() {
	std::array<VideoArithmetic, 3> rgb;
	ColorComponents original, split, join;
	std::array<FrameDelay, 2> delays;
	Module::ProcessArgs args {48000.f, 1.f / 48000.f, 0};
	const float values[] {0.8f, 0.6f, 0.05f};
	for (int i = 0; i < 3; ++i) {
		rgb[i].params[rgb[i].OFFSET_PARAM].setValue(values[i]);
		rgb[i].outputs[0].channels = 1;
		rgb[i].process(args);
		patch(original.inputs[original.RED_INPUT + i], rgb[i].outputs[0].getVoltage());
	}
	original.params[original.SOURCE_PARAM].setValue(1.f);
	original.outputs[0].channels = 1;
	original.process(args);
	patch(split.inputs[split.PICTURE_INPUT], original.outputs[0].getVoltage());
	for (int i = split.LUMA_OUTPUT; i < split.OUTPUTS_LEN; ++i) split.outputs[i].channels = 1;
	split.process(args);

	join.params[join.SOURCE_PARAM].setValue(2.f);
	join.outputs[0].channels = 1;
	for (int i = 0; i < 3; ++i)
		patch(join.inputs[join.LUMA_INPUT + i], split.outputs[split.LUMA_OUTPUT + i].getVoltage());
	// Route join's output through an intermediary into both inactive source groups so visiting either would cycle.
	VideoArithmetic intermediary;
	intermediary.outputs[0].channels = 1;
	join.process(args);
	patch(intermediary.inputs[intermediary.A_INPUT], join.outputs[join.BUS_OUTPUT].getVoltage());
	intermediary.process(args);
	patch(join.inputs[join.PICTURE_INPUT], intermediary.outputs[0].getVoltage());
	patch(join.inputs[join.RED_INPUT], intermediary.outputs[0].getVoltage());
	join.process(args);
	VideoGraphRenderer renderer;
	SignalView view;
	auto render = [&] {
		renderer.beginPass();
		return renderer.renderSignalInPass(join.videoBus.id(), SignalRead::Native, 8, 8, view) ==
			VideoGraphRenderer::Status::Ok && view.channels == 3;
	};
	auto equals = [&](const float* expected) {
		for (int c = 0; c < 3; ++c)
			if (std::abs(view.c[c][0] - expected[c]) > 2e-6f) return false;
		return true;
	};
	check(render() && equals(values) && renderer.busRenderCount(intermediary.videoBus.id()) == 0,
		"real Color Components instances round-trip signed components with zero renders of inactive source-group intermediary");
	for (float inactiveSource : {0.f, 1.f}) {
		join.params[join.SOURCE_PARAM].setValue(inactiveSource);
		join.process(args);
		renderer.beginPass();
		check(renderer.renderSignalInPass(join.videoBus.id(), SignalRead::Native, 8, 8, view) ==
			VideoGraphRenderer::Status::Cycle,
			"selecting a source group patched through the intermediary produces a cycle");
	}
	join.params[join.SOURCE_PARAM].setValue(2.f);
	join.process(args);

	for (int i = 0; i < 2; ++i) {
		auto& delay = delays[i];
		delay.outputs[0].channels = 1;
		patch(delay.inputs[0], split.outputs[split.BLUE_DIFF_OUTPUT + i].getVoltage());
		delay.process(args);
		patch(join.inputs[join.BLUE_DIFF_INPUT + i], delay.outputs[0].getVoltage());
	}
	join.process(args);
	const float luma = colorDifferences({values[0], values[1], values[2]}).luma;
	const float grey[] {luma, luma, luma};
	check(render() && equals(grey), "real cold chroma delays produce neutral grey at the original luma");
	for (; args.frame < 805; ++args.frame)
		for (auto& delay : delays) delay.process(args);
	check(render() && equals(values), "real delayed chroma keeps negative colour differences for reconstruction");
}

void bandHistoryAndBypass() {
	VideoArithmetic source;
	BandSeparator separator;
	MatrixMixer mix;
	std::array<FrameDelay, 3> delays;
	Module::ProcessArgs args {48000.f, 1.f / 48000.f, 0};
	source.outputs[0].channels = 1;
	source.process(args);
	patch(separator.inputs[0], source.outputs[0].getVoltage());
	for (auto& out : separator.outputs) out.channels = 1;
	separator.process(args);
	const int band[] {separator.DARK_OUTPUT, separator.MIDDLE_OUTPUT, separator.LIGHT_OUTPUT};
	const int history[] {1, 5, 10};
	for (int i = 0; i < 3; ++i) {
		delays[i].params[delays[i].FRAMES_PARAM].setValue(static_cast<float>(history[i]));
		delays[i].outputs[0].channels = 1;
		patch(delays[i].inputs[0], separator.outputs[band[i]].getVoltage());
		delays[i].process(args);
		patch(mix.inputs[i], delays[i].outputs[0].getVoltage());
		mix.params[i].setValue(1.f);
	}
	mix.outputs[0].channels = 1;
	mix.process(args);
	VideoGraphRenderer renderer;
	SignalView view;
	auto render = [&] {
		renderer.beginPass();
		return renderer.renderSignalInPass(mix.videoBus.id(), SignalRead::Native, 8, 8, view) ==
			VideoGraphRenderer::Status::Ok && view.channels == 1;
	};
	const std::array<float, 7> levels {-0.22f, 0.25f, 0.35f, 0.5f, 0.64f, 0.72f, 1.14f};
	std::array<float, 25> past {};
	auto transition = [](float value, float threshold) {
		return std::clamp((value - threshold) / 0.08f + 0.5f, 0.f, 1.f);
	};
	bool correct = true, ticksMatch = true;
	for (int frame = 1; frame < 25; ++frame) {
		const float level = levels[frame % levels.size()];
		source.params[source.OFFSET_PARAM].setValue(level);
		source.process(args);
		separator.process(args);
		for (int sample = 0; sample < 800; ++sample) {
			++args.frame;
			for (auto& delay : delays) delay.process(args);
		}
		VideoBusNode published;
		ticksMatch &= videoBusReadNode(delays[0].videoBus.id(), published) && published.frameDelay.frameCounter == frame;
		past[frame] = level;
		correct &= render();
		if (frame <= 10 || !correct) continue;
		const float dark = past[frame - history[0]], middle = past[frame - history[1]], light = past[frame - history[2]];
		const float reference = dark * (1.f - transition(dark, 1.f / 3.f)) +
			middle * (transition(middle, 1.f / 3.f) - transition(middle, 2.f / 3.f)) +
			light * transition(light, 2.f / 3.f);
		correct &= std::abs(view.c[0][0] - reference) < 2e-6f;
	}
	check(ticksMatch && correct, "three real delay histories reproduce the sum of individually weighted historical bands");
	separator.onBypass({});
	separator.processBypass(args);
	for (int i = 0; i < 3; ++i) patch(mix.inputs[i], separator.outputs[band[i]].getVoltage());
	mix.process(args);
	check(render() && std::abs(view.c[0][0] - past.back()) < 2e-6f, "bypassed Band Separator reassembles to one source picture");
}

void chromaMatteBusMixer() {
	std::array<VideoArithmetic, 3> rgb;
	VideoArithmetic back;
	ColorComponents front;
	ChromaKeyer chroma;
	BusMixer mix;
	const Module::ProcessArgs args {48000.f, 1.f / 48000.f, 0};
	const float values[] {0.3f, 1.f, 0.1f};
	for (int i = 0; i < 3; ++i) {
		rgb[i].outputs[0].channels = 1;
		rgb[i].params[rgb[i].OFFSET_PARAM].setValue(values[i]);
		rgb[i].process(args);
		patch(front.inputs[front.RED_INPUT + i], rgb[i].outputs[0].getVoltage());
	}
	front.params[front.SOURCE_PARAM].setValue(1.f);
	front.outputs[0].channels = 1;
	front.process(args);
	back.outputs[0].channels = 1;
	back.params[back.OFFSET_PARAM].setValue(0.8f);
	back.process(args);
	patch(chroma.inputs[chroma.FRONT_INPUT], front.outputs[0].getVoltage());
	patch(chroma.inputs[chroma.BACK_INPUT], back.outputs[0].getVoltage());
	for (auto& out : chroma.outputs) out.channels = 1;
	chroma.process(args);

	mix.params[mix.MODE_PARAM].setValue(6.f);
	patch(mix.inputs[mix.BUS_A_INPUT], front.outputs[0].getVoltage());
	patch(mix.inputs[mix.BUS_B_INPUT], back.outputs[0].getVoltage());
	patch(mix.inputs[mix.MATTE_BUS_INPUT], chroma.outputs[chroma.MATTE_OUTPUT].getVoltage());
	mix.process(args);
	for (bool precise : {false, true}) {
		VideoGraphRenderer renderer;
		renderer.setFullPrecision(precise);
		renderer.beginPass();
		VideoFrame keyed, mixed;
		const bool ok = renderer.renderBusInPass(chroma.videoBus.id(), 8, 8, keyed) == VideoGraphRenderer::Status::Ok &&
			renderer.renderBusInPass(mix.videoBus.id(), 8, 8, mixed) == VideoGraphRenderer::Status::Ok;
		check(ok, "real Chroma Keyer and Bus Mixer both render");
		if (!ok) continue;
		withSource(keyed, [&](auto key) {
			withSource(mixed, [&](auto bus) {
				for (int c = 0; c < 3; ++c)
					check(std::abs(key[c] - bus[c]) <= 2.f, "replacement matte has the same polarity in the real Bus Mixer");
			});
		});
	}
}

void bypassModeReadouts() {
	const Module::ProcessArgs args {48000.f, 1.f / 48000.f, 0};
	// Chroma Keyer: bypass, change knob, label and tooltip follow.
	ChromaKeyer chroma;
	panel_items::ModeLabel keyLabel;
	keyLabel.quantity = chroma.getParamQuantity(chroma.KEY_PARAM);
	chroma.process(args);
	keyLabel.step();
	check(keyLabel.text == "GREEN", "Chroma Keyer starts at GREEN before bypass");
	chroma.onBypass({});
	chroma.params[chroma.KEY_PARAM].setValue(3.f);
	chroma.processBypass(args);
	keyLabel.step();
	check(keyLabel.text == "HUE" && keyLabel.quantity->getDisplayValueString() == "HUE",
		"Chroma Keyer KEY label and tooltip follow knob changes while bypassed");
	patch(chroma.inputs[chroma.KEY_CV], -1.f);
	chroma.processBypass(args);
	keyLabel.step();
	check(keyLabel.text == "BLUE" && keyLabel.quantity->getDisplayValueString() == "BLUE",
		"Chroma Keyer KEY label and tooltip follow CV while bypassed");

	// Chroma Keyer loaded bypassed shows its saved mode.
	json_t* savedKey = chroma.paramsToJson();
	ChromaKeyer loadedChroma;
	loadedChroma.paramsFromJson(savedKey);
	json_decref(savedKey);
	loadedChroma.onBypass({});
	loadedChroma.processBypass(args);
	panel_items::ModeLabel loadedKeyLabel;
	loadedKeyLabel.quantity = loadedChroma.getParamQuantity(loadedChroma.KEY_PARAM);
	loadedKeyLabel.step();
	check(loadedKeyLabel.text == "HUE" && loadedKeyLabel.quantity->getDisplayValueString() == "HUE",
		"Chroma Keyer loaded bypassed shows its saved mode");

	// Video Arithmetic: bypass, change knob, label and tooltip follow.
	VideoArithmetic arith;
	panel_items::ModeLabel arithLabel;
	arithLabel.quantity = arith.getParamQuantity(arith.MODE_PARAM);
	arith.process(args);
	arithLabel.step();
	check(arithLabel.text == "ADD", "Video Arithmetic starts at ADD before bypass");
	arith.onBypass({});
	arith.params[arith.MODE_PARAM].setValue(4.f);
	arith.processBypass(args);
	arithLabel.step();
	check(arithLabel.text == "MINIMUM" && arithLabel.quantity->getDisplayValueString() == "MINIMUM",
		"Video Arithmetic MODE label and tooltip follow knob changes while bypassed");
	patch(arith.inputs[arith.MODE_CV], 1.f);
	arith.processBypass(args);
	arithLabel.step();
	check(arithLabel.text == "MAXIMUM" && arithLabel.quantity->getDisplayValueString() == "MAXIMUM",
		"Video Arithmetic MODE label and tooltip follow CV while bypassed");

	// Video Arithmetic loaded bypassed shows its saved mode.
	json_t* savedArith = arith.paramsToJson();
	VideoArithmetic loadedArith;
	loadedArith.paramsFromJson(savedArith);
	json_decref(savedArith);
	loadedArith.onBypass({});
	loadedArith.processBypass(args);
	panel_items::ModeLabel loadedArithLabel;
	loadedArithLabel.quantity = loadedArith.getParamQuantity(loadedArith.MODE_PARAM);
	loadedArithLabel.step();
	check(loadedArithLabel.text == "MINIMUM" && loadedArithLabel.quantity->getDisplayValueString() == "MINIMUM",
		"Video Arithmetic loaded bypassed shows its saved mode");

	// Video Router: bypass, change FROM knobs, labels and tooltips follow (ignoring CV while bypassed).
	VideoRouter router;
	panel_items::ModeLabel from1Label, from2Label;
	from1Label.quantity = router.getParamQuantity(router.FROM1_PARAM);
	from2Label.quantity = router.getParamQuantity(router.FROM2_PARAM);
	router.process(args);
	from1Label.step();
	from2Label.step();
	check(from1Label.text == "FROM A" && from2Label.text == "FROM B",
		"Video Router starts at FROM A and FROM B before bypass");
	router.onBypass({});
	router.params[router.FROM1_PARAM].setValue(2.f);
	router.params[router.FROM2_PARAM].setValue(3.f);
	router.processBypass(args);
	from1Label.step();
	from2Label.step();
	check(from1Label.text == "FROM C" && from1Label.quantity->getDisplayValueString() == "FROM C" &&
		from2Label.text == "FROM D" && from2Label.quantity->getDisplayValueString() == "FROM D",
		"Video Router FROM labels and tooltips follow knob changes while bypassed");
	patch(router.inputs[router.FROM1_CV], 1.f);
	patch(router.inputs[router.FROM2_CV], 1.f);
	router.processBypass(args);
	from1Label.step();
	from2Label.step();
	check(from1Label.text == "FROM C" && from2Label.text == "FROM D",
		"Video Router FROM labels ignore CV while bypassed");

	json_t* savedRouter = router.paramsToJson();
	VideoRouter loadedRouter;
	loadedRouter.paramsFromJson(savedRouter);
	json_decref(savedRouter);
	loadedRouter.onBypass({});
	loadedRouter.processBypass(args);
	panel_items::ModeLabel loadedFrom1, loadedFrom2;
	loadedFrom1.quantity = loadedRouter.getParamQuantity(loadedRouter.FROM1_PARAM);
	loadedFrom2.quantity = loadedRouter.getParamQuantity(loadedRouter.FROM2_PARAM);
	loadedFrom1.step();
	loadedFrom2.step();
	check(loadedFrom1.text == "FROM C" && loadedFrom1.quantity->getDisplayValueString() == "FROM C" &&
		loadedFrom2.text == "FROM D" && loadedFrom2.quantity->getDisplayValueString() == "FROM D",
		"Video Router loaded bypassed shows its saved FROM selections");

	// Waveform Sampler: bypass, change AXIS knob and CV, label and tooltip follow; loaded bypassed shows saved axis.
	WaveformSampler sampler;
	panel_items::ModeLabel axisLabel;
	axisLabel.quantity = sampler.getParamQuantity(sampler.AXIS_PARAM);
	sampler.process(args);
	axisLabel.step();
	check(axisLabel.text == "ACROSS", "Waveform Sampler starts at ACROSS before bypass");
	sampler.onBypass({});
	sampler.params[sampler.AXIS_PARAM].setValue(1.f);
	sampler.processBypass(args);
	axisLabel.step();
	check(axisLabel.text == "DOWN" && axisLabel.quantity->getDisplayValueString() == "DOWN",
		"Waveform Sampler AXIS label and tooltip follow knob changes while bypassed");
	patch(sampler.inputs[sampler.AXIS_CV], 2.f);
	sampler.processBypass(args);
	axisLabel.step();
	check(axisLabel.text == "ANGLE" && axisLabel.quantity->getDisplayValueString() == "ANGLE",
		"Waveform Sampler AXIS label and tooltip follow CV while bypassed");

	json_t* savedSampler = sampler.paramsToJson();
	WaveformSampler loadedSampler;
	loadedSampler.paramsFromJson(savedSampler);
	json_decref(savedSampler);
	loadedSampler.onBypass({});
	loadedSampler.processBypass(args);
	panel_items::ModeLabel loadedAxisLabel;
	loadedAxisLabel.quantity = loadedSampler.getParamQuantity(loadedSampler.AXIS_PARAM);
	loadedAxisLabel.step();
	check(loadedAxisLabel.text == "DOWN" && loadedAxisLabel.quantity->getDisplayValueString() == "DOWN",
		"Waveform Sampler loaded bypassed shows its saved AXIS selection");
}

void textureModule() {
	batchModuleExhaustion<TextureGenerator>();
	VideoArithmetic occupied;
	occupied.process({48000.f, 1.f / 48000.f, 0});
	TextureGenerator texture;
	for (auto& out : texture.outputs) out.channels = 1;
	texture.params[texture.RATE_PARAM].setValue(1.f);
	auto state = [&](int64_t frame, float rate = 48000.f) {
		texture.process({rate, 1.f / rate, frame});
		VideoBusNode node;
		check(videoBusReadNode(texture.videoBus.id(), node) && node.type == VideoBusNodeType::TextureGenerator,
			"real texture publishes with bus one occupied");
		return node.texture;
	};
	const auto start = state(0);
	check(start.seed == 1 && start.width == 0.5f && start.height == 0.5f && start.soft == 1.f &&
		start.color == 0.f && start.offset == 0.5f && start.wantedOutputs == 7u, "texture cold defaults");
	check(state(800).timeCell == 0 && state(801).timeCell == 4, "texture steps at frame 801 at 48 kHz");
	check(state(0).timeCell == 4 && state(801).timeCell == 8, "texture clock goes backwards without advancing");
	patch(texture.inputs[texture.RESET_INPUT], 5.f);
	check(state(900).timeCell == 0 && state(1602).timeCell == 4, "texture reset trigger resets once while held high");
	for (float rate : {44100.f, 48000.f, 96000.f}) {
		texture.onReset({});
		texture.params[texture.RATE_PARAM].setValue(1.f);
		state(0, rate);
		const auto boundary = std::ceil(vclock::Clock(rate, 240).fieldStartFrame(11));
		check(state(static_cast<int64_t>(boundary), rate).timeCell == 44, "texture exact clock at three sample rates");
	}
	// Sample rate change mid-run: 96 kHz -> 48 kHz -> 44.1 kHz -> 96 kHz must rebase without jumping.
	{
		texture.onReset({});
		texture.params[texture.RATE_PARAM].setValue(1.f);
		state(0, 96000.f);
		const int64_t f96 = static_cast<int64_t>(std::ceil(vclock::Clock(96000.0, 240).fieldStartFrame(10)));
		check(state(f96, 96000.f).timeCell == 40, "texture advances 10 fields at 96 kHz before rate change");
		const int64_t f48Switch = f96 + 1;
		check(state(f48Switch, 48000.f).timeCell == 40, "texture keeps time counter when switching from 96 kHz to 48 kHz");
		const vclock::Clock c48(48000.0, 240);
		const int64_t f48Next = static_cast<int64_t>(std::ceil(c48.fieldStartFrame(c48.fieldOfFrame(f48Switch) + 5)));
		check(state(f48Next, 48000.f).timeCell == 60, "texture advances by 5 elapsed fields after switching to 48 kHz");
		const int64_t f44Switch = f48Next + 1;
		check(state(f44Switch, 44100.f).timeCell == 60, "texture keeps time counter when switching from 48 kHz to 44.1 kHz");
		const vclock::Clock c44(44100.0, 240);
		const int64_t f44Next = static_cast<int64_t>(std::ceil(c44.fieldStartFrame(c44.fieldOfFrame(f44Switch) + 7)));
		check(state(f44Next, 44100.f).timeCell == 88, "texture advances by 7 elapsed fields after switching to 44.1 kHz");
		const int64_t f96Back = f44Next + 1;
		check(state(f96Back, 96000.f).timeCell == 88, "texture keeps time counter when switching back to 96 kHz");
		const vclock::Clock c96(96000.0, 240);
		const int64_t f96Next = static_cast<int64_t>(std::ceil(c96.fieldStartFrame(c96.fieldOfFrame(f96Back) + 3)));
		check(state(f96Next, 96000.f).timeCell == 100, "texture advances by 3 elapsed fields after switching back to 96 kHz");
	}
	texture.onReset({});
	texture.params[texture.RATE_PARAM].setValue(0.f);
	state(0);
	check(state(80080).timeCell == 0, "texture rate zero freezes across 100 fields");
	patch(texture.inputs[texture.WIDTH_CV], 20.f);
	patch(texture.inputs[texture.HEIGHT_CV], -20.f);
	patch(texture.inputs[texture.CONTRAST_CV], 3.f);
	patch(texture.inputs[texture.OFFSET_CV], -2.5f);
	patch(texture.inputs[texture.COLOR_CV], 4.f);
	patch(texture.inputs[texture.SOFT_CV], -2.f);
	patch(texture.inputs[texture.DRIFT_X_CV], -2.f);
	patch(texture.inputs[texture.DRIFT_Y_CV], 3.f);
	const auto cv = state(80881);
	check(cv.width == 1.f && cv.height == 0.f && std::abs(cv.contrast - 1.6f) < 1e-6 &&
		std::abs(cv.offset) < 1e-6f && std::abs(cv.color - 0.4f) < 1e-6f && std::abs(cv.soft - 0.8f) < 1e-6f &&
		cv.driftXCell == uint32_t(-1) && cv.driftYCell >= 1,
		"texture CV scaling, clamps and signed drift");
	std::array<float, 3> buses;
	for (int i = 0; i < 3; ++i) buses[i] = texture.outputs[i].getVoltage();
	texture.onBypass({});
	texture.processBypass({48000.f, 1.f / 48000.f, 80882});
	for (int i = 0; i < 3; ++i)
		check(texture.outputs[i].getVoltage() == 0.f && !videoBusIsActive(static_cast<int>(buses[i])),
			"texture bypass clears every publication and voltage");
	state(81682);
	for (int i = 0; i < 3; ++i) check(texture.outputs[i].getVoltage() == buses[i], "texture bypass keeps reservations");

	// Catching up by elapsed fields on un-bypass.
	{
		TextureGenerator bypassTex;
		for (auto& out : bypassTex.outputs) out.channels = 1;
		bypassTex.params[bypassTex.RATE_PARAM].setValue(1.f);
		const vclock::Clock c48(48000.0, 240);
		bypassTex.process({48000.f, 1.f / 48000.f, 0});
		const int64_t f2 = static_cast<int64_t>(std::ceil(c48.fieldStartFrame(2)));
		bypassTex.process({48000.f, 1.f / 48000.f, f2});
		VideoBusNode before;
		check(videoBusReadNode(bypassTex.videoBus.id(), before) && before.texture.timeCell == 8,
			"texture reaches field 2 before bypass");
		bypassTex.onBypass({});
		const int64_t f7 = static_cast<int64_t>(std::ceil(c48.fieldStartFrame(7)));
		bypassTex.processBypass({48000.f, 1.f / 48000.f, f7 - 1});
		bypassTex.process({48000.f, 1.f / 48000.f, f7});
		VideoBusNode after;
		check(videoBusReadNode(bypassTex.videoBus.id(), after) && after.texture.timeCell == 28,
			"texture catches up by all 5 elapsed fields on un-bypass");
	}

	// Non-finite CV on every CV input including RESET preserves controls and counters.
	{
		TextureGenerator badCv;
		for (auto& out : badCv.outputs) out.channels = 1;
		badCv.params[badCv.RATE_PARAM].setValue(1.f);
		badCv.process({48000.f, 1.f / 48000.f, 0});
		badCv.process({48000.f, 1.f / 48000.f, 801});
		const float nan = std::numeric_limits<float>::quiet_NaN();
		const float inf = std::numeric_limits<float>::infinity();
		for (float bad : {nan, inf, -inf}) {
			for (int inp = 0; inp < badCv.INPUTS_LEN; ++inp) patch(badCv.inputs[inp], bad);
			badCv.process({48000.f, 1.f / 48000.f, 802});
			VideoBusNode node;
			check(videoBusReadNode(badCv.videoBus.id(), node) &&
				node.texture.width == 0.5f && node.texture.height == 0.5f &&
				node.texture.soft == 1.f && node.texture.color == 0.f &&
				node.texture.contrast == 1.f && node.texture.offset == 0.5f &&
				node.texture.timeCell == 4 && node.texture.driftXCell == 0 && node.texture.driftYCell == 0,
				"texture ignores non-finite CV on every input including RESET");
		}
	}

	// Taps after a primary bus id move (dataFromJson relocation).
	{
		TextureGenerator moved;
		for (auto& out : moved.outputs) out.channels = 1;
		moved.process({48000.f, 1.f / 48000.f, 0});
		const int tapA = videoBusIdFromVoltage(moved.outputs[moved.A_OUTPUT].getVoltage());
		const int tapB = videoBusIdFromVoltage(moved.outputs[moved.B_OUTPUT].getVoltage());
		VideoGraphRenderer renderer;
		SignalView view;
		renderer.beginPass();
		check(renderer.renderSignalInPass(tapA, SignalRead::Native, 8, 8, view) == VideoGraphRenderer::Status::Ok &&
			renderer.renderSignalInPass(tapB, SignalRead::Native, 8, 8, view) == VideoGraphRenderer::Status::Ok,
			"texture A and B taps cache before bus id move");
		json_t* reloc = json_pack("{s:i}", "busId", 22);
		moved.dataFromJson(reloc);
		json_decref(reloc);
		check(moved.videoBus.id() == 22 && !videoBusIsActive(tapA) && !videoBusIsActive(tapB) &&
			renderer.renderSignalInPass(tapA, SignalRead::Native, 8, 8, view) == VideoGraphRenderer::Status::Empty &&
			renderer.renderSignalInPass(tapB, SignalRead::Native, 8, 8, view) == VideoGraphRenderer::Status::Empty,
			"texture bus id move invalidates cached A and B taps");
		moved.process({48000.f, 1.f / 48000.f, 1});
		VideoBusNode nodeA, nodeB;
		renderer.beginPass();
		check(videoBusReadNode(tapA, nodeA) && nodeA.sourceBusId == 22 &&
			videoBusReadNode(tapB, nodeB) && nodeB.sourceBusId == 22 &&
			renderer.renderSignalInPass(tapA, SignalRead::Native, 8, 8, view) == VideoGraphRenderer::Status::Ok &&
			renderer.renderSignalInPass(tapB, SignalRead::Native, 8, 8, view) == VideoGraphRenderer::Status::Ok,
			"texture A and B taps republish against relocated primary and render");
	}
	texture.params[texture.SEED_PARAM].setValue(731.f);
	auto* params = texture.paramsToJson();
	auto* data = texture.dataToJson();
	check(json_object_size(data) == 1 && json_integer_value(json_object_get(data, "busId")) == static_cast<int>(buses[0]),
		"texture persists only its primary bus in module data");
	texture.paramsFromJson(params);
	texture.dataFromJson(data);
	const auto loaded = state(82000);
	check(loaded.seed == 731 && loaded.driftXCell == 0 && loaded.driftXPart == 0 && loaded.timeCell == 0,
		"texture reload keeps seed and initializes its counters");
	json_decref(params);
	json_decref(data);
}

void routerModule() {
	batchModuleLifecycle<VideoRouter>(VideoBusNodeType::VideoRouter, 2);
	batchModuleExhaustion<VideoRouter>();
	std::array<VideoArithmetic, 4> source;
	VideoRouter router;
	Module::ProcessArgs args {48000.f, 1.f / 48000.f, 0};
	for (int i = 0; i < 4; ++i) {
		source[i].process(args);
		patch(router.inputs[i], source[i].outputs[0].getVoltage());
	}
	for (auto& output : router.outputs) output.channels = 1;
	patch(router.inputs[router.SOFT2_CV], 3.f);
	patch(router.inputs[router.KEY2_CV], 5.f);
	for (int i = 0; i <= 8; ++i) {
		patch(router.inputs[router.FROM1_CV], static_cast<float>(i));
		patch(router.inputs[router.FROM2_CV], static_cast<float>(-i));
		router.process(args);
		VideoBusNode node;
		check(videoBusReadNode(router.videoBus.id(), node) && node.router.output[0].from == i % 4 &&
			node.router.output[1].from == (9 - i) % 4, "router FROM CV cycles and wraps for each output");
		check(std::abs(node.router.output[1].softness - 0.4f) < 1e-6f &&
			std::abs(node.router.output[1].key - 0.6f) < 1e-6f, "router separate soft and key CV");
	}
	patch(router.inputs[router.FROM1_CV], 2.f);
	patch(router.inputs[router.FROM2_CV], 2.f);
	router.process(args);
	check(router.getParamQuantity(router.FROM1_PARAM)->getDisplayValueString() == "FROM C" &&
		router.getParamQuantity(router.FROM2_PARAM)->getDisplayValueString() == "FROM D", "router displays both live FROM selections");
	router.onBypass({});
	router.processBypass(args);
	check(router.outputs[0].getVoltage() == source[0].outputs[0].getVoltage() &&
		router.outputs[1].getVoltage() == source[1].outputs[0].getVoltage(), "router bypass uses the independent knobs without CV");
	auto* saved = router.paramsToJson();
	router.params[router.FROM1_PARAM].setValue(3.f);
	router.paramsFromJson(saved);
	check(router.params[router.FROM1_PARAM].getValue() == 0.f && router.params[router.FROM2_PARAM].getValue() == 1.f,
		"router restores both independent FROM parameters");
	json_decref(saved);

	// Non-finite CV on every router CV input including FROM CV preserves knobs.
	{
		VideoRouter badCv;
		const float nan = std::numeric_limits<float>::quiet_NaN();
		const float inf = std::numeric_limits<float>::infinity();
		for (float bad : {nan, inf, -inf}) {
			for (int inp = badCv.FROM1_CV; inp <= badCv.KEY2_CV; ++inp) patch(badCv.inputs[inp], bad);
			badCv.process(args);
			VideoBusNode node;
			check(videoBusReadNode(badCv.videoBus.id(), node) &&
				node.router.output[0].from == 0 && node.router.output[1].from == 1 &&
				std::abs(node.router.output[0].softness - 0.1f) < 1e-6f &&
				std::abs(node.router.output[0].key - 0.1f) < 1e-6f &&
				std::abs(node.router.output[1].softness - 0.1f) < 1e-6f &&
				std::abs(node.router.output[1].key - 0.1f) < 1e-6f,
				"router ignores non-finite CV on every CV input including FROM CV");
		}
	}
}

void filterModule() {
	batchModuleLifecycle<VideoFilter>(VideoBusNodeType::VideoFilter, 1);
	batchModuleExhaustion<VideoFilter>();
	VideoFilter filter;
	Module::ProcessArgs args{48000.f, 1.f / 48000.f, 0};
	auto* reach = filter.getParamQuantity(filter.BROAD_PARAM);
	check(std::abs(reach->getDisplayValue() - 3.f) < 1e-6f, "filter displays broad reach as percent width");
	reach->setDisplayValue(12.f);
	check(reach->getValue() == 1.f, "filter sets reach from display units");
	patch(filter.inputs[filter.FINE_CV], 5.f);
	patch(filter.inputs[filter.BROAD_CV], -6.f);
	patch(filter.inputs[filter.EDGE_GAIN_CV], 10.f);
	filter.params[filter.DIRECTION_PARAM].setValue(1.f);
	filter.process(args);
	VideoBusNode node;
	check(videoBusReadNode(filter.videoBus.id(), node) && node.type == VideoBusNodeType::VideoFilter &&
		std::abs(node.filter.fine - 0.65f) < 1e-6f && std::abs(node.filter.broad - 0.4f) < 1e-6f &&
		node.filter.edgeGain == 8.f && node.filter.direction == FilterDirection::Down,
		"filter scales CV, retains crossed controls and publishes the selected direction");

	// Non-finite CV on every filter CV input preserves knobs.
	{
		VideoFilter badCv;
		const float nan = std::numeric_limits<float>::quiet_NaN();
		const float inf = std::numeric_limits<float>::infinity();
		for (float bad : {nan, inf, -inf}) {
			for (int inp = badCv.FINE_CV; inp <= badCv.EDGE_GAIN_CV; ++inp) patch(badCv.inputs[inp], bad);
			badCv.process(args);
			VideoBusNode snap;
			check(videoBusReadNode(badCv.videoBus.id(), snap) &&
				std::abs(snap.filter.fine - 0.15f) < 1e-6f &&
				std::abs(snap.filter.broad - 0.5f) < 1e-6f &&
				std::abs(snap.filter.edgeGain - 2.f) < 1e-6f,
				"filter ignores non-finite CV on every CV input");
		}
	}
}

void textureConcurrentModule() {
	TextureGenerator texture;
	for (auto& out : texture.outputs) out.channels = 1;
	texture.params[texture.COLOR_PARAM].setValue(1.f);
	texture.params[texture.RATE_PARAM].setValue(1.f);
	texture.process({48000.f, 1.f / 48000.f, 0});
	const int bus = texture.videoBus.id();
	const int tap = videoBusIdFromVoltage(texture.outputs[texture.A_OUTPUT].getVoltage());
	std::atomic<int> readers{0}, good{0}, bad{0};
	std::thread audio([&] {
		while (readers.load(std::memory_order_acquire) != 2) std::this_thread::yield();
		for (int64_t frame = 1; frame <= 20000; ++frame) {
			texture.process({48000.f, 1.f / 48000.f, frame});
			if (frame % 32 == 0) std::this_thread::yield();
		}
	});
	auto read = [&](int width, int height) {
		VideoGraphRenderer renderer;
		readers.fetch_add(1, std::memory_order_release);
		for (int i = 0; i < 120; ++i) {
			renderer.beginPass();
			SignalView rgb, mono;
			const auto primary = renderer.renderSignalInPass(bus, SignalRead::Native, width, height, rgb);
			const auto extra = renderer.renderSignalInPass(tap, SignalRead::Native, width, height, mono);
			if (primary == VideoGraphRenderer::Status::Contended || extra == VideoGraphRenderer::Status::Contended) continue;
			if (primary == VideoGraphRenderer::Status::Ok && extra == VideoGraphRenderer::Status::Ok &&
				rgb.channels == 3 && mono.channels == 1 && std::equal(mono.c[0], mono.c[0] + mono.pixels, rgb.c[0]))
				good.fetch_add(1, std::memory_order_relaxed);
			else bad.fetch_add(1, std::memory_order_relaxed);
		}
	};
	std::thread small(read, 33, 25), large(read, 99, 75);
	small.join();
	large.join();
	audio.join();
	check(good.load() > 0 && bad.load() == 0, "real texture publishes coherent BUS and A to two concurrent sizes");
}

void routerAndFilterConcurrentModules() {
	VideoArithmetic srcA, srcB;
	srcA.params[srcA.OFFSET_PARAM].setValue(0.25f);
	srcB.params[srcB.OFFSET_PARAM].setValue(0.75f);
	CoordinateProcessor ramp;
	const Module::ProcessArgs initArgs {48000.f, 1.f / 48000.f, 0};
	srcA.process(initArgs);
	srcB.process(initArgs);
	ramp.process(initArgs);

	VideoRouter router;
	for (auto& out : router.outputs) out.channels = 1;
	router.params[router.FROM2_PARAM].setValue(0.f);
	patch(router.inputs[router.A_INPUT], srcA.videoBus.voltage());
	patch(router.inputs[router.B_INPUT], srcB.videoBus.voltage());
	router.process(initArgs);
	const int rBus1 = router.videoBus.id();
	const int rBus2 = videoBusIdFromVoltage(router.outputs[router.OUT2_OUTPUT].getVoltage());

	VideoFilter filter;
	for (auto& out : filter.outputs) out.channels = 1;
	patch(filter.inputs[filter.BUS_INPUT], ramp.videoBus.voltage());
	filter.params[filter.DIRECTION_PARAM].setValue(0.f);
	filter.process(initArgs);
	const int fLow = filter.videoBus.id();
	const int fBand = videoBusIdFromVoltage(filter.outputs[filter.BAND_OUTPUT].getVoltage());
	const int fHigh = videoBusIdFromVoltage(filter.outputs[filter.HIGH_OUTPUT].getVoltage());
	const int fEdge = videoBusIdFromVoltage(filter.outputs[filter.EDGE_OUTPUT].getVoltage());

	std::atomic<int> readers{0}, good{0}, bad{0};
	std::thread audio([&] {
		while (readers.load(std::memory_order_acquire) != 2) std::this_thread::yield();
		for (int64_t frame = 1; frame <= 12000; ++frame) {
			const Module::ProcessArgs a {48000.f, 1.f / 48000.f, frame};
			const float sel = static_cast<float>(frame % 2);
			patch(router.inputs[router.FROM1_CV], sel);
			patch(router.inputs[router.FROM2_CV], sel);
			router.process(a);
			patch(filter.inputs[filter.FINE_CV], static_cast<float>(frame % 5) * 0.5f);
			patch(filter.inputs[filter.BROAD_CV], static_cast<float>((frame + 2) % 5) * 0.5f);
			filter.process(a);
			if (frame % 32 == 0) std::this_thread::yield();
		}
	});
	auto read = [&](int width, int height) {
		VideoGraphRenderer renderer;
		readers.fetch_add(1, std::memory_order_release);
		for (int i = 0; i < 100; ++i) {
			renderer.beginPass();
			SignalView r1, r2, fl, fb, fh, fe;
			const auto sr1 = renderer.renderSignalInPass(rBus1, SignalRead::Native, width, height, r1);
			const auto sr2 = renderer.renderSignalInPass(rBus2, SignalRead::Native, width, height, r2);
			const auto sfl = renderer.renderSignalInPass(fLow, SignalRead::Native, width, height, fl);
			const auto sfb = renderer.renderSignalInPass(fBand, SignalRead::Native, width, height, fb);
			const auto sfh = renderer.renderSignalInPass(fHigh, SignalRead::Native, width, height, fh);
			const auto sfe = renderer.renderSignalInPass(fEdge, SignalRead::Native, width, height, fe);
			if (sr1 == VideoGraphRenderer::Status::Contended || sr2 == VideoGraphRenderer::Status::Contended ||
				sfl == VideoGraphRenderer::Status::Contended || sfb == VideoGraphRenderer::Status::Contended ||
				sfh == VideoGraphRenderer::Status::Contended || sfe == VideoGraphRenderer::Status::Contended) continue;
			const bool routerOk = sr1 == VideoGraphRenderer::Status::Ok && sr2 == VideoGraphRenderer::Status::Ok &&
				((r1.c[0][0] == 0.25f && r2.c[0][0] == 0.25f) || (r1.c[0][0] == 0.75f && r2.c[0][0] == 0.75f));
			const float orig = 0.5f / width;
			const float recon = (fl.c[0][0] + fb.c[0][0]) + fh.c[0][0];
			const bool filterOk = sfl == VideoGraphRenderer::Status::Ok && sfb == VideoGraphRenderer::Status::Ok &&
				sfh == VideoGraphRenderer::Status::Ok && sfe == VideoGraphRenderer::Status::Ok &&
				std::abs(recon - orig) < 1e-5f && std::isfinite(fe.c[0][0]);
			if (routerOk && filterOk) good.fetch_add(1, std::memory_order_relaxed);
			else bad.fetch_add(1, std::memory_order_relaxed);
		}
	};
	std::thread small(read, 24, 16), large(read, 48, 32);
	small.join();
	large.join();
	audio.join();
	check(good.load() > 0 && bad.load() == 0,
		"real Video Router and Video Filter publish coherent snapshots to two concurrent sizes");
}

void waveformCaptureModule() {
	using Status = VideoGraphRenderer::Status;
	VideoBusOwner legacy;
	WaveformSampler module;
	Module::ProcessArgs args{48000.f, 1.f / 48000.f, 0};
	module.outputs[module.BUS_OUTPUT].channels = 1;
	module.outputs[module.CONTOUR_OUTPUT].channels = 1;
	auto set = [&](int parameter, float value) { module.params[parameter].setValue(value); };
	auto input = [&](int port, float value) { patch(module.inputs[port], value); };
	auto step = [&](int count) {
		for (int i = 0; i < count; ++i, ++args.frame) module.process(args);
	};
	auto profile = [&] {
		VideoGraphRenderer renderer;
		renderer.beginPass();
		SignalView view;
		const auto status = renderer.renderSignal(module.videoBus.id(), SignalRead::Native, 8, 8, 0, view);
		check(status == Status::Ok, "real waveform sampler renders");
		return status == Status::Ok ? view.c[0][0] : -99.f;
	};
	set(module.LENGTH_PARAM, static_cast<float>(std::log(100.0 / 24.0) / std::log(400.0)));
	set(module.GAIN_PARAM, 1.f);
	set(module.OFFSET_PARAM, 0.f);
	input(module.SIGNAL_INPUT, 5.f);
	input(module.TRIG_INPUT, 0.f);
	step(103);
	check(profile() == 0.f && module.bank.capture() == 0, "patched trigger waits for the first rising edge");
	input(module.TRIG_INPUT, 2.f);
	step(50);
	input(module.TRIG_INPUT, 0.f);
	step(1);
	input(module.TRIG_INPUT, 2.f);
	step(49);
	check(profile() == 1.f && module.bank.capture() == 1, "trigger sample counts and retriggers cannot interrupt capture");
	input(module.TRIG_INPUT, 0.f);
	step(1);
	input(module.TRIG_INPUT, 2.f);
	input(module.SIGNAL_INPUT, -5.f);
	step(50);
	check(profile() == 1.f, "a partial capture leaves the prior capture visible");
	step(50);
	check(profile() == -1.f && module.bank.capture() == 2, "the second waveform appears on completion");
	input(module.SIGNAL_INPUT, 10.f);
	step(250);
	check(profile() == -1.f && module.bank.capture() == 2, "one shot holds until a new edge");

	set(module.CAPTURE_PARAM, 0.f);
	step(50);
	input(module.HOLD_INPUT, 2.f);
	step(200);
	check(profile() == -1.f && !module.bank.recording(), "hold gate aborts a partial capture");
	input(module.HOLD_INPUT, 0.f);
	step(50);
	set(module.CAPTURE_PARAM, 2.f);
	step(200);
	check(profile() == -1.f && !module.bank.recording(), "hold switch aborts a partial capture");
	set(module.CAPTURE_PARAM, 0.f);
	step(50);
	args.sampleRate = 96000.f;
	args.sampleTime = 1.f / 96000.f;
	step(199);
	check(profile() == -1.f, "sample rate change retains the old picture during the replacement");
	step(1);
	check(profile() == 2.f, "replacement uses a complete new-rate window and preserves values above white");
	input(module.SIGNAL_INPUT, std::numeric_limits<float>::quiet_NaN());
	step(200);
	check(profile() == 0.f, "nonfinite audio contributes zero");

	for (int port : {module.LENGTH_CV, module.AXIS_CV, module.SCALE_CV, module.PHASE_CV,
		module.GAIN_CV, module.OFFSET_CV, module.TRIG_INPUT, module.HOLD_INPUT}) {
		input(port, std::numeric_limits<float>::infinity());
	}
	step(1);
	VideoBusNode node;
	check(videoBusReadNode(module.videoBus.id(), node) && node.waveformSampler.axis == WaveformAxis::Across &&
		node.waveformSampler.scale == 0.f && node.waveformSampler.phase == 0.f &&
		node.waveformSampler.gain == 1.f && node.waveformSampler.offset == 0.f && !module.holdHigh,
		"nonfinite CV has no effect on the waveform controls");

	module.onBypass({});
	input(module.AXIS_CV, 2.f);
	module.processBypass(args);
	check(module.getParamQuantity(module.AXIS_PARAM)->getDisplayValueString() == "RADIAL" &&
		module.outputs[module.BUS_OUTPUT].getVoltage() == 0.f &&
		module.outputs[module.CONTOUR_OUTPUT].getVoltage() == 0.f && !videoBusIsActive(module.videoBus.id()),
		"bypass blanks both outputs while its axis readout follows CV");
	json_t* savedParams = module.paramsToJson();
	json_t* savedData = module.dataToJson();
	WaveformSampler loaded;
	loaded.paramsFromJson(savedParams);
	loaded.dataFromJson(savedData);
	check(json_object_size(savedData) == 1, "waveform patch data saves only the primary bus ID");
	json_decref(savedParams);
	json_decref(savedData);
	check(!loaded.bank.capture() && loaded.params[loaded.GAIN_PARAM].getValue() == 1.f &&
		loaded.videoBus.id() != module.videoBus.id(), "patch round trip saves settings and bus preference without the capture");

	module.onReset({});
	args.sampleRate = 48000.f;
	args.sampleTime = 1.f / 48000.f;
	module.inputs[module.TRIG_INPUT].channels = 0;
	input(module.AXIS_CV, 0.f);
	input(module.HOLD_INPUT, 0.f);
	input(module.SIGNAL_INPUT, -1.f);
	step(2);
	input(module.SIGNAL_INPUT, 0.f);
	step(1);
	input(module.SIGNAL_INPUT, 1.f);
	step(479);
	std::vector<float> capture;
	check(readWaveform(module.bank.slot(), module.bank.owner(), module.bank.capture(), capture) &&
		capture.size() == 480 && capture[0] == 0.f && capture[1] == 0.2f,
		"open trigger captures exactly at the rising zero crossing");
	module.onReset({});
	input(module.SIGNAL_INPUT, 0.f);
	step(2399);
	check(!module.bank.recording(), "steady input waits before auto triggering");
	step(1);
	check(module.bank.recording(), "steady input auto triggers after 50 ms");
	step(479);
	check(profile() == 0.5f, "recorded silence renders the offset rather than the cold-start zero");
}

void waveformSlotExhaustion() {
	Module::ProcessArgs args{48000.f, 1.f / 48000.f, 0};
	std::array<std::unique_ptr<WaveformBank>, kWaveformSlotCount> occupied;
	for (auto& bank : occupied) bank = std::make_unique<WaveformBank>();
	const uint64_t retired = occupied[0]->owner();
	occupied[0]->start(2, args.sampleRate);
	occupied[0]->push(1.f);
	occupied[0]->push(1.f);
	WaveformSampler module;
	module.outputs[module.BUS_OUTPUT].channels = 1;
	module.outputs[module.CONTOUR_OUTPUT].channels = 1;
	module.params[module.CAPTURE_PARAM].setValue(0.f);
	module.params[module.LENGTH_PARAM].setValue(0.f);
	module.process(args);
	check(!module.bank.slot() && module.videoBus.id() != 0 && module.bank.capture() == 0,
		"waveform slot exhaustion leaves a valid cold bus");
	occupied[0].reset();
	args.frame = 255;
	module.process(args);
	check(module.bank.slot() == 0, "waveform slot claim waits for the retry sample");
	args.frame = 256;
	module.process(args);
	std::vector<float> previous;
	check(module.bank.slot() == 1 && !readWaveform(1, retired, 1, previous),
		"waveform slot retry rejects a capture from its previous owner");

	std::vector<std::unique_ptr<VideoBusOwner>> buses;
	for (int i = 0; i < kVideoBusCount; ++i) buses.push_back(std::make_unique<VideoBusOwner>());
	WaveformSampler blocked;
	blocked.outputs[blocked.CONTOUR_OUTPUT].channels = 1;
	args.frame = 0;
	blocked.process(args);
	check(!blocked.videoBus.id() && blocked.outputs[blocked.CONTOUR_OUTPUT].getVoltage() == 0.f,
		"bus exhaustion sends zero on both waveform outputs");
	int freed = 0;
	for (auto& bus : buses) {
		if (bus->id() > 1) {
			freed = bus->id();
			bus.reset();
			break;
		}
	}
	args.frame = 255;
	blocked.process(args);
	check(!blocked.videoBus.id(), "waveform primary bus does not retry earlier than the 256-sample boundary");
	args.frame = 256;
	blocked.process(args);
	check(blocked.videoBus.id() == freed && blocked.outputs[blocked.CONTOUR_OUTPUT].getVoltage() == 0.f,
		"waveform primary bus recovers independently of its tap");
	int freedTap = 0;
	for (auto& bus : buses) {
		if (bus && bus->id() > 1) {
			freedTap = bus->id();
			bus.reset();
			break;
		}
	}
	for (args.frame = 257; args.frame < 512; ++args.frame) blocked.process(args);
	check(blocked.outputs[blocked.CONTOUR_OUTPUT].getVoltage() == 0.f, "waveform tap waits for its retry");
	blocked.process(args);
	check(blocked.outputs[blocked.CONTOUR_OUTPUT].getVoltage() == static_cast<float>(freedTap),
		"waveform tap takes the newly free ID");
	blocked.outputs[blocked.CONTOUR_OUTPUT].channels = 0;
	blocked.process(args);
	check(!videoBusIsActive(freedTap), "unplugging the waveform tap clears its picture");
	blocked.outputs[blocked.CONTOUR_OUTPUT].channels = 1;
	blocked.process(args);
	check(blocked.outputs[blocked.CONTOUR_OUTPUT].getVoltage() == static_cast<float>(freedTap),
		"repatching the waveform tap uses its existing reservation");
}

void waveformConcurrentModule() {
	using Status = VideoGraphRenderer::Status;
	std::atomic<int> bus{0};
	std::atomic<int> genToken{0};
	std::atomic<bool> done{false};
	std::atomic<unsigned> goodSmall{0}, goodLarge{0}, distinctSmall{0}, distinctLarge{0};
	std::atomic<unsigned> bad{0}, contended{0}, maxRunContended{0}, cycles{0}, unexpectedEmpty{0};
	auto read = [&](int width, int height, std::atomic<unsigned>& good, std::atomic<unsigned>& distinct) {
		VideoGraphRenderer renderer;
		int lastSerial = 0;
		unsigned runContended = 0;
		while (!done.load(std::memory_order_acquire)) {
			const int token = genToken.load(std::memory_order_acquire);
			const int root = bus.load(std::memory_order_acquire);
			if (!root) {
				std::this_thread::yield();
				continue;
			}
			renderer.beginPass();
			SignalView view;
			const auto status = renderer.renderSignal(root, SignalRead::Native, width, height, 0, view);
			if (status == Status::Cycle) {
				cycles.fetch_add(1, std::memory_order_relaxed);
				continue;
			}
			if (status == Status::Contended) {
				contended.fetch_add(1, std::memory_order_relaxed);
				++runContended;
				unsigned prev = maxRunContended.load(std::memory_order_relaxed);
				while (runContended > prev && !maxRunContended.compare_exchange_weak(prev, runContended, std::memory_order_relaxed)) {}
				std::this_thread::yield();
				continue;
			}
			runContended = 0;
			if (status == Status::Empty) {
				if (token > 0 && genToken.load(std::memory_order_acquire) == token)
					unexpectedEmpty.fetch_add(1, std::memory_order_relaxed);
				continue;
			}
			const float value = view.c[0][0];
			const bool uniform = std::all_of(view.c[0], view.c[0] + view.pixels,
				[value](float s) { return s == value; });
			if (!uniform) {
				bad.fetch_add(1, std::memory_order_relaxed);
				continue;
			}
			if (value == 0.f) continue;
			const int serial = static_cast<int>(std::lround(value * 1000.f));
			const float expected = storeSignal((serial * 0.005f) * 0.2f);
			if (serial < 1 || serial > 12 * 64 || std::abs(value - expected) > 1e-6f || serial < lastSerial) {
				bad.fetch_add(1, std::memory_order_relaxed);
				continue;
			}
			if (serial > lastSerial) {
				lastSerial = serial;
				distinct.fetch_add(1, std::memory_order_relaxed);
			}
			good.fetch_add(1, std::memory_order_relaxed);
		}
	};

	std::thread small(read, 320, 240, std::ref(goodSmall), std::ref(distinctSmall));
	std::thread large(read, 640, 480, std::ref(goodLarge), std::ref(distinctLarge));
	for (int generation = 0; generation < 12; ++generation) {
		WaveformSampler module;
		module.params[module.CAPTURE_PARAM].setValue(0.f);
		module.params[module.LENGTH_PARAM].setValue(generation % 2 == 0 ? 0.f : 0.5f);
		module.params[module.GAIN_PARAM].setValue(1.f);
		module.params[module.OFFSET_PARAM].setValue(0.f);
		module.outputs[module.BUS_OUTPUT].channels = 1;
		const int length = generation % 2 == 0 ? 24 : 480;
		Module::ProcessArgs args{48000.f, 1.f / 48000.f, 0};
		const int firstSerial = generation * 64 + 1;
		patch(module.inputs[module.SIGNAL_INPUT], firstSerial * 0.005f);
		module.process(args);
		++args.frame;
		bus.store(module.videoBus.id(), std::memory_order_release);
		genToken.store(generation + 1, std::memory_order_release);
		for (int capture = 0; capture < 36; ++capture) {
			const int serial = generation * 64 + capture + 1;
			patch(module.inputs[module.SIGNAL_INPUT], serial * 0.005f);
			patch(module.inputs[module.HOLD_INPUT], capture % 7 == 0 ? 2.f : 0.f);
			for (int i = 0; i < length; ++i, ++args.frame) {
				module.process(args);
				if ((args.frame & 7) == 0) std::this_thread::yield();
			}
			if (capture % 4 == 1) std::this_thread::sleep_for(std::chrono::microseconds(250));
		}
		// Keep bus id published across destruction on odd generations to exercise owner reuse.
		genToken.store(0, std::memory_order_release);
		if (generation % 2 == 0) bus.store(0, std::memory_order_release);
	}
	done.store(true, std::memory_order_release);
	small.join();
	large.join();
	const unsigned totalGood = goodSmall.load() + goodLarge.load();
	const bool ok = goodSmall.load() > 0 && goodLarge.load() > 0 &&
		distinctSmall.load() >= 10 && distinctLarge.load() >= 10 &&
		bad.load() == 0 && cycles.load() == 0 && unexpectedEmpty.load() == 0 &&
		// A freeze shows as runs in the thousands. Short runs depend on how the scheduler
		// interleaves the spinning writer, so the bound is loose: 12 was seen under load.
		maxRunContended.load() <= 64 && contended.load() * 10 <= totalGood;
	if (!ok) {
		std::fprintf(stderr, "waveformConcurrentModule: goodSmall=%u goodLarge=%u distinctSmall=%u distinctLarge=%u bad=%u cycles=%u contended=%u maxRunContended=%u unexpectedEmpty=%u\n",
			goodSmall.load(), goodLarge.load(), distinctSmall.load(), distinctLarge.load(),
			bad.load(), cycles.load(), contended.load(), maxRunContended.load(), unexpectedEmpty.load());
	}
	check(ok,
		"concurrent waveform readers see monotonic, non-torn captures without contention freeze through hold and owner reuse");
}

void logicRoundTrip(bool reverse) {
	using L = VideoLogic;
	VideoBusOwner source;
	CoordinateParams ramp;
	videoBusPublishCoordinate(source.id(), ramp);
	L quant, bits;
	Module::ProcessArgs args{48000.f, 1.f / 48000.f, 0};
	for (int i = 1; i < L::OUTPUTS_LEN; ++i) quant.outputs[i].channels = 1;
	patch(quant.inputs[L::A_INPUT], source.voltage());
	bits.params[L::OP_PARAM].setValue(1.f);
	bits.params[L::PALETTE_PARAM].setValue(0.f);
	for (int i = 0; i < 5; ++i, ++args.frame) {
		const auto processBits = [&] {
			patch(bits.inputs[L::A_INPUT], quant.outputs[L::BIT_0_OUTPUT].getVoltage());
			patch(bits.inputs[L::B_INPUT], quant.outputs[L::BIT_2_OUTPUT].getVoltage());
			patch(bits.inputs[L::C_INPUT], quant.outputs[L::BIT_1_OUTPUT].getVoltage());
			bits.process(args);
		};
		if (reverse) processBits();
		quant.process(args);
		if (!reverse) processBits();
	}
	VideoGraphRenderer renderer;
	renderer.beginPass();
	SignalView render;
	bool matches = renderer.renderSignalInPass(bits.videoBus.id(), SignalRead::Native, 8, 3, render) ==
		VideoGraphRenderer::Status::Ok && render.channels == 1;
	for (int i = 0; matches && i < 24; ++i) {
		const int codes[] = {0, 4, 1, 5, 2, 6, 3, 7};
		matches = std::abs(render.c[0][i] - codes[i % 8] / 7.f) < 1e-6f;
	}
	check(matches, "bit plane round trip with a permutation, in either module order");

	quant.custom[3].store(0x56f0ab);
	json_t* saved = quant.dataToJson();
	bits.dataFromJson(saved);
	json_decref(saved);
	check(bits.custom[3].load() == 0x56f0ab, "custom RGB saves with all channels in order");
	bits.onReset({});
	check(bits.custom[3].load() == video_logic::defaultPalette[3], "initialize restores custom entries");

	patch(quant.inputs[L::OP_CV], 1.f);
	patch(quant.inputs[L::PALETTE_CV], 2.f);
	quant.onBypass({});
	quant.processBypass(args);
	check(quant.paramQuantities[L::OP_PARAM]->getDisplayValueString() == "BITS" &&
		quant.paramQuantities[L::PALETTE_PARAM]->getDisplayValueString() == "CUSTOM" &&
		quant.outputs[L::BUS_OUTPUT].getVoltage() == source.voltage() &&
		quant.outputs[L::BIT_0_OUTPUT].getVoltage() == 0.f && quant.outputs[L::BIT_1_OUTPUT].getVoltage() == 0.f &&
		quant.outputs[L::BIT_2_OUTPUT].getVoltage() == 0.f, "logic bypass forwards A, blanks taps and follows selector CV");

	for (int input = L::RESET_INPUT; input < L::INPUTS_LEN; ++input)
		patch(quant.inputs[input], input % 2 ? std::numeric_limits<float>::infinity() :
			std::numeric_limits<float>::quiet_NaN());
	quant.process(args);
	VideoBusNode node;
	check(videoBusReadNode(quant.videoBus.id(), node) && node.videoLogic.op == LogicOp::Quant &&
		node.videoLogic.palette == LogicPalette::Rgb && node.videoLogic.divide == 8 && node.videoLogic.threshold == 0.5f &&
		node.videoLogic.cycle == 0 && node.videoLogic.hue == 0.f && node.videoLogic.saturation == 1.f,
		"nonfinite logic CV does not affect parameters");
}

void logicClockAndReuse() {
	using L = VideoLogic;
	auto logic = std::make_unique<L>();
	VideoGraphRenderer renderer;
	Module::ProcessArgs args{96000.f, 1.f / 96000.f, 0};
	const int bus = logic->videoBus.id();
	const auto configure = [](L& l) {
		l.params[L::OP_PARAM].setValue(7.f);
		l.params[L::CLOCK_PARAM].setValue(2.f);
		l.params[L::DIVIDE_PARAM].setValue(1.f);
		l.params[L::PALETTE_PARAM].setValue(0.f);
	};
	const auto read = [&](int code) {
		renderer.beginPass();
		SignalView view;
		return renderer.renderSignalInPass(bus, SignalRead::Native, 80, 60, view) == VideoGraphRenderer::Status::Ok &&
			view.channels == 1 && std::abs(view.c[0][0] - code / 7.f) < 1e-6f;
	};
	configure(*logic);
	logic->process(args);
	args.frame = 3204;
	logic->process(args);
	check(read(2), "frame count follows elapsed audio fields before its first read");
	args.sampleRate = 48000.f;
	args.sampleTime = 1.f / args.sampleRate;
	logic->process(args);
	check(read(2), "switch to 48 kHz keeps the current field");
	args.frame += 801;
	logic->process(args);
	check(read(3), "the next field advances at the new sample rate");
	args.sampleRate = 44100.f;
	args.sampleTime = 1.f / args.sampleRate;
	logic->process(args);
	check(read(3), "switch to 44.1 kHz keeps the current field");
	patch(logic->inputs[L::RESET_INPUT], 1.9f);
	logic->process(args);
	check(read(3), "reset uses a 2 V rising threshold");
	patch(logic->inputs[L::RESET_INPUT], 2.1f);
	logic->process(args);
	check(read(0), "reset clears an already rendered grid in the same field");
	args.frame += 736;
	logic->process(args);
	check(read(1), "frame count starts again after reset");
	logic.reset();
	logic = std::make_unique<L>();
	logic->videoBus.claimPreferred(bus);
	configure(*logic);
	logic->process(args);
	check(logic->videoBus.id() == bus && read(0), "new incarnation cannot inherit a deleted instance's grid");
}

void logicConcurrentModule() {
	using L = VideoLogic;
	std::atomic<int> bus{0};
	std::atomic<bool> done{false};
	std::array<std::atomic<unsigned>, 2> reads{};
	std::atomic<unsigned> bad{0};
	auto reader = [&](int index, int w, int h) {
		VideoGraphRenderer graph;
		while (!done.load(std::memory_order_acquire)) {
			const int id = bus.load(std::memory_order_acquire);
			if (id == 0) {
				std::this_thread::yield();
				continue;
			}
			graph.beginPass();
			SignalView view;
			if (graph.renderSignalInPass(id, SignalRead::Native, w, h, view) != VideoGraphRenderer::Status::Ok) continue;
			if (view.channels == 1) {
				const float v = view.c[0][0];
				const int code = static_cast<int>(std::round(v * 7.f));
				if (code > 7 || code < 0 || std::abs(v - code / 7.f) > 1e-6f ||
					!std::all_of(view.c[0], view.c[0] + view.pixels, [v](float cell) { return cell == v; })) ++bad;
				else if (code > 0) ++reads[index];
			}
			else if (view.channels == 3) {
				bool ok = true;
				for (int c = 0; c < 3; ++c) {
					const float v = view.c[c][0];
					ok &= v >= 0.f && v <= 1.f &&
						std::all_of(view.c[c], view.c[c] + view.pixels, [v](float cell) { return cell == v; });
				}
				if (!ok) ++bad;
				else ++reads[index];
			}
			else ++bad;
		}
	};
	std::thread small(reader, 0, 320, 240);
	std::thread large(reader, 1, 640, 480);
	for (int run = 0; run < 4; ++run) {
		L logic;
		logic.params[L::OP_PARAM].setValue(7.f);
		logic.params[L::CLOCK_PARAM].setValue(2.f);
		logic.params[L::DIVIDE_PARAM].setValue(1.f);
		// Alternate Grey (checks exact codes) and Custom (exercises concurrent palette edits under TSan).
		logic.params[L::PALETTE_PARAM].setValue(run % 2 == 0 ? 0.f : 3.f);
		Module::ProcessArgs args{48000.f, 1.f / 48000.f, 0};
		logic.process(args);
		bus.store(logic.videoBus.id(), std::memory_order_release);
		std::atomic<bool> editDone{false};
		std::thread paletteEditor([&] {
			uint32_t step = 0;
			while (!editDone.load(std::memory_order_acquire)) {
				const size_t idx = step & 7u;
				const uint32_t rgb = ((step * 37u) & 255u) << 16 | ((step * 73u) & 255u) << 8 | ((step * 109u) & 255u);
				logic.custom[idx].store(rgb, std::memory_order_relaxed);
				++step;
				if ((step & 15u) == 0) std::this_thread::yield();
			}
		});
		for (int field = 0; field < 25; ++field) {
			patch(logic.inputs[L::RESET_INPUT], field % 9 == 0 ? 5.f : 0.f);
			for (int i = 0; i < 801; ++i, ++args.frame) logic.process(args);
			if (field % 5 == 4) std::this_thread::sleep_for(std::chrono::milliseconds(2));
		}
		editDone.store(true, std::memory_order_release);
		paletteEditor.join();
		bus.store(0, std::memory_order_release);
	}
	done.store(true, std::memory_order_release);
	small.join();
	large.join();
	check(reads[0] > 0 && reads[1] > 0 && bad == 0,
		"two renderer threads get whole field state during audio-rate publication, concurrent custom palette edits, reset and owner reuse");
}

void waveformRotatedModule(bool reverse) {
	using W = WaveformSampler;
	CoordinateProcessor coordinates;
	W sampler, reference;
	coordinates.params[coordinates.ROTATE_PARAM].setValue(0.25f);
	coordinates.outputs[coordinates.Y_OUTPUT].channels = 1;
	for (auto* module : {&sampler, &reference}) {
		module->params[W::LENGTH_PARAM].setValue(0.f);
		module->params[W::CAPTURE_PARAM].setValue(0.f);
		module->params[W::GAIN_PARAM].setValue(1.f);
		module->params[W::OFFSET_PARAM].setValue(0.f);
	}
	reference.params[W::AXIS_PARAM].setValue(1.f);
	Module::ProcessArgs args{48000.f, 1.f / 48000.f, 0};
	for (; args.frame < 72; ++args.frame) {
		const float volts = -4.f + 8.f * (args.frame % 24) / 23.f;
		patch(sampler.inputs[W::SIGNAL_INPUT], volts);
		patch(reference.inputs[W::SIGNAL_INPUT], volts);
		const auto sample = [&] {
			patch(sampler.inputs[W::X_INPUT], coordinates.outputs[coordinates.X_OUTPUT].getVoltage());
			patch(sampler.inputs[W::Y_INPUT], coordinates.outputs[coordinates.Y_OUTPUT].getVoltage());
			sampler.process(args);
			reference.process(args);
		};
		if (reverse) sample();
		coordinates.process(args);
		if (!reverse) sample();
	}
	VideoGraphRenderer renderer;
	renderer.beginPass();
	SignalView rotated, down;
	const bool ok = renderer.renderSignalInPass(sampler.videoBus.id(), SignalRead::Native, 101, 101, rotated) ==
		VideoGraphRenderer::Status::Ok && renderer.renderSignalInPass(reference.videoBus.id(), SignalRead::Native, 101, 101, down) ==
		VideoGraphRenderer::Status::Ok;
	bool equivalent = ok && rotated.channels == 1 && down.channels == 1;
	for (int y = 0; equivalent && y < 101; ++y)
		for (int x = 0; equivalent && x < 101; ++x)
			equivalent = std::abs(rotated.c[0][y * 101 + x] - down.c[0][(100 - y) * 101 + x]) < 1e-5f;
	check(equivalent && rotated.c[0][0] != rotated.c[0][101 * 100],
		"real quarter-turned coordinates send Across up the screen in either module order");
}

void logicInputFreeCrossSize() {
	using L = VideoLogic;
	const vclock::Clock c48(48000.0, video_logic::gridHeight);
	auto frameAtField = [&](int f) {
		return static_cast<int64_t>(std::ceil(c48.fieldStartFrame(f)));
	};
	auto renderGrid = [](VideoGraphRenderer& r, int bus, int w, int h) {
		r.beginPass();
		SignalView v;
		const bool ok = r.renderSignalInPass(bus, SignalRead::Native, w, h, v) == VideoGraphRenderer::Status::Ok &&
			v.channels == 1;
		std::vector<int> codes;
		if (ok) {
			codes.resize(static_cast<size_t>(w) * h);
			for (size_t i = 0; i < codes.size(); ++i) codes[i] = static_cast<int>(std::lround(v.c[0][i] * 7.f));
		}
		return codes;
	};
	auto match2x = [](const std::vector<int>& small, const std::vector<int>& big) {
		if (small.size() != 320u * 240u || big.size() != 640u * 480u) return false;
		for (int y = 0; y < 480; ++y)
			for (int x = 0; x < 640; ++x)
				if (big[y * 640 + x] != small[(y / 2) * 320 + (x / 2)]) return false;
		return true;
	};
	auto match3x = [](const std::vector<int>& small, const std::vector<int>& big) {
		if (small.size() != 320u * 240u || big.size() != 960u * 720u) return false;
		for (int y = 0; y < 240; ++y)
			for (int x = 0; x < 320; ++x)
				if (big[(3 * y + 1) * 960 + (3 * x + 1)] != small[y * 320 + x]) return false;
		return true;
	};

	// 1) FRAME COUNT with DIVIDE changed mid-run and by CV, late-opened size & skipped fields.
	{
		L logic;
		logic.params[L::OP_PARAM].setValue(7.f);
		logic.params[L::CLOCK_PARAM].setValue(2.f);
		logic.params[L::DIVIDE_PARAM].setValue(10.f);
		logic.params[L::PALETTE_PARAM].setValue(0.f);
		VideoGraphRenderer cont, skipper;
		int f = 0;
		logic.process({48000.f, 1.f / 48000.f, frameAtField(0)});
		renderGrid(cont, logic.videoBus.id(), 320, 240);
		renderGrid(skipper, logic.videoBus.id(), 640, 480);
		// 15 fields at DIVIDE 10 -> 1 step (at field 10), phase 5.
		for (f = 1; f <= 15; ++f) {
			logic.process({48000.f, 1.f / 48000.f, frameAtField(f)});
			renderGrid(cont, logic.videoBus.id(), 320, 240);
		}
		// Now change DIVIDE to 3 via knob + CV (knob 1 + CV such that round(1 + 6.3*v) = 3 -> v = 2/6.3).
		logic.params[L::DIVIDE_PARAM].setValue(1.f);
		patch(logic.inputs[L::DIVIDE_CV], 2.f / 6.3f);
		// Field 16: phase 5 >= 3 -> completes cycle (+1 step -> code 2, phase 0).
		// Fields 17..22 (6 fields at DIVIDE 3): +2 steps -> code 4, phase 0.
		// Fields 23..24 (2 fields): phase 2, code 4.
		for (f = 16; f <= 24; ++f) {
			logic.process({48000.f, 1.f / 48000.f, frameAtField(f)});
			renderGrid(cont, logic.videoBus.id(), 320, 240);
		}
		// Advance to field 200 (176 more fields at DIVIDE 3: 2 + 176 = 178 -> 59 steps, phase 1 -> (4+59)&7 = 7).
		for (f = 25; f <= 200; ++f) {
			logic.process({48000.f, 1.f / 48000.f, frameAtField(f)});
			renderGrid(cont, logic.videoBus.id(), 320, 240);
			if (f % 17 == 0) renderGrid(skipper, logic.videoBus.id(), 640, 480);
		}
		VideoGraphRenderer late;
		const auto gCont = renderGrid(cont, logic.videoBus.id(), 320, 240);
		const auto gSkip = renderGrid(skipper, logic.videoBus.id(), 640, 480);
		const auto gLate = renderGrid(late, logic.videoBus.id(), 960, 720);
		check(!gCont.empty() && gCont[0] == 7 && match2x(gCont, gSkip) && match3x(gCont, gLate),
			"input-free FRAME COUNT is history-true across DIVIDE/CV changes, skipped fields and a 200-field-late size");
	}

	// 2) "LFSR Stripes" preset settings (SHIFT, PIXEL, DIVIDE 14, CARRY On): 76,800 mod 98 = 66.
	{
		L logic;
		logic.params[L::OP_PARAM].setValue(8.f);
		logic.params[L::CLOCK_PARAM].setValue(0.f);
		logic.params[L::DIVIDE_PARAM].setValue(14.f);
		logic.params[L::CARRY_PARAM].setValue(1.f);
		logic.params[L::PALETTE_PARAM].setValue(0.f);
		VideoGraphRenderer cont, skipper;
		logic.process({48000.f, 1.f / 48000.f, frameAtField(0)});
		const auto f0 = renderGrid(cont, logic.videoBus.id(), 320, 240);
		renderGrid(skipper, logic.videoBus.id(), 640, 480);
		check(!f0.empty() && f0[0] == 1 && f0[13] == 1 && f0[14] == 2,
			"LFSR Stripes field 0 starts at 1 for 14 cells then 2");
		logic.process({48000.f, 1.f / 48000.f, frameAtField(1)});
		const auto f1 = renderGrid(cont, logic.videoBus.id(), 320, 240);
		// 76800 = 5485*14 + 10; 5485 % 7 = 4 -> 1->2->5->3->7, phase 10 (4 cells of 7 then 6).
		check(!f1.empty() && f1[0] == 7 && f1[3] == 7 && f1[4] == 6,
			"LFSR Stripes field 1 matches hand-worked carry (code 7 for 4 cells then 6)");
		logic.process({48000.f, 1.f / 48000.f, frameAtField(2)});
		const auto f2 = renderGrid(cont, logic.videoBus.id(), 320, 240);
		// 76810 = 5486*14 + 6; 5486 % 7 = 5 -> 7->6->4->1->2->5, phase 6 (8 cells of 5 then 3).
		check(!f2.empty() && f2[0] == 5 && f2[7] == 5 && f2[8] == 3,
			"LFSR Stripes field 2 matches hand-worked carry (code 5 for 8 cells then 3)");
		const auto f2Skip = renderGrid(skipper, logic.videoBus.id(), 640, 480);
		VideoGraphRenderer late;
		for (int f = 3; f <= 200; ++f) {
			logic.process({48000.f, 1.f / 48000.f, frameAtField(f)});
			renderGrid(cont, logic.videoBus.id(), 320, 240);
		}
		const auto f200Cont = renderGrid(cont, logic.videoBus.id(), 320, 240);
		const auto f200Skip = renderGrid(skipper, logic.videoBus.id(), 640, 480);
		const auto f200Late = renderGrid(late, logic.videoBus.id(), 960, 720);
		check(match2x(f2, f2Skip) && match2x(f200Cont, f200Skip) && match3x(f200Cont, f200Late),
			"LFSR Stripes matches across skipped fields and a 200-field-late size");
	}

	// 3) COUNT PIXEL CARRY On (DIVIDE 14) + COUNT & SHIFT LINE CARRY On (DIVIDE 7) worked by hand.
	{
		L logic;
		logic.params[L::OP_PARAM].setValue(7.f);
		logic.params[L::CLOCK_PARAM].setValue(0.f);
		logic.params[L::DIVIDE_PARAM].setValue(14.f);
		logic.params[L::CARRY_PARAM].setValue(1.f);
		logic.params[L::PALETTE_PARAM].setValue(0.f);
		VideoGraphRenderer a, b;
		logic.process({48000.f, 1.f / 48000.f, frameAtField(0)});
		renderGrid(a, logic.videoBus.id(), 320, 240);
		logic.process({48000.f, 1.f / 48000.f, frameAtField(1)});
		// 76800 = 5485*14 + 10; 5485 & 7 = 5; 4 cells of 5 then 6.
		const auto g1 = renderGrid(a, logic.videoBus.id(), 320, 240);
		const auto g1Late = renderGrid(b, logic.videoBus.id(), 640, 480);
		check(!g1.empty() && g1[0] == 5 && g1[3] == 5 && g1[4] == 6 && match2x(g1, g1Late),
			"COUNT PIXEL CARRY field 1 matches hand-worked codes and late-opened size");
		logic.process({48000.f, 1.f / 48000.f, frameAtField(2)});
		// 76810 = 5486*14 + 6; (5 + 5486) & 7 = 3; 8 cells of 3 then 4.
		const auto g2 = renderGrid(a, logic.videoBus.id(), 320, 240);
		check(!g2.empty() && g2[0] == 3 && g2[7] == 3 && g2[8] == 4,
			"COUNT PIXEL CARRY field 2 matches hand-worked codes");

		// COUNT LINE CARRY On, DIVIDE 7.
		logic.params[L::CLOCK_PARAM].setValue(1.f);
		logic.params[L::DIVIDE_PARAM].setValue(7.f);
		logic.process({48000.f, 1.f / 48000.f, frameAtField(3)}); // Epoch clear on clock change.
		logic.process({48000.f, 1.f / 48000.f, frameAtField(4)});
		// 240 = 34*7 + 2; 34 & 7 = 2; rows 0..4 = 2, row 5 = 3.
		const auto l1 = renderGrid(a, logic.videoBus.id(), 320, 240);
		VideoGraphRenderer c;
		const auto l1Late = renderGrid(c, logic.videoBus.id(), 640, 480);
		check(!l1.empty() && l1[0] == 2 && l1[4 * 320] == 2 && l1[5 * 320] == 3 && match2x(l1, l1Late),
			"COUNT LINE CARRY field 1 matches hand-worked rows and late-opened size");
		logic.process({48000.f, 1.f / 48000.f, frameAtField(5)});
		// 242 = 34*7 + 4; (2 + 34) & 7 = 4; rows 0..2 = 4, row 3 = 5.
		const auto l2 = renderGrid(a, logic.videoBus.id(), 320, 240);
		check(!l2.empty() && l2[0] == 4 && l2[2 * 320] == 4 && l2[3 * 320] == 5,
			"COUNT LINE CARRY field 2 matches hand-worked rows");

		// SHIFT LINE CARRY On, DIVIDE 7.
		logic.params[L::OP_PARAM].setValue(8.f);
		logic.process({48000.f, 1.f / 48000.f, frameAtField(6)}); // Epoch clear on op change.
		logic.process({48000.f, 1.f / 48000.f, frameAtField(7)});
		// 240 = 34*7 + 2; 34 % 7 = 6; 1->2->5->3->7->6->4; rows 0..4 = 4, row 5 = 1.
		const auto sl1 = renderGrid(a, logic.videoBus.id(), 320, 240);
		VideoGraphRenderer d;
		const auto sl1Late = renderGrid(d, logic.videoBus.id(), 640, 480);
		check(!sl1.empty() && sl1[0] == 4 && sl1[4 * 320] == 4 && sl1[5 * 320] == 1 && match2x(sl1, sl1Late),
			"SHIFT LINE CARRY field 1 matches hand-worked rows and late-opened size");
		logic.process({48000.f, 1.f / 48000.f, frameAtField(8)});
		// 242 = 34*7 + 4; 34 % 7 = 6; 4->1->2->5->3->7->6; rows 0..2 = 6, row 3 = 4.
		const auto sl2 = renderGrid(a, logic.videoBus.id(), 320, 240);
		check(!sl2.empty() && sl2[0] == 6 && sl2[2 * 320] == 6 && sl2[3 * 320] == 4,
			"SHIFT LINE CARRY field 2 matches hand-worked rows");
	}
}

void smallDefectsBatchC() {
	const Module::ProcessArgs args{48000.f, 1.f / 48000.f, 0};
	// 1) WaveformSampler shownAxis stale after onReset() and dataFromJson() until audio runs.
	{
		WaveformSampler sampler;
		sampler.params[sampler.AXIS_PARAM].setValue(2.f);
		sampler.process(args);
		check(sampler.getParamQuantity(sampler.AXIS_PARAM)->getDisplayValueString() == "RADIAL",
			"WaveformSampler axis readout shows RADIAL before reset");
		sampler.onReset({});
		check(sampler.getParamQuantity(sampler.AXIS_PARAM)->getDisplayValueString() == "ACROSS",
			"WaveformSampler shownAxis updates immediately on onReset without waiting for process");

		sampler.params[sampler.AXIS_PARAM].setValue(3.f);
		json_t* savedParams = sampler.paramsToJson();
		json_t* savedData = sampler.dataToJson();
		WaveformSampler loaded;
		loaded.paramsFromJson(savedParams);
		loaded.dataFromJson(savedData);
		json_decref(savedParams);
		json_decref(savedData);
		check(loaded.getParamQuantity(loaded.AXIS_PARAM)->getDisplayValueString() == "ANGLE",
			"WaveformSampler shownAxis updates immediately on dataFromJson without waiting for process");
	}

	// 2) VideoLogic RESET Schmitt state followed during processBypass without acting on it.
	{
		using L = VideoLogic;
		L logic;
		logic.params[L::OP_PARAM].setValue(7.f);
		logic.params[L::CLOCK_PARAM].setValue(2.f);
		logic.params[L::DIVIDE_PARAM].setValue(1.f);
		Module::ProcessArgs a{48000.f, 1.f / 48000.f, 0};
		logic.process(a);
		a.frame += 801 * 3;
		patch(logic.inputs[L::RESET_INPUT], 5.f);
		logic.process(a); // Arms Schmitt high and resets.
		VideoBusNode beforeBypass;
		videoBusReadNode(logic.videoBus.id(), beforeBypass);
		const uint32_t clearBefore = beforeBypass.videoLogic.clearCounter;
		// Bypass, drop RESET low while bypassed, then un-bypass and raise RESET high.
		logic.onBypass({});
		patch(logic.inputs[L::RESET_INPUT], 0.f);
		++a.frame;
		logic.processBypass(a);
		patch(logic.inputs[L::RESET_INPUT], 5.f);
		++a.frame;
		logic.process(a);
		VideoBusNode afterUnbypass;
		videoBusReadNode(logic.videoBus.id(), afterUnbypass);
		check(afterUnbypass.videoLogic.clearCounter == clearBefore + 1,
			"VideoLogic RESET rising edge straddling un-bypass is not missed");

		// Rising edge occurring during bypass must not fire on un-bypass.
		patch(logic.inputs[L::RESET_INPUT], 0.f);
		++a.frame;
		logic.process(a);
		videoBusReadNode(logic.videoBus.id(), beforeBypass);
		const uint32_t clearBefore2 = beforeBypass.videoLogic.clearCounter;
		logic.onBypass({});
		patch(logic.inputs[L::RESET_INPUT], 5.f);
		++a.frame;
		logic.processBypass(a);
		++a.frame;
		logic.process(a);
		videoBusReadNode(logic.videoBus.id(), afterUnbypass);
		check(afterUnbypass.videoLogic.clearCounter == clearBefore2,
			"VideoLogic RESET rising while bypassed does not spuriously fire on un-bypass");
	}

	// 3) Out-of-range / fractional switch parameters round and clamp safely.
	{
		WaveformSampler sampler;
		sampler.params[sampler.CAPTURE_PARAM].setValue(99.f); // Must clamp to Hold (2), not record.
		sampler.params[sampler.EDGE_PARAM].setValue(-5.f);    // Must clamp to Wrap (0).
		sampler.params[sampler.CONTOUR_PARAM].setValue(1.6f); // Must round to Signed (2).
		sampler.params[sampler.LENGTH_PARAM].setValue(0.f);
		Module::ProcessArgs a{48000.f, 1.f / 48000.f, 0};
		for (int i = 0; i < 30; ++i, ++a.frame) sampler.process(a);
		VideoBusNode node;
		check(videoBusReadNode(sampler.videoBus.id(), node) &&
			!sampler.bank.capture() && !sampler.bank.recording() &&
			node.waveformSampler.edge == WaveformEdge::Wrap &&
			node.waveformSampler.contour == WaveformContour::Signed,
			"WaveformSampler switch parameters round and clamp to valid ranges");

		sampler.params[sampler.CAPTURE_PARAM].setValue(-4.f); // Clamps to Free (0) -> captures.
		sampler.params[sampler.EDGE_PARAM].setValue(9.f);     // Clamps to Mirror (2).
		sampler.params[sampler.CONTOUR_PARAM].setValue(-2.f); // Clamps to Fill (0).
		for (int i = 0; i < 30; ++i, ++a.frame) sampler.process(a);
		check(videoBusReadNode(sampler.videoBus.id(), node) &&
			sampler.bank.capture() != 0 &&
			node.waveformSampler.edge == WaveformEdge::Mirror &&
			node.waveformSampler.contour == WaveformContour::Fill,
			"WaveformSampler lower/upper switch clamps match Free, Mirror and Fill");

		VideoLogic logic;
		logic.params[logic.CLOCK_PARAM].setValue(99.f);
		logic.process(args);
		check(videoBusReadNode(logic.videoBus.id(), node) && node.videoLogic.clock == LogicClock::Frame,
			"VideoLogic CLOCK clamps high out-of-range values to Frame");
		logic.params[logic.CLOCK_PARAM].setValue(-3.f);
		logic.process(args);
		check(videoBusReadNode(logic.videoBus.id(), node) && node.videoLogic.clock == LogicClock::Pixel,
			"VideoLogic CLOCK clamps negative values to Pixel");
		logic.params[logic.CLOCK_PARAM].setValue(0.6f);
		logic.process(args);
		check(videoBusReadNode(logic.videoBus.id(), node) && node.videoLogic.clock == LogicClock::Line,
			"VideoLogic CLOCK rounds fractional values to nearest setting");
	}

	// 4) Presets must not destroy user work; patch load and reset still behave as before.
	{
		Plugin plugin;
		plugin.slug = "VideoResearchUnit";
		modelWaveformSampler->plugin = &plugin;
		modelVideoLogic->plugin = &plugin;
		plugin.models.push_back(modelWaveformSampler);
		plugin.models.push_back(modelVideoLogic);
		rack::plugin::plugins.push_back(&plugin);

		WaveformSampler sampler;
		sampler.model = modelWaveformSampler;
		sampler.params[sampler.CAPTURE_PARAM].setValue(0.f);
		sampler.params[sampler.LENGTH_PARAM].setValue(0.f);
		Module::ProcessArgs a{48000.f, 1.f / 48000.f, 0};
		patch(sampler.inputs[sampler.SIGNAL_INPUT], 5.f);
		for (int i = 0; i < 24; ++i, ++a.frame) sampler.process(a);
		const uint64_t cap = sampler.bank.capture();
		check(cap != 0, "WaveformSampler has an active capture before preset load");

		json_t* preset = json_pack("{s:s,s:s,s:[],s:{}}", "plugin", "VideoResearchUnit",
			"model", "WaveformSampler", "params", "data");
		sampler.fromJson(preset);
		json_decref(preset);
		check(sampler.bank.capture() == cap, "loading a WaveformSampler preset via fromJson preserves its capture");

		json_t* emptyData = json_object();
		sampler.dataFromJson(emptyData);
		json_decref(emptyData);
		check(sampler.bank.capture() == cap, "loading empty preset data preserves WaveformSampler capture");

		json_t* patchData = json_pack("{s:i}", "busId", sampler.videoBus.id());
		sampler.dataFromJson(patchData);
		json_decref(patchData);
		check(sampler.bank.capture() == 0, "patch load dataFromJson still clears WaveformSampler capture");

		for (int i = 0; i < 24; ++i, ++a.frame) sampler.process(a);
		check(sampler.bank.capture() != 0, "WaveformSampler recaptures after patch load");
		sampler.onReset({});
		check(sampler.bank.capture() == 0, "onReset still clears WaveformSampler capture");

		VideoLogic logic;
		logic.model = modelVideoLogic;
		logic.custom[2].store(0x123456u, std::memory_order_relaxed);
		json_t* presetNoPalette = json_pack("{s:s,s:s,s:[],s:{}}", "plugin", "VideoResearchUnit",
			"model", "VideoLogic", "params", "data");
		logic.fromJson(presetNoPalette);
		json_decref(presetNoPalette);
		check(logic.custom[2].load(std::memory_order_relaxed) == 0x123456u,
			"loading a VideoLogic preset without a palette key leaves the custom palette alone");

		json_t* emptyLogicData = json_object();
		logic.dataFromJson(emptyLogicData);
		json_decref(emptyLogicData);
		check(logic.custom[2].load(std::memory_order_relaxed) == 0x123456u,
			"dataFromJson without palette or busId leaves VideoLogic custom palette alone");

		json_t* patchNoPalette = json_pack("{s:i}", "busId", logic.videoBus.id());
		logic.dataFromJson(patchNoPalette);
		json_decref(patchNoPalette);
		check(logic.custom[2].load(std::memory_order_relaxed) == video_logic::defaultPalette[2],
			"patch load without palette key still restores VideoLogic default palette");

		logic.custom[2].store(0xabcdefu, std::memory_order_relaxed);
		logic.onReset({});
		check(logic.custom[2].load(std::memory_order_relaxed) == video_logic::defaultPalette[2],
			"onReset still restores VideoLogic default palette");

		rack::plugin::plugins.pop_back();
		modelWaveformSampler->plugin = nullptr;
		modelVideoLogic->plugin = nullptr;
	}
}

void waveformFiniteCvScaling() {
	using W = WaveformSampler;
	W sampler;
	const Module::ProcessArgs args{48000.f, 1.f / 48000.f, 0};
	// Defaults: LENGTH=0.5, AXIS=0, SCALE=0, PHASE=0, GAIN=0.5, OFFSET=0.5.
	patch(sampler.inputs[W::LENGTH_CV], 5.f);  // +0.5 -> length = 1.0 -> 9600 samples at 48 kHz
	patch(sampler.inputs[W::AXIS_CV], 2.f);    // +2 -> Radial (2)
	patch(sampler.inputs[W::SCALE_CV], 2.f);   // +1.0 octave -> scale = 1.0 (2x)
	patch(sampler.inputs[W::PHASE_CV], 2.5f);  // +0.5 waveform widths -> phase = 0.5
	patch(sampler.inputs[W::GAIN_CV], 2.5f);   // +0.5 -> gain = 1.0
	patch(sampler.inputs[W::OFFSET_CV], -2.5f); // -0.5 -> offset = 0.0
	sampler.process(args);
	VideoBusNode node;
	check(videoBusReadNode(sampler.videoBus.id(), node) &&
		sampler.targetSamples == 9600 &&
		node.waveformSampler.axis == WaveformAxis::Radial &&
		std::abs(node.waveformSampler.scale - 1.f) < 1e-6f &&
		std::abs(node.waveformSampler.phase - 0.5f) < 1e-6f &&
		std::abs(node.waveformSampler.gain - 1.f) < 1e-6f &&
		std::abs(node.waveformSampler.offset - 0.f) < 1e-6f,
		"finite CV scales every WaveformSampler CV input per its specification");

	// Negative / wrapping / clamping bounds on each CV input.
	patch(sampler.inputs[W::LENGTH_CV], -5.f);  // 0.0 -> 24 samples
	patch(sampler.inputs[W::AXIS_CV], 10.f);    // clamps to Angle (3)
	patch(sampler.inputs[W::SCALE_CV], -10.f);  // clamps to -2.0
	patch(sampler.inputs[W::PHASE_CV], 7.5f);   // +1.5 wraps to -0.5 in [-1, 1)
	patch(sampler.inputs[W::GAIN_CV], -20.f);   // clamps to -2.0
	patch(sampler.inputs[W::OFFSET_CV], 20.f);  // clamps to +1.0
	sampler.process({48000.f, 1.f / 48000.f, 1});
	check(videoBusReadNode(sampler.videoBus.id(), node) &&
		sampler.targetSamples == 24 &&
		node.waveformSampler.axis == WaveformAxis::Angle &&
		std::abs(node.waveformSampler.scale - (-2.f)) < 1e-6f &&
		std::abs(node.waveformSampler.phase - (-0.5f)) < 1e-6f &&
		std::abs(node.waveformSampler.gain - (-2.f)) < 1e-6f &&
		std::abs(node.waveformSampler.offset - 1.f) < 1e-6f,
		"WaveformSampler CV inputs clamp and wrap at range boundaries");
}

void logicModuleExtended() {
	using L = VideoLogic;
	const vclock::Clock c48(48000.0, video_logic::gridHeight);
	auto frameAt = [&](int f) { return static_cast<int64_t>(std::ceil(c48.fieldStartFrame(f))); };

	// 1) Malformed customPalette JSON: wrong length, non-array, non-numbers, out-of-range ints.
	{
		L logic;
		logic.custom[0].store(0x112233u, std::memory_order_relaxed);
		// Wrong length (3 entries) -> ignored.
		json_t* shortArr = json_pack("{s:[i,i,i]}", "customPalette", 1, 2, 3);
		logic.dataFromJson(shortArr);
		json_decref(shortArr);
		check(logic.custom[0].load(std::memory_order_relaxed) == 0x112233u,
			"short customPalette array is ignored");

		// Wrong length (25 entries) -> ignored.
		json_t* longArr = json_array();
		for (int i = 0; i < 25; ++i) json_array_append_new(longArr, json_integer(10));
		json_t* longRoot = json_object();
		json_object_set_new(longRoot, "customPalette", longArr);
		logic.dataFromJson(longRoot);
		json_decref(longRoot);
		check(logic.custom[0].load(std::memory_order_relaxed) == 0x112233u,
			"oversized customPalette array is ignored");

		// Non-array value -> ignored.
		json_t* notArr = json_pack("{s:s}", "customPalette", "invalid");
		logic.dataFromJson(notArr);
		json_decref(notArr);
		check(logic.custom[0].load(std::memory_order_relaxed) == 0x112233u,
			"non-array customPalette is ignored");

		// 24-element array with out-of-range ints in entry 0, non-numbers in entries 1-4, valid entry 5.
		json_t* mixed = json_array();
		// Entry 0: -50, 128, 500 -> clamps to 0, 128, 255 -> 0x0080ff.
		json_array_append_new(mixed, json_integer(-50));
		json_array_append_new(mixed, json_integer(128));
		json_array_append_new(mixed, json_integer(500));
		// Entry 1: string -> invalid, keeps existing defaultPalette[1].
		json_array_append_new(mixed, json_string("bad"));
		json_array_append_new(mixed, json_integer(10));
		json_array_append_new(mixed, json_integer(20));
		// Entry 2: float -> invalid.
		json_array_append_new(mixed, json_real(12.5));
		json_array_append_new(mixed, json_integer(10));
		json_array_append_new(mixed, json_integer(20));
		// Entry 3: bool -> invalid.
		json_array_append_new(mixed, json_true());
		json_array_append_new(mixed, json_integer(10));
		json_array_append_new(mixed, json_integer(20));
		// Entry 4: null -> invalid.
		json_array_append_new(mixed, json_null());
		json_array_append_new(mixed, json_integer(10));
		json_array_append_new(mixed, json_integer(20));
		// Entry 5..7: valid ints.
		for (int i = 5; i < 8; ++i) {
			json_array_append_new(mixed, json_integer(i * 10));
			json_array_append_new(mixed, json_integer(i * 20));
			json_array_append_new(mixed, json_integer(i * 30));
		}
		json_t* mixedRoot = json_object();
		json_object_set_new(mixedRoot, "customPalette", mixed);
		logic.dataFromJson(mixedRoot);
		json_decref(mixedRoot);
		check(logic.custom[0].load(std::memory_order_relaxed) == 0x0080ffu &&
			logic.custom[1].load(std::memory_order_relaxed) == video_logic::defaultPalette[1] &&
			logic.custom[2].load(std::memory_order_relaxed) == video_logic::defaultPalette[2] &&
			logic.custom[3].load(std::memory_order_relaxed) == video_logic::defaultPalette[3] &&
			logic.custom[4].load(std::memory_order_relaxed) == video_logic::defaultPalette[4] &&
			logic.custom[5].load(std::memory_order_relaxed) == 0x326496u,
			"customPalette clamps out-of-range integers and rejects non-integer entries safely");
	}

	// 2) Bypass and un-bypass during a FRAME count + sample-rate change: no jump.
	{
		L logic;
		logic.params[L::OP_PARAM].setValue(7.f);
		logic.params[L::CLOCK_PARAM].setValue(2.f);
		logic.params[L::DIVIDE_PARAM].setValue(1.f);
		logic.params[L::PALETTE_PARAM].setValue(0.f);
		logic.process({48000.f, 1.f / 48000.f, frameAt(0)});
		logic.process({48000.f, 1.f / 48000.f, frameAt(3)});
		VideoBusNode node;
		check(videoBusReadNode(logic.videoBus.id(), node) && node.videoLogic.freeCode == 3 &&
			node.videoLogic.fieldCounter == 3, "FRAME count reaches 3 before bypass");
		logic.onBypass({});
		for (int f = 4; f <= 13; ++f)
			logic.processBypass({48000.f, 1.f / 48000.f, frameAt(f)});
		// Un-bypass on same field 13 -> must NOT jump!
		logic.process({48000.f, 1.f / 48000.f, frameAt(13) + 1});
		check(videoBusReadNode(logic.videoBus.id(), node) && node.videoLogic.freeCode == 3 &&
			node.videoLogic.fieldCounter == 3, "bypass pauses FRAME count accumulator without jumping on un-bypass");
		// Next field advances by 1 to 4.
		logic.process({48000.f, 1.f / 48000.f, frameAt(14)});
		check(videoBusReadNode(logic.videoBus.id(), node) && node.videoLogic.freeCode == 4 &&
			node.videoLogic.fieldCounter == 4, "FRAME count resumes smoothly after un-bypass");
	}

	// 3) Operation, clock and carry epoch clears through real process().
	{
		L logic;
		logic.params[L::OP_PARAM].setValue(7.f);
		logic.params[L::CLOCK_PARAM].setValue(0.f);
		logic.params[L::CARRY_PARAM].setValue(1.f);
		logic.params[L::DIVIDE_PARAM].setValue(14.f);
		logic.process({48000.f, 1.f / 48000.f, frameAt(0)});
		logic.process({48000.f, 1.f / 48000.f, frameAt(2)});
		VideoBusNode n0, n1, n2, n3, n4;
		videoBusReadNode(logic.videoBus.id(), n0);
		// Op change: Count -> Shift clears epoch.
		logic.params[L::OP_PARAM].setValue(8.f);
		logic.process({48000.f, 1.f / 48000.f, frameAt(2) + 1});
		videoBusReadNode(logic.videoBus.id(), n1);
		check(n1.videoLogic.clearCounter == n0.videoLogic.clearCounter + 1 &&
			n1.videoLogic.freeCode == 1 && n1.videoLogic.freePhase == 0,
			"changing OP clears epoch and resets open-input accumulator");
		// Carry change: On -> Off clears epoch.
		logic.params[L::CARRY_PARAM].setValue(0.f);
		logic.process({48000.f, 1.f / 48000.f, frameAt(2) + 2});
		videoBusReadNode(logic.videoBus.id(), n2);
		check(n2.videoLogic.clearCounter == n1.videoLogic.clearCounter + 1,
			"changing CARRY clears epoch in PIXEL clock");
		// Clock change: Pixel -> Frame clears epoch.
		logic.params[L::CLOCK_PARAM].setValue(2.f);
		logic.process({48000.f, 1.f / 48000.f, frameAt(2) + 3});
		videoBusReadNode(logic.videoBus.id(), n3);
		check(n3.videoLogic.clearCounter == n2.videoLogic.clearCounter + 1 &&
			n3.videoLogic.freeCode == 0 && n3.videoLogic.freePhase == 0,
			"changing CLOCK clears epoch and resets FRAME accumulator to 0");
		// Toggling CARRY switch while in FRAME clock does NOT trigger a clear.
		logic.params[L::CARRY_PARAM].setValue(1.f);
		logic.process({48000.f, 1.f / 48000.f, frameAt(2) + 4});
		videoBusReadNode(logic.videoBus.id(), n4);
		check(n4.videoLogic.clearCounter == n3.videoLogic.clearCounter,
			"CARRY switch has no effect on epoch in FRAME clock");
	}

	// 4) Field counter wrap from UINT32_MAX through real process().
	{
		L logic;
		logic.params[L::OP_PARAM].setValue(7.f);
		logic.params[L::CLOCK_PARAM].setValue(2.f);
		logic.params[L::DIVIDE_PARAM].setValue(1.f);
		logic.field = std::numeric_limits<uint32_t>::max() - 1u;
		logic.process({48000.f, 1.f / 48000.f, frameAt(0)});
		VideoBusNode node;
		videoBusReadNode(logic.videoBus.id(), node);
		check(node.videoLogic.fieldCounter == std::numeric_limits<uint32_t>::max() - 1u &&
			node.videoLogic.freeCode == 0, "field wrap test starts at UINT32_MAX - 1");
		logic.process({48000.f, 1.f / 48000.f, frameAt(1)});
		videoBusReadNode(logic.videoBus.id(), node);
		check(node.videoLogic.fieldCounter == std::numeric_limits<uint32_t>::max() &&
			node.videoLogic.freeCode == 1, "field counter reaches UINT32_MAX");
		logic.process({48000.f, 1.f / 48000.f, frameAt(2)});
		videoBusReadNode(logic.videoBus.id(), node);
		check(node.videoLogic.fieldCounter == 0u && node.videoLogic.freeCode == 2,
			"field counter wraps to 0 and open-input FRAME count continues to 2");
		logic.process({48000.f, 1.f / 48000.f, frameAt(4)});
		videoBusReadNode(logic.videoBus.id(), node);
		check(node.videoLogic.fieldCounter == 2u && node.videoLogic.freeCode == 4,
			"field counter and open-input FRAME count continue cleanly past UINT32_MAX wrap");
	}
}

}

int main(int argc, char**) {
	if (argc > 1) {
		textureConcurrentModule();
		routerAndFilterConcurrentModules();
		waveformConcurrentModule();
		logicConcurrentModule();
		std::printf("Signal module concurrent publication: %d checks, %d failed\n", checks, failures);
		return failures != 0;
	}
	rack::Context context;
	context.engine = new rack::engine::Engine;
	context.event = new rack::widget::EventState;
	rack::contextSet(&context);
	processModules(true);
	processModules(false);
	coldSignedLoop(true);
	coldSignedLoop(false);
	delayNotice();
	savedState();
	controlReadouts();
	movePrimaryBus();
	exhaustedBuses();
	gainPictureAndExhaustedTap();
	batchRealModules();
	textureModule();
	routerModule();
	filterModule();
	waveformCaptureModule();
	waveformFiniteCvScaling();
	waveformRotatedModule(false);
	waveformRotatedModule(true);
	batchModuleLifecycle<WaveformSampler>(VideoBusNodeType::WaveformSampler, 0, 1);
	batchModuleLifecycle<VideoLogic>(VideoBusNodeType::VideoLogic, 1, 2);
	batchModuleExhaustion<VideoLogic>();
	logicRoundTrip(false);
	logicRoundTrip(true);
	logicClockAndReuse();
	logicInputFreeCrossSize();
	smallDefectsBatchC();
	logicModuleExtended();
	logicConcurrentModule();
	waveformSlotExhaustion();
	waveformConcurrentModule();
	textureConcurrentModule();
	routerAndFilterConcurrentModules();
	colorRoundTripDelay();
	bandHistoryAndBypass();
	chromaMatteBusMixer();
	bypassModeReadouts();
	std::printf("Signal modules: %d checks, %d failed\n", checks, failures);
	return failures != 0;
}
