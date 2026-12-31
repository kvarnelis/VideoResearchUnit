#include "plugin.hpp"
#include "camera_client.hpp"
#include "camera_layout.hpp"
#include "panel_items.hpp"
#include "video_bus.hpp"
#include "video_external_frame.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>

struct Camera : Module {
	enum ParamId { MIRROR_PARAM, FIT_PARAM, FREEZE_PARAM, PARAMS_LEN };
	enum InputId { FREEZE_INPUT, INPUTS_LEN };
	enum OutputId { VIDEO_BUS_OUTPUT, OUTPUTS_LEN };
	enum LightId { STATUS_LIGHT, LIGHTS_LEN };

	VideoBusOwner bus;
	int externalId = 0;             // UI-owned
	std::atomic<int> readyId {0};    // UI publishes, engine reads
	std::atomic<bool> held {false};  // engine publishes, UI reads
	std::atomic<bool> bypassed {false};
	std::atomic<bool> added {false};
	dsp::SchmittTrigger freezeGate;
	std::string selectedId, selectedName;
	int sizeIndex = 1;
	int rate = 30;
	unsigned selectionRevision = 0;

	Camera() {
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
		configSwitch(MIRROR_PARAM, 0.f, 1.f, 0.f, "Mirror", {"Off", "On"});
		configSwitch(FIT_PARAM, 0.f, 1.f, 0.f, "Fit", {"Fill the raster", "Keep camera proportions"});
		configButton(FREEZE_PARAM, "Hold the last frame");
		configInput(FREEZE_INPUT, "Freeze gate");
		configOutput(VIDEO_BUS_OUTPUT, "Video bus token");
		configLight(STATUS_LIGHT, "Live picture");
	}

	~Camera() override { videoExternalFrameRelease(externalId); }

	void process(const ProcessArgs& args) override {
		if (bus.id() == 0 && (args.frame & 4095) == 0)
			bus.tryClaimIfMissing();
		const float voltage = inputs[FREEZE_INPUT].getVoltage();
		freezeGate.process(std::isfinite(voltage) ? voltage : 0.f, 0.1f, 2.f);
		held.store(freezeGate.isHigh() || params[FREEZE_PARAM].getValue() > 0.5f, std::memory_order_relaxed);

		const int frame = readyId.load(std::memory_order_acquire);
		const int output = bus.id();
		if (frame && output) videoBusPublishExternalFrame(output, frame);
		else videoBusClear(output);
		outputs[VIDEO_BUS_OUTPUT].setVoltage(static_cast<float>(output));
		lights[STATUS_LIGHT].setBrightness(frame && output ? 1.f : 0.f);
	}

	void clearBus() {
		videoBusClear(bus.id());
		outputs[VIDEO_BUS_OUTPUT].setVoltage(0.f);
		lights[STATUS_LIGHT].setBrightness(0.f);
	}

	void processBypass(const ProcessArgs&) override { clearBus(); }

	void onAdd(const AddEvent&) override { added.store(true, std::memory_order_release); }
	void onRemove(const RemoveEvent&) override { added.store(false, std::memory_order_release); }

	void onBypass(const BypassEvent&) override {
		bypassed.store(true, std::memory_order_release);
		readyId.store(0, std::memory_order_release);
		clearBus();
	}

	void onUnBypass(const UnBypassEvent&) override { bypassed.store(false, std::memory_order_release); }

	void select(std::string id, std::string name) {
		selectedId = std::move(id);
		selectedName = std::move(name);
		++selectionRevision;
		discard();
	}

	void discard() {
		readyId.store(0, std::memory_order_release);
		videoExternalFrameClear(externalId);
	}

	void onReset(const ResetEvent& e) override {
		Module::onReset(e);
		select({}, {});
		sizeIndex = 1;
		rate = 30;
	}

	json_t* dataToJson() override {
		auto* data = json_object();
		saveVideoBusId(data, bus);
		json_object_set_new(data, "cameraId", json_string(selectedId.c_str()));
		json_object_set_new(data, "cameraName", json_string(selectedName.c_str()));
		json_object_set_new(data, "size", json_integer(sizeIndex));
		json_object_set_new(data, "fps", json_integer(rate));
		return data;
	}

	void fromJson(json_t* rootJ) override {
		if (!json_is_object(json_object_get(rootJ, "data"))) {
			select({}, {});
			sizeIndex = 1;
			rate = 30;
		}
		Module::fromJson(rootJ);
	}

