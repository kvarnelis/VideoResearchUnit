// Check a packaged binary and SVGs with the Rack SDK. The optional --window
// also tests native lever clicks in an isolated, hidden graphics context.
#include <rack.hpp>
#include "../src/three_way_switch.hpp"

#include <cctype>
#include <cmath>
#include <cstdio>
#include <dlfcn.h>
#include <initializer_list>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

using namespace rack;

namespace {
void require(bool ok, const std::string& message) {
	if (!ok) throw std::runtime_error(message);
}

void checkMode(app::ModuleWidget& panel, int id) {
	// Test the headless click action from the parameter's real default value.
	// A second release after the value has changed must do nothing.
	auto* knob = panel.getParam(id);
	auto* q = knob->getParamQuantity();
	auto* history = APP->history;
	const auto name = panel.model->slug + " " + q->name;
	const int before = history->actionIndex;
	const auto* stepped = dynamic_cast<app::Knob*>(knob);
	require(stepped && (stepped->snap || q->snapEnabled), name + " stepped selector");
	const float initial = (panel.model->slug == "ChromaKeyer" ||
		((panel.model->slug == "VideoRouter" || panel.model->slug == "VideoLogic") && id == 5)) ? 1.f : 0.f;
	require(q->getValue() == initial, name + " default");
	const float expectedNext = initial >= q->getMaxValue() ? q->getMinValue() : initial + 1.f;
	knob->onAction(event::Action{});
	knob->onAction(event::Action{});
	require(q->getValue() == expectedNext && history->actionIndex == before + 1, name + " advance once");
	history->undo();
	require(q->getValue() == initial, name + " undo");
	history->redo();
	require(q->getValue() == expectedNext, name + " redo");
	if (panel.model->slug == "ChromaKeyer") {
		q->setValue(q->getMaxValue());
		knob->initParamQuantity();
		const int wrapBefore = history->actionIndex;
		knob->onAction(event::Action{});
		knob->onAction(event::Action{});
		require(q->getValue() == q->getMinValue() && history->actionIndex == wrapBefore + 1, name + " wrap 3 -> 0");
		history->undo();
		require(q->getValue() == q->getMaxValue(), name + " wrap undo");
		history->redo();
		require(q->getValue() == q->getMinValue(), name + " wrap redo");
	}
}

using rasterlab_panel::ThreeWayLabels;

// The three words run top to bottom in the opposite order from saved values.
void checkThreeWay(app::ModuleWidget& ui, ThreeWayLabels* labels) {
	auto* lever = labels->lever;
	const int id = lever->paramId;
	const std::string key = ui.model->slug + " param " + std::to_string(id);
	require(ui.getParam(id) == lever && lever->frames.size() == 3, key + " native three-way lever");
	auto* q = lever->getParamQuantity();
	require(q && q->snapEnabled && q->getMinValue() == 0 && q->getMaxValue() == 2, key + " range");
	auto* history = APP->history;
	auto click = [&](int row) {
		widget::EventContext context;
		widget::Widget::ButtonEvent e{};
		e.context = &context;
		e.pos = labels->box.pos.plus(labels->box.size.mult(Vec(0.5f, (row + 0.5f) / 3.f)));
		e.button = GLFW_MOUSE_BUTTON_LEFT;
		e.action = GLFW_PRESS;
		ui.onButton(e);
		require(context.target == labels, key + " label receives click");
	};
	auto verifyChange = [&](float oldValue, int value, int before) {
		require(q->getValue() == value && history->actionIndex == before + 1, key + " one action");
		history->undo();
		require(q->getValue() == oldValue, key + " undo");
		history->redo();
		require(q->getValue() == value, key + " redo");
	};
	q->setValue(0);
	for (int value : {2, 0, 1}) {
		const float old = q->getValue();
		const int before = history->actionIndex;
		click(2 - value);
		verifyChange(old, value, before);
		click(2 - value);
		require(history->actionIndex == before + 1, key + " selected word is a no-op");
		std::string displayed = q->getDisplayValueString();
		for (char& c : displayed) c = std::toupper(static_cast<unsigned char>(c));
		if (ui.model->slug == "DeflectionYoke" && id != 13) displayed = displayed.substr(2);
		if (ui.model->slug == "Octoscillator") {
			if (displayed.substr(0, 3) == "+/-") displayed.replace(0, 3, "±");
			if (displayed == "0-5 V") displayed = "0–5 V";
		}
		require(labels->words[value] == displayed, key + " printed choice matches " + displayed);
	}
	// Rack reads modifier keys from a live Window on native lever presses.
	// The word targets above also work in a headless host.
	if (!APP->window) return;
	for (int value : {2, 0, 1}) {
		const float old = q->getValue();
		const int before = history->actionIndex;
		widget::Widget::DragStartEvent start{};
		widget::Widget::DragEndEvent end{};
		start.button = end.button = GLFW_MOUSE_BUTTON_LEFT;
		lever->onDragStart(start);
		lever->onDragEnd(end);
		verifyChange(old, value, before);
	}
}

void checkPanel(Model* model, int hp, int params, int inputs, int outputs, std::initializer_list<int> modes,
		std::set<int> threeWay = {}, int menuParams = 0) {
	require(model, "Expected model missing");
	const std::string name = model->slug;
	// Rack also constructs a module-less widget for the browser.
	std::unique_ptr<app::ModuleWidget> preview(model->createModuleWidget(nullptr));
	auto* m = model->createModule();
	APP->engine->addModule(m);
	std::unique_ptr<app::ModuleWidget> ui(model->createModuleWidget(m));
	require(ui && preview && preview->getPanel() && ui->getPanel() && ui->getModule() == m, name + " panel");
	const auto size = ui->box.size;
	require(size == preview->box.size && size == Vec(hp * RACK_GRID_WIDTH, RACK_GRID_HEIGHT), name + " grid size");
	require(m->getNumParams() == params && m->getNumInputs() == inputs && m->getNumOutputs() == outputs, name + " IDs");
	for (auto* panel : {ui.get(), preview.get()}) {
		require(panel->getParams().size() + menuParams == m->params.size() && panel->getInputs().size() == m->inputs.size()
			&& panel->getOutputs().size() == m->outputs.size(), name + " panel counts");
	}

	std::vector<math::Rect> boxes;
	auto check = [&](widget::Widget* control, const std::string& label) {
		const auto key = name + " " + label;
		require(control, key + " missing");
		auto rect = control->box;
		rect.pos = control->getRelativeOffset(Vec(), ui.get());
		require(rect.size.x > 0.f && rect.size.y > 0.f && rect.pos.x >= 0.f && rect.pos.y >= 0.f
			&& rect.pos.x + rect.size.x <= size.x && rect.pos.y + rect.size.y <= size.y, key + " outside panel");
		for (const auto& previous : boxes) require(!rect.intersects(previous), key + " overlaps another control");
		boxes.push_back(rect);
	};
	for (int i = 0; i < params - menuParams; ++i) {
		auto* knob = ui->getParam(i);
		check(knob, "param " + std::to_string(i));
		require(knob->getParamQuantity() && knob->getParamQuantity() == m->getParamQuantity(i), name + " knob binding");
	}
	for (int i = 0; i < inputs; ++i) check(ui->getInput(i), "input " + std::to_string(i));
	for (int i = 0; i < outputs; ++i) check(ui->getOutput(i), "output " + std::to_string(i));
	const auto count = threeWay.size();
	for (auto* child : ui->children) {
		auto* labels = dynamic_cast<ThreeWayLabels*>(child);
		if (!labels) continue;
		check(labels, "three-way labels");
		require(threeWay.erase(labels->lever->paramId) == 1, name + " unexpected switch");
		checkThreeWay(*ui, labels);
	}
	require(threeWay.empty(), name + " missing labelled switches");
	for (int id : modes) checkMode(*ui, id);
	APP->scene->rack->addModule(ui.get());
	APP->scene->rack->removeModule(ui.get());
	std::printf("%s, %d HP, %zu controls, %zu stepped knobs, %zu labelled three-way switch%s\n",
		name.c_str(), hp, boxes.size() - count, modes.size(), count, count == 1 ? "" : "es");
}

void checkPackage(const std::string& path) {
	using Json = std::unique_ptr<json_t, decltype(&json_decref)>;
	Json root(json_load_file((path + "/plugin.json").c_str(), 0, nullptr), json_decref);
	require(root && json_is_string(json_object_get(root.get(), "version")), "Missing package manifest or version");
	auto* slug = json_string_value(json_object_get(root.get(), "slug"));
	require(slug && std::string(slug) == "VideoResearchUnit", "Expected the VideoResearchUnit plugin");
	// Model vtables and Rack asset caches must remain valid until process exit.
	void* lib = dlopen((path + "/plugin.dylib").c_str(), RTLD_NOW | RTLD_LOCAL);
	if (!lib) throw std::runtime_error(dlerror());
	auto initialize = reinterpret_cast<void (*)(Plugin*)>(dlsym(lib, "init"));
	require(initialize, "Missing init entry point");
	Plugin plugin;
	plugin.slug = slug;
	plugin.path = path;
	plugin.version = json_string_value(json_object_get(root.get(), "version"));
	initialize(&plugin);
	auto* models = json_object_get(root.get(), "modules");
	std::set<std::string> registered;
	for (auto* m : plugin.models) registered.insert(m->slug);
	const bool signalLayer = registered.count("CoordinateProcessor") || registered.count("VideoArithmetic");
	const bool batchA = registered.count("ColorComponents") || registered.count("MatrixMixer") ||
		registered.count("ChromaKeyer") || registered.count("BandSeparator");
	const bool batchB = registered.count("VideoFilter") || registered.count("TextureGenerator") ||
		registered.count("VideoRouter");
	const bool waveformSampler = registered.count("WaveformSampler");
	const bool videoLogic = registered.count("VideoLogic");
	const bool camera = registered.count("Camera");
	const size_t count = camera ? 41 : videoLogic ? 40 : waveformSampler ? 39 : (batchB ? 38 : (batchA ? 35 : (signalLayer ? 31 : 29)));
	require(registered.size() == count && plugin.models.size() == count && json_array_size(models) == count, "Model count");
	for (size_t i = 0; i < json_array_size(models); ++i) {
		auto* slug = json_string_value(json_object_get(json_array_get(models, i), "slug"));
		require(slug && registered.erase(slug) == 1, "Model missing from library or duplicated in manifest");
	}
	std::printf("VRU %s, %zu models registered\n", plugin.version.c_str(), count);
	if (signalLayer) {
		checkPanel(plugin.getModel("CoordinateProcessor"), 16, 7, 7, 2, {});
		checkPanel(plugin.getModel("VideoArithmetic"), 14, 5, 7, 1, {}, {3});
	}
	if (batchA) {
		checkPanel(plugin.getModel("ColorComponents"), 16, 2, 7, 7, {}, {0});
		checkPanel(plugin.getModel("MatrixMixer"), 18, 12, 15, 3, {});
		checkPanel(plugin.getModel("ChromaKeyer"), 16, 6, 7, 2, {0});
		checkPanel(plugin.getModel("BandSeparator"), 14, 4, 4, 3, {});
	}
	if (batchB) {
		checkPanel(plugin.getModel("VideoFilter"), 14, 4, 4, 4, {}, {3});
		checkPanel(plugin.getModel("TextureGenerator"), 16, 10, 10, 3, {});
		checkPanel(plugin.getModel("VideoRouter"), 16, 8, 12, 2, {1, 5});
	}
	if (camera)
		checkPanel(plugin.getModel("Camera"), 7, 3, 1, 1, {});
	if (videoLogic)
		checkPanel(plugin.getModel("VideoLogic"), 18, 9, 11, 4, {0, 5}, {2});
	if (waveformSampler)
		checkPanel(plugin.getModel("WaveformSampler"), 18, 10, 11, 2, {2}, {1, 3, 5});
	// Also support checking the intermediate builds from the same series.
	if (plugin.version == "2.6.0")
		checkPanel(plugin.getModel("DeflectionYoke"), 20, 28, 29, 1, {});
	else if (plugin.version == "2.7.0" || plugin.version == "2.8.0")
		checkPanel(plugin.getModel("DeflectionYoke"), 37, 60, 39, 1, {28, 29, 30, 31, 32, 33, 34, 35, 40, 56});
	else if (plugin.version == "2.8.1" || plugin.version == "2.8.2" || plugin.version == "2.8.3")
		checkPanel(plugin.getModel("DeflectionYoke"), 37, 60, 39, 1, {32, 33, 34, 35, 40, 56}, {13, 28, 29, 30, 31});
	else
		checkPanel(plugin.getModel("DeflectionYoke"), 37, 61, 41, 1, {32, 33, 34, 35, 40, 56}, {13, 28, 29, 30, 31});
	if (plugin.version == "2.6.0" || plugin.version == "2.7.0")
		checkPanel(plugin.getModel("ScanProcessor"), 13, 12, 10, 2, {});
	else if (plugin.version == "2.8.0")
		checkPanel(plugin.getModel("ScanProcessor"), 39, 62, 32, 2, {5, 7, 8, 15, 25, 29, 30, 33, 35, 36});
	else {
		checkPanel(plugin.getModel("ScanProcessor"), 39, 103, 32, 2, {5, 7, 8, 15, 29, 30, 33, 35, 36}, {25}, 41);
		checkPanel(plugin.getModel("Keyer"), 10, 8, 6, 1, {}, {3});
		checkPanel(plugin.getModel("Feedback"), 12, 10, 9, 1, {}, {8});
		checkPanel(plugin.getModel("VideoMixer"), 30, 30, 18, 5, {}, {15});
		checkPanel(plugin.getModel("Octoscillator"), 36, 29, 3, 24, {}, {4});
		// Audit the actual widget for each three-setting parameter. Check even
		// modules that don't otherwise need detailed panel tests.
		for (auto* model : plugin.models) {
			std::unique_ptr<engine::Module> m(model->createModule());
			std::unique_ptr<app::ModuleWidget> panel;
			for (int id = 0; id < m->getNumParams(); ++id) {
				auto* q = m->getParamQuantity(id);
				if (!q || !q->snapEnabled || q->getMaxValue() - q->getMinValue() != 2) continue;
				if (!panel) panel.reset(model->createModuleWidget(nullptr));
				auto* control = panel->getParam(id);
				const std::string key = model->slug + " " + q->name;
				require(dynamic_cast<app::Switch*>(control), key + " needs a switch");
				// The four illuminated COLOR buttons on Video Mixer keep their three states.
				if (model->slug == "VideoMixer" && id >= 4 && id <= 7) continue;
				int matches = 0;
				for (auto* child : panel->children) {
					auto* labels = dynamic_cast<ThreeWayLabels*>(child);
					if (labels && labels->lever == control) ++matches;
				}
				require(matches == 1, key + " needs exactly one set of clickable labels");
			}
		}
	}
	checkPanel(plugin.getModel("ScanSync"), 10, 2, 0, 4, {});
}
} // namespace

int main(int argc, char** argv) {
	const bool withWindow = argc == 4 && std::string(argv[3]) == "--window";
	if (argc != 3 && !withWindow) return 2;
	try {
		asset::systemDir = argv[2];
		asset::userDir = "build/panel-test-user";
		require(system::isDirectory(asset::system("res/ComponentLibrary")), "Set RACK_RESOURCES to the Rack Resources directory");
		if (withWindow) {
			settings::windowSize = Vec(640.f, 480.f);
			window::init();
			glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
		}
		Context host;
		host.engine = new engine::Engine;
		host.event = new widget::EventState;
		host.history = new history::State;
		contextSet(&host);
		// PortWidget needs a RackWidget even when tearing down a browser preview.
		host.scene = new app::Scene;
		if (withWindow) {
			host.window = new window::Window;
			glfwHideWindow(host.window->win);
		}
		checkPackage(argv[1]);
	}
	catch (const std::exception& e) {
		std::fprintf(stderr, "beam_panel_test failed: %s\n", e.what());
		return 1;
	}
	if (withWindow) window::destroy();
	return 0;
}
