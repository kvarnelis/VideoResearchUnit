#include "plugin.hpp"
#include "panel_style.hpp"
#include "syphon_bridge.hpp"
#include "render_service.hpp"
#include "video_bus.hpp"
#include "video_external_frame.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <memory>
#include <string>
#include <vector>

struct SyphonIn : Module {
	enum ParamId {
		ENABLE_PARAM,
		PARAMS_LEN
	};
	enum InputId {
		INPUTS_LEN
	};
	enum OutputId {
		VIDEO_BUS_OUTPUT,
		OUTPUTS_LEN
	};
	enum LightId {
		BRIDGE_LIGHT,
		FRAME_LIGHT,
		SIGNAL_LIGHT,
		LIGHTS_LEN
	};

	std::atomic<bool> bridgeReady {false};
	// A nonzero id means the UI has published a frame for the current selection.
	std::atomic<int> publishedFrameId {0};
	std::atomic<bool> outputActive {false};
	int latestWidth = 0;
	int latestHeight = 0;
	VideoBusOwner videoBus;
	std::atomic<int> audioBusId {videoBus.id()};
	int externalFrameId = 0;
	// Selection and capture state are maintained on the UI thread.
	std::string selectedServerName;
	std::string selectedServerUUID;
	unsigned selectionRevision = 0;

	SyphonIn() {
		externalFrameId = videoExternalFrameAllocate();
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
		configSwitch(ENABLE_PARAM, 0.f, 1.f, 1.f, "Receive", {"Off", "On"});
		configOutput(VIDEO_BUS_OUTPUT, "Video bus token");
		configLight(BRIDGE_LIGHT, "Syphon available");
		configLight(FRAME_LIGHT, "Frame received");
		configLight(SIGNAL_LIGHT, "Video bus active");
	}

	~SyphonIn() override {
		videoExternalFrameRelease(externalFrameId);
	}

	void process(const ProcessArgs& args) override {
		const bool enabled = isReceiveEnabled();
		if (!enabled) {
			publishedFrameId.store(0, std::memory_order_release);
		}
		const int frameId = publishedFrameId.load(std::memory_order_acquire);
		const int outputBusId = audioBusId.load(std::memory_order_relaxed);
		const bool active = enabled && frameId > 0 && outputBusId > 0;
		if (active) {
			videoBusPublishExternalFrame(outputBusId, frameId);
		}
		else {
			videoBusClear(outputBusId);
		}

		outputActive.store(active, std::memory_order_relaxed);
		outputs[VIDEO_BUS_OUTPUT].setVoltage(static_cast<float>(outputBusId));
		lights[BRIDGE_LIGHT].setBrightnessSmooth(bridgeReady.load(std::memory_order_relaxed) ? 1.f : 0.f, args.sampleTime);
		lights[FRAME_LIGHT].setBrightnessSmooth(active ? 1.f : 0.f, args.sampleTime);
		lights[SIGNAL_LIGHT].setBrightnessSmooth(active ? 1.f : 0.f, args.sampleTime);
	}

	void processBypass(const ProcessArgs& args) override {
		clearOutput();
		Module::processBypass(args);
		lights[FRAME_LIGHT].setBrightnessSmooth(0.f, args.sampleTime);
		lights[SIGNAL_LIGHT].setBrightnessSmooth(0.f, args.sampleTime);
	}

	void onBypass(const BypassEvent&) override {
		clearOutput();
	}

	void onReset(const ResetEvent& e) override {
		Module::onReset(e);
		selectServer({});
	}

	json_t* dataToJson() override {
		json_t* rootJ = json_object();
		saveVideoBusId(rootJ, videoBus);
		json_object_set_new(rootJ, "selectedServerName", json_string(selectedServerName.c_str()));
		if (!selectedServerUUID.empty()) {
			json_object_set_new(rootJ, "selectedServerUUID", json_string(selectedServerUUID.c_str()));
		}
		return rootJ;
	}

	void fromJson(json_t* rootJ) override {
		if (!json_is_object(json_object_get(rootJ, "data"))) {
			selectServer({});
		}
		Module::fromJson(rootJ);
	}

	void dataFromJson(json_t* rootJ) override {
		loadVideoBusId(rootJ, videoBus, "outputBusVoltage");
		audioBusId.store(videoBus.id(), std::memory_order_relaxed);
		const char* name = json_string_value(json_object_get(rootJ, "selectedServerName"));
		const char* uuid = json_string_value(json_object_get(rootJ, "selectedServerUUID"));
		selectServer({name ? name : "", name && *name && uuid ? uuid : ""});
	}

