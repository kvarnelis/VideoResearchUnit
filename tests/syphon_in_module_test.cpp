#include "../src/SyphonIn.cpp"

#include <array>
#include <cassert>
#include <cstdio>

Plugin* pluginInstance = nullptr;

namespace {
using Status = SyphonInReceiverWidget::Status;
constexpr Module::ProcessArgs args {48000.f, 1.f / 48000.f, 0};
const SyphonServerInfo first {"App / Camera", "uuid-first"};
const SyphonServerInfo second {"App / Camera", "uuid-second"};

struct TestInputBridge : SyphonInputBridge {
	std::vector<SyphonServerInfo> directory {first, second};
	std::string connectedUUID;
	bool newFrame = false;
	bool failConnection = false;
	bool failRead = false;
	unsigned reads = 0;

	bool isAvailable() const override { return true; }
	std::vector<SyphonServerInfo> servers() const override { return directory; }
	bool connect(const std::string&) override { return false; }
	bool connectServer(const std::string& uuid) override {
		disconnect();
		if (!failConnection) {
			connectedUUID = uuid;
			newFrame = true;
		}
		return !failConnection;
	}
	void disconnect() override {
		connectedUUID.clear();
		newFrame = false;
	}
	bool isConnected() const override {
		return std::any_of(directory.begin(), directory.end(), [&](const SyphonServerInfo& server) {
			return server.uuid == connectedUUID;
		});
	}
	bool hasNewFrame() const override { return newFrame; }
	bool copyLatestTexture(SyphonTextureInfo&) override { return false; }
	bool copyLatestRgbaFrame(std::vector<unsigned char>& rgba, SyphonFrameInfo& info) override {
		++reads;
		newFrame = false;
		if (failRead) {
			return false;
		}
		rgba = {12, 34, 56, 80, 67, 89, 0, 0};
		info = {2, 1, 0.0};
		return true;
	}
	std::string lastError() const override { return ""; }
};

struct ReceiverRig {
	SyphonIn module;
	SyphonInReceiverWidget receiver;
	TestInputBridge* bridge = new TestInputBridge;