	void dataFromJson(json_t* data) override {
		loadVideoBusId(data, bus, "outputBusVoltage");
		const auto* id = json_string_value(json_object_get(data, "cameraId"));
		const auto* name = json_string_value(json_object_get(data, "cameraName"));
		select(id ? id : "", id && *id && name ? name : "");
		auto* size = json_object_get(data, "size");
		const auto index = json_integer_value(size);
		sizeIndex = json_is_integer(size) && index >= 0 && index < 3 ? static_cast<int>(index) : 1;
		auto* fps = json_object_get(data, "fps");
		const int savedRate = json_is_integer(fps) ? static_cast<int>(json_integer_value(fps)) : 30;
		rate = camera::isSupportedRate(savedRate) ? savedRate : 30;
	}

	bool publish(const ExternalVideoFrame& frame, std::vector<unsigned char>& scratch) {
		if (!externalId) externalId = videoExternalFrameAllocate();
		if (!externalId) return false;
		const bool mirror = params[MIRROR_PARAM].getValue() > 0.5f;
		const bool fit = params[FIT_PARAM].getValue() > 0.5f;
		const unsigned char* pixels = frame.rgba.data();
		if (mirror) {
			scratch.resize(frame.rgba.size());
			for (int y = 0; y < frame.height; ++y) {
				const size_t row = static_cast<size_t>(y) * frame.width;
				for (int x = 0; x < frame.width; ++x)
					std::memcpy(scratch.data() + (row + x) * 4, pixels + (row + frame.width - 1 - x) * 4, 4);
			}
			pixels = scratch.data();
		}
		videoExternalFramePublish(externalId, pixels, frame.width, frame.height, frame.timestampSeconds,
			fit, frame.pixelAspect);
		readyId.store(externalId, std::memory_order_release);
		return true;
	}
};

// Called only from the UI, or with a test-pattern client in the headless fixture.
struct CameraReceiver {
	Camera* module = nullptr;
	std::unique_ptr<camera::Client> client;
	camera::Status status = camera::Status::Waiting;
	camera::Catalog catalog;
	std::string effectiveId;
	std::string latchedDefaultId;
	std::string detail;
	std::string failureReason;
	int actualWidth = 0;
	int actualHeight = 0;
	double actualRate = 0.0;
	std::vector<unsigned char> mirrorBuffer;
	double lastFrameTime = -1.;
	bool lastMirror = false;
	bool lastFit = false;
	float lastPixelAspect = 1.f;
	unsigned seenSelectionRevision = 0;

	void clear() {
		module->discard();
		lastFrameTime = -1.;
	}

	void retry() {
		failureReason.clear();
		if (client) client->retry();
	}

	std::string actualModeNote() const {
		if (!module || status != camera::Status::Live || actualWidth <= 0 || actualHeight <= 0) return {};
		const auto req = camera::sizes[module->sizeIndex];
		const int reqRate = module->rate;
		const bool sizeDiffers = actualWidth != req.width || actualHeight != req.height;
		const bool rateDiffers = actualRate > 0.0 && std::abs(actualRate - reqRate) >= 0.5;
		if (!sizeDiffers && !rateDiffers) return {};
		char buf[128];
		if (actualRate > 0.0) {
			const double rounded = std::round(actualRate);
			if (std::abs(actualRate - rounded) < 0.05) {
				std::snprintf(buf, sizeof(buf), "Actual: %d × %d @ %d fps (requested %d × %d @ %d fps)",
					actualWidth, actualHeight, static_cast<int>(rounded), req.width, req.height, reqRate);
			}
			else {
				std::snprintf(buf, sizeof(buf), "Actual: %d × %d @ %.2f fps (requested %d × %d @ %d fps)",
					actualWidth, actualHeight, actualRate, req.width, req.height, reqRate);
			}
		}
		else {
			std::snprintf(buf, sizeof(buf), "Actual: %d × %d (requested %d × %d)",
				actualWidth, actualHeight, req.width, req.height);
		}
		return buf;
	}