	bool isReceiveEnabled() {
		return params[ENABLE_PARAM].getValue() > 0.5f;
	}

	void selectServer(const SyphonServerInfo& server) {
		discardFrame();
		selectedServerName = server.name;
		selectedServerUUID = server.uuid;
		++selectionRevision;
	}

	bool ensureSlots() {
		if (!videoBus.id()) {
			videoBus.claimIfMissing();
			audioBusId.store(videoBus.id(), std::memory_order_relaxed);
		}
		if (!externalFrameId) {
			externalFrameId = videoExternalFrameAllocate();
		}
		return videoBus.id() > 0 && externalFrameId > 0;
	}

	void discardFrame() {
		publishedFrameId.store(0, std::memory_order_release);
		latestWidth = latestHeight = 0;
		videoExternalFrameClear(externalFrameId);
	}

private:
	// Rack serializes bypass events with process(). The UI clears the frame store.
	void clearOutput() {
		publishedFrameId.store(0, std::memory_order_release);
		outputActive.store(false, std::memory_order_relaxed);
		videoBusClear(audioBusId.load(std::memory_order_relaxed));
	}
};

struct SyphonServerMatch {
	const SyphonServerInfo* server = nullptr;
	bool ambiguous = false;
};

SyphonServerMatch findSyphonServer(const std::vector<SyphonServerInfo>& servers,
								  const std::string& name, const std::string& uuid) {
	SyphonServerMatch match;
	if (name.empty()) {
		return match;
	}
	for (const auto& server : servers) {
		if (!uuid.empty() && server.uuid == uuid) {
			return {&server, false};
		}
		if (server.name == name) {
			match.ambiguous = match.server != nullptr;
			match.server = &server;
		}
	}
	if (match.ambiguous) {
		match.server = nullptr;
	}
	return match;
}

struct SyphonInReceiverWidget : widget::OpenGlWidget {
	enum class Status { Unavailable, Off, None, Missing, Ambiguous, Waiting, NoSlots, ConnectError, ReadError, Receiving };
	using Clock = std::chrono::steady_clock;

	SyphonIn* module = nullptr;
	std::unique_ptr<SyphonInputBridge> bridge = createSyphonInputBridge(true);
	std::vector<unsigned char> rgba;
	std::string connectedServerName;
	std::string requestedName;
	std::string requestedUUID;
	unsigned selectionRevision = 0;
	Clock::time_point retryAt {};
	Status status = Status::Unavailable;

	void step() override {
		widget::OpenGlWidget::step();
		update(renderService().hiddenRendering());
	}

	void drawFramebuffer() override {
		update(true);
	}

	void update(bool capture) {
		if (!module || !bridge) {
			return;
		}
		const bool available = bridge->isAvailable();
		module->bridgeReady.store(available, std::memory_order_relaxed);
		const Status idle = !available ? Status::Unavailable :
			!module->isReceiveEnabled() || module->isBypassed() ? Status::Off :
			module->selectedServerName.empty() ? Status::None : Status::Waiting;
		if (idle != Status::Waiting) {
			stop(idle);
			return;
		}

		if (selectionRevision != module->selectionRevision || requestedName != module->selectedServerName ||
			requestedUUID != module->selectedServerUUID) {
			stop(Status::Waiting);
			selectionRevision = module->selectionRevision;
			requestedName = module->selectedServerName;
			requestedUUID = module->selectedServerUUID;
		}

		// Keep life-cycle changes responsive while hidden, even when capture is paused.
		if (!connectedServerName.empty() && (!bridge->isConnected() ||
			(module->latestWidth > 0 && !module->publishedFrameId.load(std::memory_order_acquire)))) {
			stop(Status::Waiting);
		}
		if (!capture) {
			return;
		}

		const auto now = Clock::now();
		if (now < retryAt) {
			return;
		}
		if (!module->ensureSlots()) {
			status = Status::NoSlots;
			retryAt = now + std::chrono::milliseconds(500);
			return;
		}
		if (connectedServerName.empty()) {
			const auto servers = bridge->servers();
			const auto match = findSyphonServer(servers, requestedName, requestedUUID);
			if (!match.server || !bridge->connectServer(match.server->uuid)) {
				status = match.ambiguous ? Status::Ambiguous : match.server ? Status::ConnectError : Status::Missing;
				retryAt = now + std::chrono::milliseconds(500);
				return;
			}
			connectedServerName = match.server->name;
			// Save the live identity after a successful unique-name fallback.
			requestedUUID = module->selectedServerUUID = match.server->uuid;
			status = Status::Waiting;
		}

		if (!bridge->hasNewFrame()) {
			return;
		}
		SyphonFrameInfo info;
		if (!bridge->copyLatestRgbaFrame(rgba, info) || rgba.empty()) {
			stop(Status::ReadError);
			retryAt = now + std::chrono::milliseconds(500);
			return;
		}

		// Syphon preserves alpha. VRU's external pictures are presented as opaque.
		for (size_t alpha = 3; alpha < rgba.size(); alpha += 4) {
			rgba[alpha] = 255;
		}
		videoExternalFramePublish(module->externalFrameId, rgba.data(), info.width, info.height, info.timestampSeconds);
		module->latestWidth = info.width;
		module->latestHeight = info.height;
		module->publishedFrameId.store(module->externalFrameId, std::memory_order_release);
		status = Status::Receiving;
	}