	ReceiverRig() {
		module.model = modelSyphonIn;
		receiver.module = &module;
		receiver.bridge.reset(bridge);
	}
	bool published() {
		module.process(args);
		VideoBusNode node;
		const bool on = videoBusReadNode(module.videoBus.id(), node);
		assert(on == module.outputActive.load());
		return on;
	}
	void assertCleared() {
		assert(!published());
		assert(!videoExternalFrameReadShared(module.externalFrameId));
		assert(module.latestWidth == 0 && module.latestHeight == 0);
	}
};

void testCapture() {
	ReceiverRig rig;
	rig.module.selectServer(first);
	renderService().setHiddenRendering(false);
	rig.receiver.step();
	assert(rig.bridge->reads == 0);
	assert(!rig.published());

	rig.receiver.drawFramebuffer();
	assert(rig.published());
	assert(rig.receiver.status == Status::Receiving);
	assert(rig.module.latestWidth == 2 && rig.module.latestHeight == 1);
	const auto held = videoExternalFrameReadShared(rig.module.externalFrameId);
	assert(held && (held->rgba == std::vector<unsigned char>{12, 34, 56, 255, 67, 89, 0, 255}));
	rig.bridge->newFrame = true;
	rig.receiver.step();
	assert(rig.bridge->reads == 1);

	renderService().setHiddenRendering(true);
	rig.receiver.step();
	assert(rig.bridge->reads == 2);
	const auto latest = videoExternalFrameReadShared(rig.module.externalFrameId);
	rig.receiver.step();
	rig.receiver.drawFramebuffer();
	assert(rig.bridge->reads == 2);
	assert(videoExternalFrameReadShared(rig.module.externalFrameId) == latest);
	assert(rig.published());

	// The selected server disappears while the widget is hidden and another app
	// advertises the same readable name. A single match can reconnect.
	rig.bridge->directory = {};
	rig.receiver.step();
	assert(rig.receiver.status == Status::Missing);
	rig.assertCleared();
	rig.bridge->directory = {second};
	rig.receiver.retryAt = {};
	rig.receiver.step();
	assert(rig.bridge->connectedUUID == second.uuid);
	assert(rig.published());

	rig.module.params[SyphonIn::ENABLE_PARAM].setValue(0.f);
	rig.receiver.step();
	assert(rig.bridge->connectedUUID.empty());
	assert(rig.receiver.status == Status::Off);
	rig.assertCleared();
	rig.module.params[SyphonIn::ENABLE_PARAM].setValue(1.f);
	assert(!rig.published());
	rig.receiver.step();
	assert(rig.published());

	APP->engine->addModule(&rig.module);
	APP->engine->bypassModule(&rig.module, true);
	rig.module.processBypass(args);
	assert(!videoBusIsActive(rig.module.videoBus.id()));
	rig.receiver.step();
	assert(rig.receiver.status == Status::Off && !rig.bridge->isConnected());
	assert(!videoExternalFrameReadShared(rig.module.externalFrameId));
	APP->engine->bypassModule(&rig.module, false);
	assert(!rig.published());
	rig.receiver.step();
	assert(rig.published());
	APP->engine->removeModule(&rig.module);

	rig.module.selectServer({});
	assert(rig.bridge->isConnected());
	rig.receiver.step();
	assert(rig.receiver.status == Status::None);
	assert(!rig.bridge->isConnected());
	rig.assertCleared();
}

void testSelectionAndFailures() {
	ReceiverRig rig;
	json_t* data = json_pack("{s:s}", "selectedServerName", first.name.c_str());
	rig.module.dataFromJson(data);
	json_decref(data);
	rig.receiver.step();
	assert(rig.receiver.status == Status::Ambiguous);
	assert(!rig.published());

	rig.module.selectServer(second);
	rig.receiver.step();
	assert(rig.bridge->connectedUUID == second.uuid);
	assert(rig.published());
	data = rig.module.dataToJson();
	assert(second.name == json_string_value(json_object_get(data, "selectedServerName")));
	assert(second.uuid == json_string_value(json_object_get(data, "selectedServerUUID")));
	json_decref(data);

	rig.bridge->failConnection = true;
	rig.module.selectServer(first);
	assert(!rig.published());
	rig.receiver.step();
	assert(rig.bridge->connectedUUID.empty());
	rig.assertCleared();

	rig.bridge->failConnection = false;
	rig.receiver.retryAt = {};
	rig.receiver.step();
	assert(rig.published());
	rig.bridge->newFrame = true;
	rig.bridge->failRead = true;
	rig.receiver.step();
	assert(rig.receiver.status == Status::ReadError);
	rig.assertCleared();
	rig.bridge->failRead = false;
	rig.receiver.retryAt = {};
	rig.receiver.step();
	assert(rig.published());

	rig.module.onReset({});
	assert(rig.module.selectedServerName.empty() && rig.module.selectedServerUUID.empty());
	rig.assertCleared();
	rig.module.selectServer(second);
	rig.receiver.step();
	assert(rig.published());
	data = json_object();
	rig.module.dataFromJson(data);
	json_decref(data);
	assert(rig.module.selectedServerName.empty() && rig.module.selectedServerUUID.empty());
	rig.assertCleared();
	rig.module.selectServer(second);
	rig.receiver.step();
	assert(rig.published());
	json_t* root = rig.module.toJson();
	json_object_del(root, "data");
	rig.module.fromJson(root);
	json_decref(root);
	assert(rig.module.selectedServerName.empty() && rig.module.selectedServerUUID.empty());
	rig.assertCleared();
}

void testSlotExhaustion() {
	std::array<int, kExternalFrameCount> frames;
	std::array<int, kVideoBusCount> buses;
	for (int& frame : frames) {
		frame = videoExternalFrameAllocate();
		assert(frame > 0);
	}
	for (int& bus : buses) {
		bus = videoBusAllocate();
		assert(bus > 0);
	}
	ReceiverRig rig;
	rig.module.selectServer(first);
	rig.receiver.step();
	assert(rig.receiver.status == Status::NoSlots);
	assert(rig.module.externalFrameId == 0 && rig.module.videoBus.id() == 0);
	assert(!rig.published());
	assert(rig.bridge->reads == 0);
	videoExternalFrameRelease(frames.back());
	frames.back() = 0;
	rig.receiver.retryAt = {};
	rig.receiver.step();
	assert(rig.module.externalFrameId > 0 && rig.module.videoBus.id() == 0);
	assert(!rig.published());
	assert(!videoExternalFrameReadShared(rig.module.externalFrameId));
	assert(rig.bridge->reads == 0);
	videoBusRelease(buses.back());
	buses.back() = 0;
	rig.receiver.retryAt = {};
	rig.receiver.step();
	assert(rig.published());

	for (int frame : frames) {
		videoExternalFrameRelease(frame);
	}
	for (int bus : buses) {
		videoBusRelease(bus);
	}
}
}

int main() {
	rack::Context context;
	context.engine = new rack::engine::Engine;
	rack::contextSet(&context);
	Plugin plugin;
	plugin.slug = "VideoResearchUnit";
	modelSyphonIn->plugin = &plugin;
	plugin.models.push_back(modelSyphonIn);
	rack::plugin::plugins.push_back(&plugin);
	testCapture();
	testSelectionAndFailures();
	testSlotExhaustion();
	rack::plugin::plugins.pop_back();
	modelSyphonIn->plugin = nullptr;
	plugin.models.clear();
	delete context.engine;
	context.engine = nullptr;
	rack::contextSet(nullptr);
	std::puts("Syphon In module tests passed");
}