	void update() {
		using camera::Status;
		if (!client || module->bypassed.load(std::memory_order_acquire)) {
			if (client) client.reset();
			clear();
			effectiveId.clear();
			latchedDefaultId.clear();
			detail.clear();
			failureReason.clear();
			actualWidth = 0;
			actualHeight = 0;
			actualRate = 0.0;
			status = Status::Waiting;
			return;
		}

		// User explicitly chose a camera (or reset): un-latch default, clear any held frame, reset retries.
		if (seenSelectionRevision != module->selectionRevision) {
			seenSelectionRevision = module->selectionRevision;
			latchedDefaultId.clear();
			clear();
			client->retry();
		}

		const bool frozen = module->held.load(std::memory_order_relaxed);
		const bool hasHeldFrame = frozen && module->readyId.load(std::memory_order_acquire) != 0;

		catalog = client->catalog();
		if (catalog.failed && effectiveId.empty()) {
			client->releaseCapture();
			if (!hasHeldFrame) clear();
			detail.clear();
			failureReason = catalog.failureReason;
			actualWidth = actualHeight = 0;
			actualRate = 0.0;
			status = Status::HelperFailed;
			return;
		}

		if (!catalog.ready) {
			// If a capture is already running when the catalogue goes away, keep it running.
			if (effectiveId.empty()) {
				if (!hasHeldFrame) clear();
				detail.clear();
				status = Status::Waiting;
				return;
			}
		}
		else {
			// If the catalogue already reports denied or restricted, show NO PERMISSION
			// without launching a capture helper.
			if (catalog.permission == camera::Permission::Denied ||
				catalog.permission == camera::Permission::Restricted) {
				client->releaseCapture();
				if (!hasHeldFrame) clear();
				failureReason.clear();
				actualWidth = actualHeight = 0;
				actualRate = 0.0;
				status = Status::NoPermission;
				return;
			}

			std::string id;
			if (module->selectedId.empty()) {
				// "Default camera" is resolved once when starting capture and held until the user
				// chooses again or the latched device disappears.
				const bool latchedPresent = !latchedDefaultId.empty() &&
					std::any_of(catalog.devices.begin(), catalog.devices.end(),
						[&](const camera::Device& entry) { return entry.id == latchedDefaultId; });
				if (!latchedPresent) {
					latchedDefaultId = catalog.defaultId;
				}
				id = latchedDefaultId;
			}
			else {
				latchedDefaultId.clear();
				id = module->selectedId;
			}

			const auto device = std::find_if(catalog.devices.begin(), catalog.devices.end(),
				[&](const camera::Device& entry) { return entry.id == id; });
			if (id != effectiveId) {
				if (!hasHeldFrame) clear();
				effectiveId = id;
			}
			if (device == catalog.devices.end() || device->suspended) {
				client->releaseCapture();
				if (!hasHeldFrame) clear();
				const bool missing = device == catalog.devices.end();
				detail = missing && !module->selectedId.empty() ?
					(module->selectedName.empty() ? module->selectedId : module->selectedName) + " (missing)" :
					device != catalog.devices.end() ? device->name : "";
				actualWidth = actualHeight = 0;
				actualRate = 0.0;
				status = missing ? Status::NoCamera : Status::Waiting;
				return;
			}
			detail = device->name;
		}

		auto format = camera::sizes[module->sizeIndex];
		format.rate = module->rate;
		const auto sample = client->sample(effectiveId, format);
		actualWidth = sample.actualWidth;
		actualHeight = sample.actualHeight;
		actualRate = sample.actualRate;
		if (sample.status == Status::HelperFailed) {
			failureReason = sample.failureReason;
		}
		else if (sample.status == Status::Live) {
			failureReason.clear();
		}

		bool slotExhausted = module->bus.id() == 0;
		if (!sample.frame && !hasHeldFrame) clear();
		if (sample.frame && !frozen) {
			const bool mirror = module->params[Camera::MIRROR_PARAM].getValue() > 0.5f;
			const bool fit = module->params[Camera::FIT_PARAM].getValue() > 0.5f;
			if (lastFrameTime != sample.frame->timestampSeconds || mirror != lastMirror || fit != lastFit ||
				lastPixelAspect != sample.frame->pixelAspect ||
				!module->readyId.load(std::memory_order_acquire)) {
				if (module->publish(*sample.frame, mirrorBuffer)) {
					lastFrameTime = sample.frame->timestampSeconds;
					lastMirror = mirror;
					lastFit = fit;
					lastPixelAspect = sample.frame->pixelAspect;
				}
				else {
					slotExhausted = true;
				}
			}
		}

		if (sample.status == Status::HelperFailed || sample.status == Status::NoPermission ||
			sample.status == Status::NoCamera || sample.status == Status::NoPicture) {
			status = sample.status;
		}
		else if (slotExhausted) {
			status = Status::NoFreeSlot;
		}
		else if (sample.status == Status::Live && !module->readyId.load(std::memory_order_acquire)) {
			status = Status::Waiting;
		}
		else {
			status = sample.status;
		}
	}

