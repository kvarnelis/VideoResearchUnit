#include "../src/SyphonOut.cpp"
#include "video_external_frame.hpp"

#include <OpenGL/OpenGL.h>

#include <cassert>
#include <limits>
#include <unistd.h>
#include <vector>

Plugin* pluginInstance = nullptr;

void testSyphonOutModule(CGLContextObj (*createContext)(), void (*pump)(double)) {
	rack::Context rackContext;
	rackContext.engine = new rack::engine::Engine;
	rackContext.event = new rack::widget::EventState;
	rack::contextSet(&rackContext);

	auto context = createContext();
	assert(context && CGLSetCurrentContext(context) == kCGLNoError);
	{
		SyphonOut module;
		SyphonOutRenderWidget widget;
		widget.module = &module;
		module.serverLabel = "Out fixture " + std::to_string(getpid());
		const Module::ProcessArgs args {48000.f, 1.f / 48000.f, 0};

		auto* settings = json_object();
		json_object_set_new(settings, "frameSizeIndex", json_integer(std::numeric_limits<json_int_t>::max()));
		module.dataFromJson(settings);
		assert(module.frameSize().width == 1440);
		json_object_set_new(settings, "frameSizeIndex", json_integer(std::numeric_limits<json_int_t>::min()));
		module.dataFromJson(settings);
		assert(module.frameSize().width == 1024);
		assert(module.serverLabel == "Out fixture " + std::to_string(getpid()));
		json_decref(settings);

		VideoBusOwner source;
		const int slot = videoExternalFrameAllocate();
		assert(slot > 0);
		std::vector<unsigned char> pattern(32 * 32 * 4, 255);
		for (int pixel = 0; pixel < 32 * 32; ++pixel) {
			pattern[pixel * 4] = pixel < 32 * 16 ? 42 : 189;
			pattern[pixel * 4 + 3] = 87;
		}
		const auto publishSource = [&] {
			videoExternalFramePublish(slot, pattern.data(), 32, 32, 0);
			videoBusPublishExternalFrame(source.id(), slot);
		};
		publishSource();
		module.inputs[SyphonOut::VIDEO_BUS_INPUT].channels = 1;
		module.inputs[SyphonOut::VIDEO_BUS_INPUT].setVoltage(source.id());
		module.process(args);

		auto input = createSyphonInputBridge(true);
		const auto serverUUID = [&] {
			for (const auto& server : input->servers()) {
				if (server.name.find(module.serverName()) != std::string::npos) {
					return server.uuid;
				}
			}
			return std::string{};
		};
		const auto waitFor = [&](auto condition) {
			for (int i = 0; i < 200; ++i) {
				pump(0.05);
				if (condition()) {
					return true;
				}
			}
			return false;
		};
		const auto verifyFrame = [&](int width, int height) {
			assert(waitFor([&] { return input->hasNewFrame(); }));
			SyphonFrameInfo info;
			std::vector<unsigned char> rgba;
			assert(input->copyLatestRgbaFrame(rgba, info));
			assert(info.width == width && info.height == height);
			assert(rgba.size() == static_cast<size_t>(width) * height * 4);
			assert(rgba.front() == 42 && rgba[rgba.size() - 4] == 189);
			assert(rgba[3] == 87 && rgba.back() == 87);
		};
		const auto connect = [&] {
			assert(waitFor([&] { return !serverUUID().empty(); }));
			assert(input->connectServer(serverUUID()));
		};
		const auto verifyWithdrawal = [&] {
			assert(!module.framePublished.load());
			assert(waitFor([&] { return serverUUID().empty() && !input->isConnected(); }));
			input->disconnect();
		};

		auto& service = renderService();
		service.setThreadAutoStart(false);
		service.setThreadMode(true);
		widget.step();
		widget.drawFramebuffer();
		assert(!module.framePublished.load());
		service.runTickForTest();
		widget.drawFramebuffer();
		connect();
		verifyFrame(1024, 768);

		for (int i = 0; i < 3; ++i) {
			widget.drawFramebuffer();
			pump(0.05);
			assert(!input->hasNewFrame());
		}

		widget.lastDraw -= std::chrono::seconds(1);
		widget.step();
		assert(!module.framePublished.load());
		assert(input->isConnected());
		widget.drawFramebuffer();
		assert(module.framePublished.load());

		module.frameSizeIndex.store(1);
		widget.drawFramebuffer();
		service.runTickForTest();
		widget.drawFramebuffer();
		verifyFrame(1440, 1080);

		const std::string firstUUID = serverUUID();
		module.params[SyphonOut::ENABLE_PARAM].setValue(0.f);
		module.process(args);
		assert(module.lights[SyphonOut::SIGNAL_LIGHT].getBrightness() == 1.f);
		assert(CGLSetCurrentContext(nullptr) == kCGLNoError);
		widget.step();
		verifyWithdrawal();
		assert(CGLSetCurrentContext(context) == kCGLNoError);
		module.params[SyphonOut::ENABLE_PARAM].setValue(1.f);
		module.process(args);
		widget.drawFramebuffer();
		connect();
		assert(serverUUID() != firstUUID);
		verifyFrame(1440, 1080);

		module.processBypass(args);
		widget.step();
		verifyWithdrawal();
		module.process(args);
		widget.drawFramebuffer();
		connect();
		verifyFrame(1440, 1080);

		// The bus remains occupied while the render service confirms it has
		// no picture. Step alone must withdraw the existing server.
		videoExternalFrameClear(slot);
		service.runTickForTest();
		widget.step();
		verifyWithdrawal();
		assert(videoBusIsActive(source.id()));
		publishSource();
		service.runTickForTest();
		widget.drawFramebuffer();
		connect();
		verifyFrame(1440, 1080);

		widget.onContextDestroy({});
		assert(!widget.texture.isReady());
		verifyWithdrawal();
		assert(CGLSetCurrentContext(nullptr) == kCGLNoError);
		CGLDestroyContext(context);
		context = createContext();
		assert(context && CGLSetCurrentContext(context) == kCGLNoError);
		widget.drawFramebuffer();
		connect();
		verifyFrame(1440, 1080);

		videoBusClear(source.id());
		widget.step();
		verifyWithdrawal();
		widget.onContextDestroy({});
		service.setThreadMode(false);
		service.setThreadAutoStart(true);
		service.clear();
		videoExternalFrameRelease(slot);
	}

	assert(CGLSetCurrentContext(nullptr) == kCGLNoError);
	CGLDestroyContext(context);
	rack::contextSet(nullptr);
}
