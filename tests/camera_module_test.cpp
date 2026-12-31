#include "../src/Camera.cpp"
#include "camera_mode.hpp"
#include "video_graph_renderer.hpp"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <limits>
#include <thread>

Plugin* pluginInstance = nullptr;

namespace {

using camera::Status;
constexpr Module::ProcessArgs args {48000.f, 1.f / 48000.f, 0};

class FakeClient final : public camera::Client {
public:
	camera::Catalog devices {{{"present", "Available Camera", false, true, true, true}}, "present",
		camera::Permission::Granted, true};
	ExternalVideoFrame frame {{25, 45, 33, 255, 220, 45, 33, 255}, 2, 1, 1.};
	Status state = Status::Live;
	std::string failureReason;
	int actualWidth = 0;
	int actualHeight = 0;
	double actualRate = 0.0;
	std::string lastSampledId;
	unsigned captures = 0;
	unsigned releases = 0;
	unsigned retries = 0;

	const camera::Catalog& catalog() override { return devices; }
	camera::Sample sample(const std::string& id, camera::Format) override {
		if (devices.ready) {
			assert(std::any_of(devices.devices.begin(), devices.devices.end(),
				[&](const camera::Device& device) { return device.id == id; }));
		}
		lastSampledId = id;
		++captures;
		return {state == Status::Live ? &frame : nullptr, state, failureReason,
			actualWidth, actualHeight, actualRate};
	}
	void releaseCapture() override { ++releases; }
	void retry() override { ++retries; }
};

void testNearestMode() {
	using camera::fourcc;
	using camera::ModeCandidate;
	using camera::RankedMode;
	const uint32_t k420v = fourcc('4', '2', '0', 'v');
	const uint32_t kBGRA = fourcc('B', 'G', 'R', 'A');
	const uint32_t k10Bit = fourcc('x', '4', '2', '0');
	const uint32_t kMjpg = fourcc('d', 'm', 'b', '1');

	// Size against rate: 1080p60 on a device with 1080p30 and 640x480@60 picks 1080p30.
	{
		std::vector<ModeCandidate> list {
			{640, 480, 60.0, 60.0, k420v, true, true, 0, 0},
			{1920, 1080, 30.0, 30.0, k420v, true, true, 1, 0},
		};
		RankedMode best;
		assert(camera::nearestMode(list, {1920, 1080, 60}, best));
		assert(best.candidate.width == 1920 && best.candidate.height == 1080 && best.candidate.formatIndex == 1);
	}

	// 50 Hz request picks 50 Hz mode over 60 Hz mode at the same size.
	{
		std::vector<ModeCandidate> list {
			{1280, 720, 60.0, 60.0, k420v, true, true, 0, 0},
			{1280, 720, 50.0, 50.0, k420v, true, true, 1, 0},
		};
		RankedMode best;
		assert(camera::nearestMode(list, {1280, 720, 50}, best));
		assert(best.candidate.formatIndex == 1 && best.clampedRate == 50.0);
	}

	// 29.97 and 59.94 broadcast rates match 30 and 60 fps requests cleanly.
	{
		std::vector<ModeCandidate> list {
			{1280, 720, 29.97, 29.97, k420v, true, true, 0, 0},
			{1280, 720, 25.0, 25.0, k420v, true, true, 1, 0},
		};
		RankedMode best;
		assert(camera::nearestMode(list, {1280, 720, 30}, best));
		assert(best.candidate.formatIndex == 0 && best.score < 1e-6);
	}
	{
		std::vector<ModeCandidate> list {
			{1280, 720, 50.0, 50.0, k420v, true, true, 0, 0},
			{1280, 720, 59.94, 59.94, k420v, true, true, 1, 0},
		};
		RankedMode best;
		assert(camera::nearestMode(list, {1280, 720, 60}, best));
		assert(best.candidate.formatIndex == 1 && best.score < 1e-6);
	}

	// Odd sizes: pick closest dimensions.
	{
		std::vector<ModeCandidate> list {
			{640, 480, 30.0, 30.0, k420v, true, true, 0, 0},
			{1296, 730, 30.0, 30.0, k420v, true, true, 1, 0},
			{2560, 1440, 30.0, 30.0, k420v, true, true, 2, 0},
		};
		RankedMode best;
		assert(camera::nearestMode(list, {1280, 720, 30}, best));
		assert(best.candidate.formatIndex == 1);
	}

	// Interlaced beside progressive at equal score: prefer progressive.
	{
		std::vector<ModeCandidate> list {
			{1280, 720, 30.0, 30.0, kBGRA, false, true, 0, 0},
			{1280, 720, 30.0, 30.0, k420v, true, true, 1, 0},
		};
		RankedMode best;
		assert(camera::nearestMode(list, {1280, 720, 30}, best));
		assert(best.candidate.progressive && best.candidate.formatIndex == 1);
	}

	// 10-bit and compressed beside 8-bit at equal score: prefer 8-bit standard-range.
	{
		std::vector<ModeCandidate> list {
			{1280, 720, 30.0, 30.0, kMjpg, true, true, 0, 0},
			{1280, 720, 30.0, 30.0, k10Bit, true, true, 1, 0},
			{1280, 720, 30.0, 30.0, k420v, true, true, 2, 0},
		};
		const auto ranked = camera::rankModes(list, {1280, 720, 30});
		assert(ranked.size() == 3);
		assert(ranked[0].candidate.formatIndex == 2); // 8-bit
		assert(ranked[1].candidate.formatIndex == 1); // 10-bit
		assert(ranked[2].candidate.formatIndex == 0); // compressed
	}

	// Only video media type is eligible.
	{
		std::vector<ModeCandidate> list {
			{1280, 720, 30.0, 30.0, k420v, true, false, 0, 0},
			{640, 480, 30.0, 30.0, k420v, true, true, 1, 0},
		};
		RankedMode best;
		assert(camera::nearestMode(list, {1280, 720, 30}, best));
		assert(best.candidate.formatIndex == 1);
	}
}

void testParseHelperArgs() {
	camera::ParsedHelperArgs parsed {};
	// Standard flags plus unknown system launch arguments in arbitrary order.
	assert(camera::parseHelperArgs({
		"VRU Camera", "-psn_0_12345", "--directory", "/tmp/dir", "--test-pattern",
		"-ApplePersistenceIgnoreState", "YES", "--device", "cam1", "--parent", "4242"
	}, parsed));
	assert(parsed.mode == camera::HelperMode::TestPattern);
	assert(parsed.parent == 4242);
	assert(parsed.directory == "/tmp/dir");
	assert(parsed.device == "cam1");

	// Catalog requires empty device; capture requires non-empty device.
	assert(camera::parseHelperArgs(
		{"VRU Camera", "--catalog", "--parent", "100", "--directory", "/tmp/d", "--device", ""}, parsed));
	assert(!camera::parseHelperArgs(
		{"VRU Camera", "--catalog", "--parent", "100", "--directory", "/tmp/d", "--device", "x"}, parsed));
	assert(!camera::parseHelperArgs(
		{"VRU Camera", "--capture", "--parent", "100", "--directory", "/tmp/d", "--device", ""}, parsed));
	assert(camera::parseHelperArgs(
		{"VRU Camera", "--capture", "--parent", "100", "--directory", "/tmp/d", "--device", "cam1"}, parsed));
	// Duplicate mode or missing parent rejected.
	assert(!camera::parseHelperArgs(
		{"VRU Camera", "--catalog", "--capture", "--parent", "100", "--directory", "/tmp/d", "--device", "x"}, parsed));
	assert(!camera::parseHelperArgs(
		{"VRU Camera", "--test-pattern", "--directory", "/tmp/d", "--device", ""}, parsed));
}

void testModule() {
	static_assert(Camera::MIRROR_PARAM == 0 && Camera::FIT_PARAM == 1 && Camera::FREEZE_PARAM == 2);
	static_assert(Camera::FREEZE_INPUT == 0 && Camera::VIDEO_BUS_OUTPUT == 0 && Camera::STATUS_LIGHT == 0);
	Camera module;
	module.model = modelCamera;
	assert(module.params.size() == 3 && module.inputs.size() == 1 && module.outputs.size() == 1);
	assert(module.lights.size() == 1 && module.sizeIndex == 1 && module.rate == 30);
	assert(module.selectedId.empty() && module.selectedName.empty());
	for (auto& param : module.params) assert(param.getValue() == 0.f);
	assert(camera::createClient() == nullptr);
	CameraReceiver receiver;
	receiver.module = &module;
	auto* client = new FakeClient;
	receiver.client.reset(client);

	module.process(args);
	assert(module.outputs[Camera::VIDEO_BUS_OUTPUT].getVoltage() == module.bus.id());
	VideoBusNode node;
	assert(!videoBusReadNode(module.bus.id(), node));
	receiver.update();
	module.process(args);
	assert(videoBusReadNode(module.bus.id(), node) && node.externalFrameId == module.externalId);
	assert(std::string(camera::statusText(receiver.displayStatus())) == "LIVE");

	// Actual mode mismatch note when actual differs from requested; empty when matching or 29.97 vs 30.
	client->actualWidth = 1280;
	client->actualHeight = 720;
	client->actualRate = 29.97;
	receiver.update();
	assert(receiver.actualModeNote().empty());
	client->actualWidth = 640;
	client->actualHeight = 480;
	client->actualRate = 25.0;
	receiver.update();
	assert(receiver.actualModeNote().find("640") != std::string::npos);
	assert(receiver.actualModeNote().find("25 fps") != std::string::npos);
	client->actualWidth = 0;
	client->actualHeight = 0;
	client->actualRate = 0.0;

	module.inputs[Camera::FREEZE_INPUT].channels = 1;
	for (const float volts : {std::numeric_limits<float>::infinity(), -std::numeric_limits<float>::infinity(),
							std::numeric_limits<float>::quiet_NaN()}) {
		module.inputs[Camera::FREEZE_INPUT].setVoltage(5.f);
		module.process(args);
		assert(module.held.load());
		module.inputs[Camera::FREEZE_INPUT].setVoltage(volts);
		module.process(args);
		assert(!module.held.load());
	}
	module.inputs[Camera::FREEZE_INPUT].setVoltage(0.f);
	module.params[Camera::FREEZE_PARAM].setValue(1.f);
	module.process(args);
	assert(module.held.load());
	module.params[Camera::MIRROR_PARAM].setValue(1.f);
	module.params[Camera::FIT_PARAM].setValue(1.f);
	module.select("missing", "My Saved Camera");
	module.sizeIndex = 2;
	module.rate = 60;

	auto* json = module.toJson();
	Camera restored;
	restored.model = modelCamera;
	restored.fromJson(json);
	json_decref(json);
	assert(restored.selectedId == "missing" && restored.selectedName == "My Saved Camera");
	assert(restored.sizeIndex == 2 && restored.rate == 60);
	for (int id : {Camera::MIRROR_PARAM, Camera::FIT_PARAM, Camera::FREEZE_PARAM})
		assert(restored.params[id].getValue() == 1.f);
	assert(restored.bus.id() && restored.bus.id() != module.bus.id());

	// 25 and 50 fps round-trip; out-of-range size/rate fall back to defaults.
	for (int r : {25, 50, 30, 60}) {
		restored.rate = r;
		auto* j = restored.toJson();
		Camera check;
		check.model = modelCamera;
		check.fromJson(j);
		json_decref(j);
		assert(check.rate == r);
	}
	{
		json_t* bad = json_object();
		json_object_set_new(bad, "size", json_integer(-1));
		json_object_set_new(bad, "fps", json_integer(120));
		restored.dataFromJson(bad);
		json_decref(bad);
		assert(restored.sizeIndex == 1 && restored.rate == 30);

		bad = json_object();
		json_object_set_new(bad, "size", json_integer(9));
		json_object_set_new(bad, "fps", json_string("60"));
		restored.dataFromJson(bad);
		json_decref(bad);
		assert(restored.sizeIndex == 1 && restored.rate == 30);
	}

	// Data-less preset resets camera choice, size and rate (item 22).
	{
		restored.select("camX", "Cam X");
		restored.sizeIndex = 2;
		restored.rate = 50;
		json_t* noData = json_object();
		json_object_set_new(noData, "plugin", json_string("VideoResearchUnit"));
		json_object_set_new(noData, "model", json_string("Camera"));
		restored.fromJson(noData);
		json_decref(noData);
		assert(restored.selectedId.empty() && restored.selectedName.empty());
		assert(restored.sizeIndex == 1 && restored.rate == 30);
	}

	// onReset clears camera choice, size, rate and params.
	{
		restored.select("camY", "Cam Y");
		restored.sizeIndex = 0;
		restored.rate = 25;
		restored.params[Camera::MIRROR_PARAM].setValue(1.f);
		restored.onReset({});
		assert(restored.selectedId.empty() && restored.selectedName.empty());
		assert(restored.sizeIndex == 1 && restored.rate == 30);
		assert(restored.params[Camera::MIRROR_PARAM].getValue() == 0.f);
	}

	const unsigned capturesBeforeMissing = client->captures;
	receiver.update();
	module.process(args);
	assert(receiver.detail == "My Saved Camera (missing)" && module.selectedId == "missing");
	assert(std::string(camera::statusText(receiver.displayStatus())) == "NO CAMERA");
	assert(client->captures == capturesBeforeMissing);
	assert(!videoBusReadNode(module.bus.id(), node));

	client->devices.devices.push_back({"missing", "My Saved Camera", false, true, true, true});
	module.params[Camera::FREEZE_PARAM].setValue(0.f);
	module.process(args);
	receiver.update();
	assert(receiver.status == Status::Live && module.selectedId == "missing" &&
		client->captures == capturesBeforeMissing + 1);

	// NO PICTURE state and tooltip text (item 4).
	client->state = Status::NoPicture;
	receiver.update();
	assert(std::string(camera::statusText(receiver.displayStatus())) == "NO PICTURE");
	assert(std::string(camera::noPictureHelp).find("not sending a picture") != std::string::npos);

	// HELPER FAILED state, reason and retry (item 14).
	client->state = Status::HelperFailed;
	client->failureReason = "Helper exited unexpectedly.";
	receiver.update();
	assert(std::string(camera::statusText(receiver.displayStatus())) == "HELPER FAILED");
	assert(receiver.failureReason == "Helper exited unexpectedly.");
	const unsigned retriesBefore = client->retries;
	receiver.retry();
	assert(client->retries == retriesBefore + 1);

	client->state = Status::Live;
	client->failureReason.clear();
	module.select({}, {});
	client->state = Status::NoPermission;
	receiver.update();
	assert(std::string(camera::statusText(receiver.displayStatus())) == "NO PERMISSION");
	assert(std::string(camera::permissionHelp).find("Privacy & Security, Camera") != std::string::npos);
	module.onBypass({});
	assert(std::string(camera::statusText(receiver.displayStatus())) == "WAITING");
	module.processBypass(args);
	assert(module.outputs[Camera::VIDEO_BUS_OUTPUT].getVoltage() == 0.f);
	assert(module.lights[Camera::STATUS_LIGHT].getBrightness() == 0.f);
	receiver.update();
	assert(!receiver.client);
	assert(!videoBusReadNode(module.bus.id(), node));
	module.onUnBypass({});
}

void testFreezeUnplugAndCatalogLoss() {
	Camera module;
	CameraReceiver receiver;
	receiver.module = &module;
	auto* client = new FakeClient;
	receiver.client.reset(client);

	receiver.update();
	module.process(args);
	assert(module.readyId.load() != 0);
	const int heldSlot = module.readyId.load();

	// Freeze and unplug camera -> held frame stays on the bus!
	module.params[Camera::FREEZE_PARAM].setValue(1.f);
	module.process(args);
	client->devices.devices.clear();
	receiver.update();
	module.process(args);
	assert(module.readyId.load() == heldSlot);
	VideoBusNode node;
	assert(videoBusReadNode(module.bus.id(), node) && node.externalFrameId == heldSlot);

	// Suspend camera while still frozen -> held frame stays!
	client->devices.devices.push_back({"present", "Available Camera", true, true, true, true});
	receiver.update();
	assert(module.readyId.load() == heldSlot);

	// Catalogue loss while frozen -> held frame stays!
	client->devices.ready = false;
	receiver.update();
	assert(module.readyId.load() == heldSlot);

	// Un-freezing while camera is still missing clears the held frame.
	client->devices.ready = true;
	client->devices.devices.clear();
	module.params[Camera::FREEZE_PARAM].setValue(0.f);
	module.process(args);
	receiver.update();
	assert(module.readyId.load() == 0);

	// Re-acquire live frame, freeze, then user picks another camera -> clears held frame!
	client->devices.devices.push_back({"present", "Available Camera", false, true, true, true});
	client->devices.devices.push_back({"other", "Other Camera", false, true, true, true});
	receiver.update();
	module.process(args);
	assert(module.readyId.load() != 0);
	module.params[Camera::FREEZE_PARAM].setValue(1.f);
	module.process(args);
	module.select("other", "Other Camera");
	receiver.update();
	assert(module.readyId.load() == 0);

	// Running (unfrozen) capture is NOT released when catalogue becomes unavailable.
	module.params[Camera::FREEZE_PARAM].setValue(0.f);
	module.process(args);
	receiver.update();
	assert(receiver.status == Status::Live);
	const unsigned releasesBefore = client->releases;
	const unsigned capturesBefore = client->captures;
	client->devices.ready = false;
	receiver.update();
	assert(client->releases == releasesBefore);
	assert(client->captures == capturesBefore + 1);
	assert(receiver.status == Status::Live);
}

void testDefaultCameraLatching() {
	Camera module;
	CameraReceiver receiver;
	receiver.module = &module;
	auto* client = new FakeClient;
	client->devices.devices = {
		{"camA", "Built-in Camera", false, true, true, true},
		{"camB", "Phone Camera", false, true, true, true},
	};
	client->devices.defaultId = "camA";
	receiver.client.reset(client);

	// Starts on camA.
	receiver.update();
	assert(client->lastSampledId == "camA" && receiver.effectiveId == "camA");

	// System preferred camera changes to camB while camA is still connected -> stays latched on camA!
	client->devices.defaultId = "camB";
	receiver.update();
	assert(client->lastSampledId == "camA" && receiver.effectiveId == "camA");

	// User re-selects "Default camera" -> un-latches and switches to camB.
	module.select({}, {});
	receiver.update();
	assert(client->lastSampledId == "camB" && receiver.effectiveId == "camB");

	// camB disappears -> re-resolves to camA.
	client->devices.devices.pop_back();
	client->devices.defaultId = "camA";
	receiver.update();
	assert(client->lastSampledId == "camA" && receiver.effectiveId == "camA");
}

void testDeniedPermissionSkipsCapture() {
	for (const auto perm : {camera::Permission::Denied, camera::Permission::Restricted}) {
		Camera module;
		CameraReceiver receiver;
		receiver.module = &module;
		auto* client = new FakeClient;
		client->devices.permission = perm;
		receiver.client.reset(client);
		receiver.update();
		assert(receiver.displayStatus() == Status::NoPermission);
		assert(client->captures == 0);
	}
}

void testBusRetry() {
	std::vector<std::unique_ptr<VideoBusOwner>> owners;
	for (int i = 0; i < kVideoBusCount; ++i) owners.push_back(std::make_unique<VideoBusOwner>());
	Camera module;
	CameraReceiver receiver;
	receiver.module = &module;
	auto* client = new FakeClient;
	receiver.client.reset(client);
	assert(module.bus.id() == 0);
	module.process(args);
	assert(module.bus.id() == 0);
	receiver.update();
	assert(std::string(camera::statusText(receiver.displayStatus())) == "NO FREE SLOT");
	const int freed = owners.back()->id();
	owners.pop_back();
	module.process(args);
	assert(module.bus.id() == freed);
	assert(module.outputs[0].getVoltage() == static_cast<float>(freed));
	receiver.update();
	assert(std::string(camera::statusText(receiver.displayStatus())) == "LIVE");
}

void testFitPixelAspectAndBufferReuse() {
	VideoGraphRenderer renderer;
	VideoBusOwner bus;
	const int slot = videoExternalFrameAllocate();
	assert(slot > 0);
	videoBusPublishExternalFrame(bus.id(), slot);

	auto makeSolid = [](int w, int h, unsigned char r, unsigned char g, unsigned char b) {
		std::vector<unsigned char> rgba(static_cast<size_t>(w) * h * 4);
		for (size_t i = 0; i < rgba.size(); i += 4) {
			rgba[i] = r;
			rgba[i + 1] = g;
			rgba[i + 2] = b;
			rgba[i + 3] = 255;
		}
		return rgba;
	};

	// Square pixels: 4:3 (640x480) fitted into 16:9 (320x180) -> pillarboxed 240x180, 40 px black bars each side.
	const auto sq43 = makeSolid(640, 480, 200, 100, 50);
	videoExternalFramePublish(slot, sq43.data(), 640, 480, 1.0, true, 1.f);
	const auto pillar = renderer.renderBus(bus.id(), 320, 180);
	assert(pillar.size() == 320 * 180 * 4);
	assert(pillar[0] == 0 && pillar[3] == 255);               // x=0 black bar
	assert(pillar[39 * 4] == 0 && pillar[39 * 4 + 3] == 255); // x=39 black bar
	assert(pillar[40 * 4] == 200);                            // x=40 active picture
	assert(pillar[279 * 4] == 200);                           // x=279 active picture
	assert(pillar[280 * 4] == 0 && pillar[280 * 4 + 3] == 255); // x=280 right black bar

	// PAL 720x576 with pixel aspect 16/15 (720 * 16/15 = 768 -> 4:3 display) into 320x180 -> exact 240x180 pillarbox!
	const auto pal = makeSolid(720, 576, 180, 90, 40);
	videoExternalFramePublish(slot, pal.data(), 720, 576, 2.0, true, 16.f / 15.f);
	const auto palFit169 = renderer.renderBus(bus.id(), 320, 180);
	assert(palFit169[39 * 4] == 0 && palFit169[40 * 4] == 180 && palFit169[279 * 4] == 180 && palFit169[280 * 4] == 0);
	// Same PAL 4:3 source into 4:3 output (320x240) fills completely without bars.
	const auto palFit43 = renderer.renderBus(bus.id(), 320, 240);
	assert(palFit43[0] == 180 && palFit43[(320 * 240 - 1) * 4] == 180);

	// NTSC 720x480 with pixel aspect 8/9 (720 * 8/9 = 640 -> 4:3 display) into 320x180 -> exact 240x180 pillarbox!
	const auto ntsc = makeSolid(720, 480, 170, 80, 30);
	videoExternalFramePublish(slot, ntsc.data(), 720, 480, 3.0, true, 8.f / 9.f);
	const auto ntscFit169 = renderer.renderBus(bus.id(), 320, 180);
	assert(ntscFit169[39 * 4] == 0 && ntscFit169[40 * 4] == 170 && ntscFit169[279 * 4] == 170 && ntscFit169[280 * 4] == 0);

	// Repeated FIT render reuses renderer's buffer cleanly and stays bit-identical.
	const auto repeat = renderer.renderBus(bus.id(), 320, 180);
	assert(repeat == ntscFit169);

	videoExternalFrameRelease(slot);
}

void testConcurrentHandoff() {
	Camera module;
	CameraReceiver receiver;
	receiver.module = &module;
	auto* client = new FakeClient;
	receiver.client.reset(client);
	client->frame.width = 64;
	client->frame.height = 32;
	client->frame.rgba.resize(64 * 32 * 4);
	std::atomic<bool> stop {false};
	std::atomic<unsigned> rendered {0};
	std::thread engine([&] {
		while (!stop.load(std::memory_order_acquire)) module.process(args);
	});
	std::thread render([&] {
		VideoGraphRenderer renderer;
		while (!stop.load(std::memory_order_acquire)) {
			const auto& frame = renderer.renderBus(module.bus.id(), 64, 32);
			if (frame.empty()) continue;
			assert(std::all_of(frame.begin(), frame.end(), [&](auto byte) { return byte == frame.front(); }));
			++rendered;
		}
	});
	for (int i = 0; i < 1500; ++i) {
		client->frame.timestampSeconds = i;
		std::fill(client->frame.rgba.begin(), client->frame.rgba.end(), static_cast<unsigned char>(i));
		receiver.update();
		if (i % 13 == 0) receiver.clear();
	}
	for (int i = 0; !rendered.load() && i < 200; ++i)
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	stop.store(true, std::memory_order_release);
	engine.join();
	render.join();
	assert(rendered.load() > 0);
}

} // namespace

int main(int argc, char**) {
	if (argc == 1) {
		testNearestMode();
		testParseHelperArgs();
		testFitPixelAspectAndBufferReuse();

		rack::Context context;
		auto engine = std::make_unique<rack::engine::Engine>();
		context.engine = engine.get();
		rack::contextSet(&context);
		Plugin plugin;
		plugin.slug = "VideoResearchUnit";
		plugin.addModel(modelCamera);
		rack::plugin::plugins.push_back(&plugin);
		testModule();
		testFreezeUnplugAndCatalogLoss();
		testDefaultCameraLatching();
		testDeniedPermissionSkipsCapture();
		testBusRetry();
		rack::plugin::plugins.pop_back();
		plugin.models.clear();
		modelCamera->plugin = nullptr;
		engine.reset();
		context.engine = nullptr;
		rack::contextSet(nullptr);
	}
	testConcurrentHandoff();
	std::puts("Camera module tests passed");
}