	camera::Status displayStatus() const {
		return !module || module->bypassed.load(std::memory_order_acquire) ? camera::Status::Waiting : status;
	}
};

struct CameraReadout : OpaqueWidget {
	CameraReceiver* receiver = nullptr;
	ui::Tooltip* tooltip = nullptr;

	~CameraReadout() override { removeTooltip(); }

	void removeTooltip() {
		if (!tooltip) return;
		tooltip->requestDelete();
		tooltip = nullptr;
	}

	void onEnter(const EnterEvent& e) override {
		OpaqueWidget::onEnter(e);
		if (settings::tooltips && APP && APP->scene) {
			tooltip = new ui::Tooltip;
			APP->scene->addChild(tooltip);
			step();
		}
	}

	void onLeave(const LeaveEvent& e) override {
		removeTooltip();
		OpaqueWidget::onLeave(e);
	}

	void step() override {
		OpaqueWidget::step();
		if (!tooltip) return;
		const auto state = receiver->displayStatus();
		tooltip->text = camera::statusText(state);
		if (!receiver->detail.empty()) tooltip->text += "\n" + receiver->detail;
		const auto modeNote = receiver->actualModeNote();
		if (!modeNote.empty()) tooltip->text += "\n" + modeNote;
		if (state == camera::Status::NoPermission) tooltip->text += std::string("\n") + camera::permissionHelp;
		else if (state == camera::Status::NoPicture) tooltip->text += std::string("\n") + camera::noPictureHelp;
		else if (state == camera::Status::HelperFailed && !receiver->failureReason.empty())
			tooltip->text += "\n" + receiver->failureReason;
	}

	void draw(const DrawArgs& args) override {
		const auto state = receiver->displayStatus();
		const bool live = state == camera::Status::Live;
		const std::string detail = receiver->module && !receiver->module->bypassed.load(std::memory_order_relaxed) ?
			receiver->detail : "";
		nvgBeginPath(args.vg);
		nvgRoundedRect(args.vg, 0.f, 0.f, box.size.x, box.size.y, 3.f);
		nvgFillColor(args.vg, nvgRGB(8, 10, 13));
		nvgFill(args.vg);
		nvgStrokeWidth(args.vg, 1.f);
		nvgStrokeColor(args.vg, nvgRGBA(255, 255, 255, 46));
		nvgStroke(args.vg);
		rasterlab_panel::useLabelFont(args.vg);
		nvgTextAlign(args.vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
		nvgFillColor(args.vg, live ? nvgRGB(190, 255, 170) : nvgRGB(225, 225, 225));
		nvgFontSize(args.vg, mm2px(kCameraStatusTextMm));
		const float x = box.size.x * 0.5f;
		const auto text = rasterlab_panel::fitToWidth(args.vg, camera::statusText(state), box.size.x - 6.f);
		nvgText(args.vg, x, box.size.y * (detail.empty() ? 0.5f : 0.33f), text.c_str(), nullptr);
		if (!detail.empty()) {
			nvgFontSize(args.vg, mm2px(rasterlab_panel::LABEL_MM));
			const auto name = rasterlab_panel::fitToWidth(args.vg, detail, box.size.x - 6.f);
			nvgText(args.vg, x, box.size.y * 0.67f, name.c_str(), nullptr);
		}
	}
};

struct CameraWidget : ModuleWidget {
	Camera* cameraModule;
	CameraReceiver receiver;
	bool triedClient = false;

	explicit CameraWidget(Camera* module) : cameraModule(module) {
		setModule(module);
		setPanel(createPanel(asset::plugin(pluginInstance, "res/Camera.svg")));
		rasterlab_panel::addPanelHeader(this, kCameraPanelWidth, "41", "CAMERA");
		receiver.module = module;
		auto* readout = new CameraReadout;
		readout->receiver = &receiver;
		readout->box.pos = mm2px(Vec(kCameraReadout[0], kCameraReadout[1]));
		readout->box.size = mm2px(Vec(kCameraReadout[2], kCameraReadout[3]));
		addChild(readout);
		PANEL_PLACE_ALL(CAMERA_LAYOUT)
	}

