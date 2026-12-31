// Round-trip test for the VRU Syphon bridge, run in one process.
//
// It creates an offscreen legacy OpenGL 2.1 context (the same profile Rack's
// NanoVG GL2 backend uses), publishes a known RGBA pattern through the output
// bridge, and reads it back through the input bridge. The received bytes must
// match the published bytes exactly.
//
// Build and run with: make test   (requires RASTERLAB_SYPHON=1 on macOS)

#include "syphon_bridge.hpp"

#import <Foundation/Foundation.h>
#import <OpenGL/gl.h>
#import <OpenGL/OpenGL.h>

#include <array>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace {

const int kWidth = 64;
const int kHeight = 48;
const double kTimeoutSeconds = 10.0;

void pumpRunLoop(double seconds) {
	[[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:seconds]];
}

// Each pixel encodes its own position so that any flip, swap or offset shows up.
void fillPattern(std::vector<unsigned char>& rgba) {
	rgba.resize(static_cast<size_t>(kWidth) * kHeight * 4);
	for (int y = 0; y < kHeight; ++y) {
		for (int x = 0; x < kWidth; ++x) {
			unsigned char* px = &rgba[(static_cast<size_t>(y) * kWidth + x) * 4];
			px[0] = static_cast<unsigned char>(x * 4);
			px[1] = static_cast<unsigned char>(y * 5);
			px[2] = static_cast<unsigned char>(x ^ y);
			px[3] = 80;
		}
	}
	// Mark the top-left pixel so an upside-down result is easy to recognise.
	rgba[0] = 250;
	rgba[1] = 3;
	rgba[2] = 7;
}

CGLContextObj createOffscreenContext() {
	CGLPixelFormatAttribute attributes[] = {
		kCGLPFAAccelerated,
		kCGLPFAOpenGLProfile, static_cast<CGLPixelFormatAttribute>(kCGLOGLPVersion_Legacy),
		kCGLPFAColorSize, static_cast<CGLPixelFormatAttribute>(24),
		kCGLPFAAlphaSize, static_cast<CGLPixelFormatAttribute>(8),
		static_cast<CGLPixelFormatAttribute>(0)
	};
	CGLPixelFormatObj format = nullptr;
	GLint count = 0;
	if (CGLChoosePixelFormat(attributes, &format, &count) != kCGLNoError || !format) {
		return nullptr;
	}
	CGLContextObj context = nullptr;
	CGLError error = CGLCreateContext(format, nullptr, &context);
	CGLDestroyPixelFormat(format);
	if (error != kCGLNoError) {
		return nullptr;
	}
	return context;
}

}

void testSyphonOutModule(CGLContextObj (*createContext)(), void (*pump)(double));