	void stop(Status next) {
		if (!connectedServerName.empty() || module->latestWidth > 0) {
			module->discardFrame();
			bridge->disconnect();
			connectedServerName.clear();
		}
		status = next;
		retryAt = {};
	}
};

struct SyphonInStatusWidget : TransparentWidget {
	SyphonIn* module = nullptr;
	SyphonInReceiverWidget* receiver = nullptr;

	void draw(const DrawArgs& args) override {
		nvgBeginPath(args.vg);
		nvgRoundedRect(args.vg, 0.f, 0.f, box.size.x, box.size.y, 3.f);
		nvgFillColor(args.vg, nvgRGB(8, 10, 13));
		nvgFill(args.vg);

		using Status = SyphonInReceiverWidget::Status;
		const Status state = receiver->status;
		const bool frame = state == Status::Receiving;
		const float textWidth = box.size.x - 6.f;
		const NVGcolor lit = nvgRGB(190, 255, 170);
		const NVGcolor dim = nvgRGB(210, 210, 210);
		const char* label = "";
		switch (state) {
			case Status::Unavailable: label = "NO SYPHON"; break;
			case Status::Off: label = "OFF"; break;
			case Status::None: label = "SELECT SERVER"; break;
			case Status::Missing: label = "MISSING"; break;
			case Status::Ambiguous: label = "AMBIGUOUS"; break;
			case Status::Waiting: label = "WAITING"; break;
			case Status::NoSlots: label = "NO FREE SLOT"; break;
			case Status::ConnectError: label = "CONNECT ERROR"; break;
			case Status::ReadError: label = "READ ERROR"; break;
			case Status::Receiving: break;
		}

		std::string server = frame ? receiver->connectedServerName : module ? module->selectedServerName : "";
		std::string app;
		const size_t split = server.find(" / ");
		if (split != std::string::npos) {
			app = server.substr(0, split);
			server = server.substr(split + 3);
		}
		rasterlab_panel::useLabelFont(args.vg);
		nvgTextAlign(args.vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
		const float center = box.size.x * 0.5f;
		nvgFontSize(args.vg, mm2px(rasterlab_panel::READOUT_MM));
		nvgFillColor(args.vg, frame ? lit : dim);
		nvgText(args.vg, center, box.size.y * (server.empty() ? 0.5f : 0.27f),
				rasterlab_panel::fitToWidth(args.vg, frame ? server : label, textWidth).c_str(), nullptr);

		nvgFontSize(args.vg, mm2px(rasterlab_panel::LABEL_MM));
		nvgFillColor(args.vg, dim);
		const std::string& detail = frame ? app : server;
		if (!detail.empty()) {
			nvgText(args.vg, center, box.size.y * 0.47f,
					rasterlab_panel::fitToWidth(args.vg, detail, textWidth).c_str(), nullptr);
		}
		const std::string bottom = frame ? std::to_string(module->latestWidth) + "x" +
			std::to_string(module->latestHeight) : app;
		if (!bottom.empty()) {
			nvgText(args.vg, center, box.size.y * 0.72f,
					rasterlab_panel::fitToWidth(args.vg, bottom, textWidth).c_str(), nullptr);
		}

		nvgBeginPath(args.vg);
		nvgRoundedRect(args.vg, 0.5f, 0.5f, box.size.x - 1.f, box.size.y - 1.f, 3.f);
		nvgStrokeColor(args.vg, nvgRGBA(255, 255, 255, 46));
		nvgStrokeWidth(args.vg, 1.f);
		nvgStroke(args.vg);
	}
};

struct SyphonInWidget : ModuleWidget {
	SyphonIn* syphonModule = nullptr;
	SyphonInReceiverWidget* receiver = nullptr;