	void step() override {
		ModuleWidget::step();
		if (!cameraModule) return;
		const bool active = cameraModule->added.load(std::memory_order_acquire) && !cameraModule->isBypassed();
		if (!active) {
			receiver.client.reset();
			triedClient = false;
		}
		else if (!triedClient) {
			triedClient = true;
			receiver.client = camera::createClient();
			// Reset retry state on add / un-bypass so a previously failed helper gets fresh attempts.
			if (receiver.client) receiver.client->retry();
		}
		receiver.update();
	}

	void appendContextMenu(ui::Menu* menu) override {
		if (!cameraModule) return;
		auto* m = cameraModule;
		menu->addChild(new ui::MenuSeparator);
		menu->addChild(createMenuLabel("Camera"));
		menu->addChild(createCheckMenuItem("Default camera", "",
			[m] { return m->selectedId.empty(); }, [m] { m->select({}, {}); }));
		const auto& devices = receiver.catalog.devices;
		const bool selectedExists = std::any_of(devices.begin(), devices.end(),
			[m](const camera::Device& device) { return device.id == m->selectedId; });
		if (!m->selectedId.empty() && !selectedExists) {
			const auto& name = m->selectedName.empty() ? m->selectedId : m->selectedName;
			menu->addChild(createMenuLabel(name + " (missing)"));
		}
		for (const auto& device : devices) {
			std::string label = device.name;
			const auto count = std::count_if(devices.begin(), devices.end(),
				[&](const camera::Device& other) { return other.name == device.name; });
			if (count > 1) label += " [" + device.id + "]";
			if (device.suspended) label += " (suspended)";
			menu->addChild(createCheckMenuItem(label, "", [m, device] { return m->selectedId == device.id; },
				[m, device] { m->select(device.id, device.name); }));
		}
		menu->addChild(createSubmenuItem("Size", "", [m](ui::Menu* sub) {
			const char* labels[] = {"640 × 480", "1280 × 720", "1920 × 1080"};
			for (int i = 0; i < 3; ++i)
				sub->addChild(createCheckMenuItem(labels[i], "", [m, i] { return m->sizeIndex == i; },
					[m, i] { m->sizeIndex = i; }));
		}));
		const auto device = std::find_if(devices.begin(), devices.end(),
			[this](const camera::Device& d) { return d.id == receiver.effectiveId; });
		const bool knownDevice = device != devices.end();
		const bool supports60 = knownDevice && device->supports60;
		const bool supports25 = !knownDevice || device->supports25;
		const bool supports50 = knownDevice && device->supports50;
		menu->addChild(createSubmenuItem("Frame rate", "", [m, supports60, supports25, supports50](ui::Menu* sub) {
			sub->addChild(createCheckMenuItem("30 fps", "", [m] { return m->rate == 30; }, [m] { m->rate = 30; }));
			if (supports60 || m->rate == 60)
				sub->addChild(createCheckMenuItem("60 fps", "", [m] { return m->rate == 60; },
					[m] { m->rate = 60; }, !supports60));
			if (supports25 || m->rate == 25)
				sub->addChild(createCheckMenuItem("25 fps", "", [m] { return m->rate == 25; },
					[m] { m->rate = 25; }, !supports25));
			if (supports50 || m->rate == 50)
				sub->addChild(createCheckMenuItem("50 fps", "", [m] { return m->rate == 50; },
					[m] { m->rate = 50; }, !supports50));
		}));
		const auto modeNote = receiver.actualModeNote();
		if (!modeNote.empty()) menu->addChild(createMenuLabel(modeNote));
		const auto state = receiver.displayStatus();
		if (state == camera::Status::NoPermission)
			menu->addChild(createMenuLabel(camera::permissionHelp));
		else if (state == camera::Status::NoPicture)
			menu->addChild(createMenuLabel(camera::noPictureHelp));
		else if (state == camera::Status::HelperFailed) {
			if (!receiver.failureReason.empty())
				menu->addChild(createMenuLabel(receiver.failureReason));
			menu->addChild(createMenuItem("Try again", "", [this] { receiver.retry(); }));
		}
	}
};

Model* modelCamera = createModel<Camera, CameraWidget>("Camera");