int main() {
	@autoreleasepool {
		CGLContextObj context = createOffscreenContext();
		if (!context) {
			std::fprintf(stderr, "FAIL: could not create an offscreen OpenGL context\n");
			return 2;
		}
		CGLSetCurrentContext(context);

		const std::string serverName = "VRU Test " + std::to_string(static_cast<long>([[NSProcessInfo processInfo] processIdentifier]));
		std::vector<unsigned char> sent;
		fillPattern(sent);

		GLuint boundTexture = 0;
		GLuint unpackBuffer = 0;
		glGenTextures(1, &boundTexture);
		glGenBuffers(1, &unpackBuffer);
		glBindTexture(GL_TEXTURE_2D, boundTexture);
		glBindBuffer(GL_PIXEL_UNPACK_BUFFER, unpackBuffer);
		const std::array<GLenum, 6> unpackState {
			GL_TEXTURE_BINDING_2D, GL_PIXEL_UNPACK_BUFFER_BINDING, GL_UNPACK_ALIGNMENT,
			GL_UNPACK_ROW_LENGTH, GL_UNPACK_SKIP_ROWS, GL_UNPACK_SKIP_PIXELS
		};
		const std::array<GLint, 6> expectedUnpack {
			static_cast<GLint>(boundTexture), static_cast<GLint>(unpackBuffer), 8, 73, 3, 5
		};
		for (size_t i = 2; i < unpackState.size(); ++i) {
			glPixelStorei(unpackState[i], expectedUnpack[i]);
		}

		OpenGlVideoTexture texture;
		const auto checkUnpack = [&] {
			for (size_t i = 0; i < unpackState.size(); ++i) {
				GLint actual = 0;
				glGetIntegerv(unpackState[i], &actual);
				assert(actual == expectedUnpack[i]);
			}
			assert(glGetError() == GL_NO_ERROR);
		};
		assert(texture.uploadRgba(sent.data(), kWidth, kHeight));
		checkUnpack();
		GLint maxTextureSize = 0;
		glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maxTextureSize);
		assert(!texture.uploadRgba(sent.data(), maxTextureSize + 1, kHeight));
		assert(!texture.isReady());
		checkUnpack();
		assert(texture.uploadRgba(sent.data(), kWidth, kHeight));
		assert(texture.uploadRgba(sent.data(), kWidth, kHeight));
		checkUnpack();
		glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
		glBindTexture(GL_TEXTURE_2D, 0);
		glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
		for (size_t i = 3; i < unpackState.size(); ++i) {
			glPixelStorei(unpackState[i], 0);
		}
		glDeleteBuffers(1, &unpackBuffer);
		glDeleteTextures(1, &boundTexture);

		std::unique_ptr<SyphonOutputBridge> output = createSyphonOutputBridge();
		std::unique_ptr<SyphonInputBridge> input = createSyphonInputBridge(true);
		if (!output->isAvailable() || !input->isAvailable()) {
			std::fprintf(stderr, "FAIL: Syphon bridge reports unavailable (%s)\n", output->lastError().c_str());
			return 2;
		}
		output->setServerName(serverName);

		const SyphonTextureInfo published = texture.info();

		// A client that joins after publication must be able to receive the
		// current picture even when the publisher never sends another frame.
		assert(output->publishTexture(published));
		std::string matchedName;
		NSDate* deadline = [NSDate dateWithTimeIntervalSinceNow:kTimeoutSeconds];
		while (matchedName.empty() && [deadline timeIntervalSinceNow] > 0) {
			pumpRunLoop(0.1);
			for (const std::string& name : input->serverNames()) {
				if (name.find(serverName) != std::string::npos) {
					matchedName = name;
					break;
				}
			}
		}
		if (matchedName.empty()) {
			std::fprintf(stderr, "FAIL: server '%s' never appeared in the Syphon directory\n", serverName.c_str());
			return 1;
		}
		if (!input->connect(matchedName)) {
			std::fprintf(stderr, "FAIL: connect failed: %s\n", input->lastError().c_str());
			return 1;
		}

		std::string firstUUID;
		for (const auto& server : input->servers()) {
			if (server.name == matchedName) {
				firstUUID = server.uuid;
			}
		}
		assert(!firstUUID.empty());

		// Wait for the earlier frame, then compare it byte for byte.
		std::vector<unsigned char> received;
		SyphonFrameInfo info;
		bool gotFrame = false;
		GLuint packBuffer = 0;
		glGenBuffers(1, &packBuffer);
		deadline = [NSDate dateWithTimeIntervalSinceNow:kTimeoutSeconds];
		while (!gotFrame && [deadline timeIntervalSinceNow] > 0) {
			pumpRunLoop(0.05);
			const std::array<GLenum, 5> packState {
				GL_PIXEL_PACK_BUFFER_BINDING, GL_PACK_ALIGNMENT, GL_PACK_ROW_LENGTH,
				GL_PACK_SKIP_ROWS, GL_PACK_SKIP_PIXELS
			};
			const std::array<GLint, 5> expected {static_cast<GLint>(packBuffer), 8, 73, 3, 5};
			glBindBuffer(GL_PIXEL_PACK_BUFFER, packBuffer);
			for (size_t i = 1; i < packState.size(); ++i) {
				glPixelStorei(packState[i], expected[i]);
			}
			gotFrame = input->hasNewFrame() && input->copyLatestRgbaFrame(received, info);
			for (size_t i = 0; i < packState.size(); ++i) {
				GLint actual = 0;
				glGetIntegerv(packState[i], &actual);
				assert(actual == expected[i]);
			}
			glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
			glPixelStorei(GL_PACK_ALIGNMENT, 4);
			for (size_t i = 2; i < packState.size(); ++i) {
				glPixelStorei(packState[i], 0);
			}
		}
		if (!gotFrame) {
			std::fprintf(stderr, "FAIL: no frame received: %s\n", input->lastError().c_str());
			return 1;
		}

		size_t mismatches = 0;
		if (info.width != kWidth || info.height != kHeight || received.size() != sent.size()) {
			std::fprintf(stderr, "FAIL: size mismatch: got %dx%d (%zu bytes), want %dx%d\n",
						 info.width, info.height, received.size(), kWidth, kHeight);
			return 1;
		}
		for (size_t i = 0; i < sent.size(); ++i) {
			if (sent[i] != received[i]) {
				++mismatches;
			}
		}

		std::printf("server: %s\n", matchedName.c_str());
		std::printf("frame: %dx%d, %zu of %zu bytes differ\n", info.width, info.height, mismatches, sent.size());
		if (mismatches != 0) {
			std::printf("FAIL\n");
			return 1;
		}

		// Two native servers can have identical display names. A UUID must target
		// the chosen server even from a UI pass with no current CGL context.
		auto duplicate = createSyphonOutputBridge();
		duplicate->setServerName(serverName);
		std::vector<unsigned char> distinct = sent;
		distinct[0] = 17;
		assert(texture.uploadRgba(distinct.data(), kWidth, kHeight));
		std::string secondUUID;
		deadline = [NSDate dateWithTimeIntervalSinceNow:kTimeoutSeconds];
		while (secondUUID.empty() && [deadline timeIntervalSinceNow] > 0) {
			duplicate->publishTexture(published);
			pumpRunLoop(0.05);
			for (const auto& server : input->servers()) {
				if (server.name == matchedName && server.uuid != firstUUID) {
					secondUUID = server.uuid;
				}
			}
		}
		assert(!secondUUID.empty());
		assert(!input->connect(matchedName));
		assert(!input->isConnected());
		CGLSetCurrentContext(nullptr);
		assert(input->connectServer(secondUUID));
		assert(CGLGetCurrentContext() == nullptr);
		gotFrame = false;
		deadline = [NSDate dateWithTimeIntervalSinceNow:kTimeoutSeconds];
		while (!gotFrame && [deadline timeIntervalSinceNow] > 0) {
			CGLSetCurrentContext(context);
			duplicate->publishTexture(published);
			CGLSetCurrentContext(nullptr);
			pumpRunLoop(0.05);
			gotFrame = input->hasNewFrame() && input->copyLatestRgbaFrame(received, info);
			assert(CGLGetCurrentContext() == nullptr);
		}
		assert(gotFrame && received == distinct);
		assert(input->isConnected());
		pumpRunLoop(0.1);
		assert(!input->hasNewFrame());
		duplicate->stop();
		assert(CGLGetCurrentContext() == nullptr);
		deadline = [NSDate dateWithTimeIntervalSinceNow:kTimeoutSeconds];
		while (input->isConnected() && [deadline timeIntervalSinceNow] > 0) {
			pumpRunLoop(0.05);
		}
		assert(!input->isConnected());
		input->disconnect();
		assert(CGLGetCurrentContext() == nullptr);
		CGLSetCurrentContext(context);
		output.reset();
		input.reset();
		glDeleteBuffers(1, &packBuffer);
		texture.destroy();
		CGLSetCurrentContext(nullptr);
		CGLDestroyContext(context);

		testSyphonOutModule(createOffscreenContext, pumpRunLoop);
		std::printf("PASS\n");
		return 0;
	}
}