	SyphonInWidget(SyphonIn* module) {
		using namespace rasterlab_panel;
		const float W = 35.56f;	// 7 HP
		setModule(module);
		syphonModule = module;
		setPanel(createPanel(asset::plugin(pluginInstance, "res/SyphonIn.svg")));
		addPanelHeader(this, W, "08", "SYPHON IN");

		receiver = new SyphonInReceiverWidget();
		receiver->module = module;
		receiver->box.pos = mm2px(Vec(2.f, 2.f));
		receiver->box.size = mm2px(Vec(1.f, 1.f));
		addChild(receiver);

		auto* status = new SyphonInStatusWidget();
		status->module = module;
		status->receiver = receiver;
		status->box.pos = mm2px(Vec(W * 0.5f - 14.28f, 22.f));
		status->box.size = mm2px(Vec(28.56f, 34.f));
		addChild(status);

		addKnobLabel(this, Vec(W * 0.5f, 70), "RECEIVE");
		addParam(createParamCentered<CKSS>(mm2px(Vec(W * 0.5f, 70)), module, SyphonIn::ENABLE_PARAM));

		addJackLabel(this, Vec(rowX(W, 3, 0), 90), "LINK");
		addChild(createLightCentered<MediumLight<BlueLight>>(mm2px(Vec(rowX(W, 3, 0), 90)), module, SyphonIn::BRIDGE_LIGHT));
		addJackLabel(this, Vec(rowX(W, 3, 1), 90), "FRM");
		addChild(createLightCentered<MediumLight<GreenLight>>(mm2px(Vec(rowX(W, 3, 1), 90)), module, SyphonIn::FRAME_LIGHT));
		addJackLabel(this, Vec(rowX(W, 3, 2), 90), "OUT");
		addChild(createLightCentered<MediumLight<RedLight>>(mm2px(Vec(rowX(W, 3, 2), 90)), module, SyphonIn::SIGNAL_LIGHT));

		addPlatedOutput<PJ301MPort>(this, Vec(W * 0.5f, 108), "BUS", module, SyphonIn::VIDEO_BUS_OUTPUT);
	}

	// Lists the Syphon servers running now. The list is rebuilt each time the menu opens.
	void appendContextMenu(ui::Menu* menu) override {
		if (!syphonModule || !receiver || !receiver->bridge) {
			return;
		}
		menu->addChild(createMenuLabel("Syphon server"));
		const auto servers = receiver->bridge->servers();
		const auto match = findSyphonServer(servers, syphonModule->selectedServerName, syphonModule->selectedServerUUID);
		if (!receiver->bridge->isAvailable()) {
			menu->addChild(createMenuItem("Syphon not linked in this build", "", []() {}, true));
		}
		else if (servers.empty()) {
			menu->addChild(createMenuItem("No Syphon servers running", "", []() {}, true));
		}
		if (!syphonModule->selectedServerName.empty() && !match.server) {
			const std::string reason = match.ambiguous ? " (multiple matches)" : " (unavailable)";
			menu->addChild(createMenuItem(syphonModule->selectedServerName + reason, "", []() {}, true));
		}
		const std::string matchedUUID = match.server ? match.server->uuid : "";
		const unsigned revision = syphonModule->selectionRevision;
		for (const auto& server : servers) {
			const auto count = std::count_if(servers.begin(), servers.end(), [&](const SyphonServerInfo& other) {
				return other.name == server.name;
			});
			const std::string label = count > 1 ? server.name + " [" + server.uuid + "]" : server.name;
			menu->addChild(createCheckMenuItem(label, "", [=]() {
				return syphonModule->selectedServerUUID == server.uuid ||
					(syphonModule->selectionRevision == revision && matchedUUID == server.uuid);
			}, [=]() {
				syphonModule->selectServer(server);
				receiver->stop(SyphonInReceiverWidget::Status::Waiting);
			}));
		}
		menu->addChild(createCheckMenuItem("None", "", [=]() {
			return syphonModule->selectedServerName.empty();
		}, [=]() {
			syphonModule->selectServer({});
			receiver->stop(SyphonInReceiverWidget::Status::None);
		}));

	}
};

Model* modelSyphonIn = createModel<SyphonIn, SyphonInWidget>("SyphonIn");
