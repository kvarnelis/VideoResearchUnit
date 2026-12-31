#include "syphon_bridge.hpp"

#ifdef RASTERLAB_WITH_SYPHON

#import <Cocoa/Cocoa.h>
#import <OpenGL/gl.h>
#import <OpenGL/glext.h>
#import <OpenGL/OpenGL.h>
// Vendored, prefixed copy of Syphon.framework (see scripts/build-syphon-framework.sh).
#import <RLSyphon/RLSyphon.h>

#include <algorithm>
#include <cstring>
#include <memory>

namespace {
NSString* nsStringFromStd(const std::string& value) {
	return [NSString stringWithUTF8String:value.empty() ? "Video Research Unit" : value.c_str()];
}

std::string stdStringFromNSString(NSString* value) {
	return value ? std::string([value UTF8String]) : std::string();
}

// Name shown in the Syphon server list, "App / Server" when both are known.
std::string displayNameForServer(NSDictionary* serverDescription) {
	NSString* name = [serverDescription objectForKey:RLSyphonServerDescriptionNameKey];
	NSString* appName = [serverDescription objectForKey:RLSyphonServerDescriptionAppNameKey];
	const std::string serverName = stdStringFromNSString(name);
	const std::string applicationName = stdStringFromNSString(appName);
	if (!applicationName.empty() && !serverName.empty()) {
		return applicationName + " / " + serverName;
	}
	if (!serverName.empty()) {
		return serverName;
	}
	return applicationName.empty() ? "Unnamed Syphon Server" : applicationName;
}

#ifndef GL_TEXTURE_BINDING_RECTANGLE_EXT
#define GL_TEXTURE_BINDING_RECTANGLE_EXT 0x84F6
#endif
#ifndef GL_VERTEX_ARRAY_BINDING
#define GL_VERTEX_ARRAY_BINDING GL_VERTEX_ARRAY_BINDING_APPLE
#endif

// Saves the GL state that Syphon's publish/bind calls and the plugin's readback may change, and
// restores it on destruction. Rack draws every widget into one shared GL context, so any binding,
// enable or pixel-store value left behind here leaks into the widgets drawn after this one.
class GlStateGuard {
public:
	GlStateGuard() {
		glGetIntegerv(GL_ACTIVE_TEXTURE, &activeTexture);
		glGetIntegerv(GL_TEXTURE_BINDING_2D, &textureBinding2D);
		glGetIntegerv(GL_TEXTURE_BINDING_RECTANGLE_EXT, &textureBindingRectangle);
		glGetIntegerv(GL_CURRENT_PROGRAM, &program);
		glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &arrayBuffer);
		glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vertexArray);
		glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING_EXT, &drawFramebuffer);
		glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING_EXT, &readFramebuffer);
		glGetIntegerv(GL_VIEWPORT, viewport);
		glGetIntegerv(GL_SCISSOR_BOX, scissorBox);
		glGetIntegerv(GL_PACK_ALIGNMENT, &packAlignment);
		glGetIntegerv(GL_UNPACK_ALIGNMENT, &unpackAlignment);
		glGetIntegerv(GL_UNPACK_ROW_LENGTH, &unpackRowLength);
		glGetIntegerv(GL_BLEND_SRC_RGB, &blendSrcRgb);
		glGetIntegerv(GL_BLEND_DST_RGB, &blendDstRgb);
		glGetIntegerv(GL_BLEND_SRC_ALPHA, &blendSrcAlpha);
		glGetIntegerv(GL_BLEND_DST_ALPHA, &blendDstAlpha);
		glGetIntegerv(GL_BLEND_EQUATION_RGB, &blendEquationRgb);
		glGetIntegerv(GL_BLEND_EQUATION_ALPHA, &blendEquationAlpha);
		glGetFloatv(GL_COLOR_CLEAR_VALUE, clearColor);
		glGetBooleanv(GL_COLOR_WRITEMASK, colorWriteMask);
		blendEnabled = glIsEnabled(GL_BLEND);
		depthTestEnabled = glIsEnabled(GL_DEPTH_TEST);
		stencilTestEnabled = glIsEnabled(GL_STENCIL_TEST);
		cullFaceEnabled = glIsEnabled(GL_CULL_FACE);
		scissorTestEnabled = glIsEnabled(GL_SCISSOR_TEST);
	}

	~GlStateGuard() {
		// Restore bindings on the unit that was active, then the unit itself.
		glActiveTexture(static_cast<GLenum>(activeTexture));
		glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(textureBinding2D));
		glBindTexture(GL_TEXTURE_RECTANGLE_EXT, static_cast<GLuint>(textureBindingRectangle));
		glBindVertexArrayAPPLE(static_cast<GLuint>(vertexArray));
		glBindBuffer(GL_ARRAY_BUFFER, static_cast<GLuint>(arrayBuffer));
		glUseProgram(static_cast<GLuint>(program));
		glBindFramebufferEXT(GL_DRAW_FRAMEBUFFER_EXT, static_cast<GLuint>(drawFramebuffer));
		glBindFramebufferEXT(GL_READ_FRAMEBUFFER_EXT, static_cast<GLuint>(readFramebuffer));
		glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
		glScissor(scissorBox[0], scissorBox[1], scissorBox[2], scissorBox[3]);
		glPixelStorei(GL_PACK_ALIGNMENT, packAlignment);
		glPixelStorei(GL_UNPACK_ALIGNMENT, unpackAlignment);
		glPixelStorei(GL_UNPACK_ROW_LENGTH, unpackRowLength);
		glBlendFuncSeparate(static_cast<GLenum>(blendSrcRgb), static_cast<GLenum>(blendDstRgb),
							static_cast<GLenum>(blendSrcAlpha), static_cast<GLenum>(blendDstAlpha));
		glBlendEquationSeparate(static_cast<GLenum>(blendEquationRgb), static_cast<GLenum>(blendEquationAlpha));
		glClearColor(clearColor[0], clearColor[1], clearColor[2], clearColor[3]);
		glColorMask(colorWriteMask[0], colorWriteMask[1], colorWriteMask[2], colorWriteMask[3]);
		setEnabled(GL_BLEND, blendEnabled);
		setEnabled(GL_DEPTH_TEST, depthTestEnabled);
		setEnabled(GL_STENCIL_TEST, stencilTestEnabled);
		setEnabled(GL_CULL_FACE, cullFaceEnabled);
		setEnabled(GL_SCISSOR_TEST, scissorTestEnabled);
	}

	GlStateGuard(const GlStateGuard&) = delete;
	GlStateGuard& operator=(const GlStateGuard&) = delete;

private:
	static void setEnabled(GLenum capability, GLboolean enabled) {
		if (enabled) {
			glEnable(capability);
		}
		else {
			glDisable(capability);
		}
	}

	GLint activeTexture = GL_TEXTURE0;
	GLint textureBinding2D = 0;
	GLint textureBindingRectangle = 0;
	GLint program = 0;
	GLint arrayBuffer = 0;
	GLint vertexArray = 0;
	GLint drawFramebuffer = 0;
	GLint readFramebuffer = 0;
	GLint viewport[4] = {0, 0, 0, 0};
	GLint scissorBox[4] = {0, 0, 0, 0};
	GLint packAlignment = 4;
	GLint unpackAlignment = 4;
	GLint unpackRowLength = 0;
	GLint blendSrcRgb = GL_ONE;
	GLint blendDstRgb = GL_ZERO;
	GLint blendSrcAlpha = GL_ONE;
	GLint blendDstAlpha = GL_ZERO;
	GLint blendEquationRgb = GL_FUNC_ADD;
	GLint blendEquationAlpha = GL_FUNC_ADD;
	GLfloat clearColor[4] = {0.f, 0.f, 0.f, 0.f};
	GLboolean colorWriteMask[4] = {GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE};
	GLboolean blendEnabled = GL_FALSE;
	GLboolean depthTestEnabled = GL_FALSE;
	GLboolean stencilTestEnabled = GL_FALSE;
	GLboolean cullFaceEnabled = GL_FALSE;
	GLboolean scissorTestEnabled = GL_FALSE;
};
}

class MacSyphonOutputBridge final : public SyphonOutputBridge {
public:
	~MacSyphonOutputBridge() override {
		stop();
	}

	void stop() override {
		@autoreleasepool {
			if (server) {
				[server stop];
				[server release];
				server = nil;
			}
		}
		serverContext = nullptr;
	}

	bool isAvailable() const override {
		return true;
	}

	void setServerName(const std::string& name) override {
		const std::string requested = name.empty() ? "Video Research Unit" : name;
		if (requested == serverName) {
			return;
		}
		serverName = requested;
		@autoreleasepool {
			if (server) {
				// Changing the name re-announces the server, so do it only on change.
				server.name = nsStringFromStd(serverName);
			}
		}
	}

	bool publishTexture(const SyphonTextureInfo& texture) override {
		if (!texture.textureName || texture.width <= 0 || texture.height <= 0) {
			lastErrorText = "No OpenGL texture to publish";
			return false;
		}

		@autoreleasepool {
			CGLContextObj currentContext = CGLGetCurrentContext();
			if (!currentContext) {
				lastErrorText = "No current CGL context for Syphon output";
				return false;
			}

			GlStateGuard glState;
			if (!server || serverContext != currentContext) {
				stop();

				server = [[RLSyphonOpenGLServer alloc] initWithName:nsStringFromStd(serverName) context:currentContext options:nil];
				serverContext = currentContext;
				if (!server) {
					lastErrorText = "Could not create Syphon output server";
					return false;
				}
			}

			NSRect region = NSMakeRect(0.0, 0.0, texture.width, texture.height);
			NSSize size = NSMakeSize(texture.width, texture.height);
			[server publishFrameTexture:static_cast<GLuint>(texture.textureName)
						  textureTarget:static_cast<GLenum>(texture.textureTarget)
							imageRegion:region
					  textureDimensions:size
								flipped:texture.flipped ? YES : NO];
		}

		lastErrorText.clear();
		return true;
	}

	bool publishRgbaFrame(const unsigned char*, int, int) override {
		lastErrorText = "Syphon output requires an OpenGL texture";
		return false;
	}

	std::string lastError() const override {
		return lastErrorText;
	}

private:
	RLSyphonOpenGLServer* server = nil;
	CGLContextObj serverContext = nullptr;
	std::string serverName = "Video Research Unit";
	std::string lastErrorText;
};


namespace {
class ScopedCglContext {
public:
	explicit ScopedCglContext(CGLContextObj requested) : previous(CGLGetCurrentContext()) {
		if (requested && requested != previous) {
			changed = CGLSetCurrentContext(requested) == kCGLNoError;
			valid = changed;
		}
		else {
			valid = previous != nullptr;
		}
	}

	~ScopedCglContext() {
		if (changed) {
			CGLSetCurrentContext(previous);
		}
	}

	bool valid = false;

private:
	CGLContextObj previous = nullptr;
	bool changed = false;
};

CGLContextObj createInputContext() {
	const CGLPixelFormatAttribute attributes[] = {
		kCGLPFAAccelerated,
		kCGLPFAOpenGLProfile, static_cast<CGLPixelFormatAttribute>(kCGLOGLPVersion_Legacy),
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
	return error == kCGLNoError ? context : nullptr;
}

// The destination supplied to glReadPixels is CPU memory with tightly packed rows.
class PixelPackGuard {
public:
	PixelPackGuard() {
		glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &buffer);
		glGetIntegerv(GL_PACK_ALIGNMENT, &alignment);
		glGetIntegerv(GL_PACK_ROW_LENGTH, &rowLength);
		glGetIntegerv(GL_PACK_SKIP_ROWS, &skipRows);
		glGetIntegerv(GL_PACK_SKIP_PIXELS, &skipPixels);
		glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
		glPixelStorei(GL_PACK_ALIGNMENT, 1);
		glPixelStorei(GL_PACK_ROW_LENGTH, 0);
		glPixelStorei(GL_PACK_SKIP_ROWS, 0);
		glPixelStorei(GL_PACK_SKIP_PIXELS, 0);
	}

	~PixelPackGuard() {
		glBindBuffer(GL_PIXEL_PACK_BUFFER, static_cast<GLuint>(buffer));
		glPixelStorei(GL_PACK_ALIGNMENT, alignment);
		glPixelStorei(GL_PACK_ROW_LENGTH, rowLength);
		glPixelStorei(GL_PACK_SKIP_ROWS, skipRows);
		glPixelStorei(GL_PACK_SKIP_PIXELS, skipPixels);
	}

private:
	GLint buffer = 0;
	GLint alignment = 4;
	GLint rowLength = 0;
	GLint skipRows = 0;
	GLint skipPixels = 0;
};
}

class MacSyphonInputBridge final : public SyphonInputBridge {
public:
	explicit MacSyphonInputBridge(bool allowOffscreen) : allowOffscreen(allowOffscreen) {}

	~MacSyphonInputBridge() override {
		disconnect();
	}

	bool isAvailable() const override {
		return true;
	}

	std::vector<SyphonServerInfo> servers() const override {
		std::vector<SyphonServerInfo> descriptions;
		@autoreleasepool {
			for (NSDictionary* server in [[RLSyphonServerDirectory sharedDirectory] servers]) {
				const std::string uuid = stdStringFromNSString(server[RLSyphonServerDescriptionUUIDKey]);
				if (!uuid.empty()) {
					descriptions.push_back({displayNameForServer(server), uuid});
				}
			}
		}
		return descriptions;
	}

	bool connect(const std::string& serverName) override {
		std::string uuid;
		for (const auto& server : servers()) {
			if (server.name == serverName) {
				if (!uuid.empty()) {
					disconnect();
					lastErrorText = "Multiple Syphon servers share the name: " + serverName;
					return false;
				}
				uuid = server.uuid;
			}
		}
		return connectServer(uuid);
	}

	bool connectServer(const std::string& uuid) override {
		disconnect();
		@autoreleasepool {
			for (NSDictionary* server in [[RLSyphonServerDirectory sharedDirectory] servers]) {
				if (uuid.empty() || stdStringFromNSString(server[RLSyphonServerDescriptionUUIDKey]) != uuid) {
					continue;
				}
				return connectWithDescription(server);
			}
		}
		lastErrorText = "Syphon server is not running";
		return false;
	}

	bool connectServerDescription(const std::vector<unsigned char>& plistData) override {
		disconnect();
		if (plistData.empty()) {
			lastErrorText = "Empty Syphon server description";
			return false;
		}
		@autoreleasepool {
			@try {
				NSData* data = [NSData dataWithBytesNoCopy:const_cast<unsigned char*>(plistData.data())
													length:plistData.size()
											  freeWhenDone:NO];
				NSError* error = nil;
				id object = [NSPropertyListSerialization propertyListWithData:data
																	  options:NSPropertyListImmutable
																	   format:nullptr
																		error:&error];
				if (![object isKindOfClass:NSDictionary.class]) {
					lastErrorText = "Invalid Syphon server description";
					return false;
				}
				return connectWithDescription(static_cast<NSDictionary*>(object));
			}
			@catch (NSException*) {
				disconnect();
				lastErrorText = "Invalid Syphon server description";
				return false;
			}
		}
	}

	bool connectWithDescription(NSDictionary* server) {
		CGLContextObj context = CGLGetCurrentContext();
		if (!context && allowOffscreen) {
			offscreenContext = createInputContext();
			context = offscreenContext;
		}
		{
			ScopedCglContext current(context);
			if (current.valid) {
				GlStateGuard glState;
				clientContext = CGLRetainContext(context);
				client = [[RLSyphonOpenGLClient alloc] initWithServerDescription:server context:context options:nil newFrameHandler:nil];
			}
		}
		if (isConnected()) {
			lastErrorText.clear();
			return true;
		}
		disconnect();
		lastErrorText = context ? "Could not connect to Syphon input server" : "No OpenGL context for Syphon input";
		return false;
	}

	void disconnect() override {
		@autoreleasepool {
			if (clientContext) {
				{
					ScopedCglContext current(clientContext);
					[currentImage release];
					currentImage = nil;
					[client stop];
					[client release];
					client = nil;
				}
				CGLReleaseContext(clientContext);
				clientContext = nullptr;
			}
			if (offscreenContext) {
				CGLDestroyContext(offscreenContext);
				offscreenContext = nullptr;
			}
		}
	}

	bool isConnected() const override {
		return client && client.isValid;
	}

	bool hasNewFrame() const override {
		return client && client.hasNewFrame;
	}

	bool copyLatestTexture(SyphonTextureInfo& texture) override {
		// Texture consumers must be in the context that owns the returned texture.
		if (!clientContext || clientContext != CGLGetCurrentContext()) {
			lastErrorText = "Syphon input texture requires its owning OpenGL context";
			return false;
		}
		if (!isConnected()) {
			lastErrorText = "Syphon input server disconnected";
			return false;
		}
		@autoreleasepool {
			GlStateGuard glState;
			RLSyphonOpenGLImage* image = [client newFrameImage];
			if (!image) {
				lastErrorText = "Syphon input has no frame yet";
				return false;
			}
			[currentImage release];
			currentImage = image;
			texture.textureName = currentImage.textureName;
			texture.textureTarget = GL_TEXTURE_RECTANGLE_EXT;
			texture.width = static_cast<int>(currentImage.textureSize.width);
			texture.height = static_cast<int>(currentImage.textureSize.height);
			texture.flipped = false;
		}
		if (!texture.textureName || texture.width <= 0 || texture.height <= 0) {
			lastErrorText = "Invalid Syphon input texture";
			return false;
		}
		lastErrorText.clear();
		return true;
	}

	bool copyLatestRgbaFrame(std::vector<unsigned char>& rgba, SyphonFrameInfo& info) override {
		ScopedCglContext current(clientContext);
		SyphonTextureInfo texture;
		if (!current.valid || !copyLatestTexture(texture)) {
			return false;
		}

		const size_t rowBytes = static_cast<size_t>(texture.width) * 4u;
		if (static_cast<size_t>(texture.height) > glRows.max_size() / rowBytes) {
			lastErrorText = "Syphon input frame is too large to address";
			return false;
		}
		const size_t byteCount = rowBytes * static_cast<size_t>(texture.height);
		glRows.resize(byteCount);
		{
			GlStateGuard glState;
			PixelPackGuard pixelPack;
			GLuint readFramebuffer = 0;
			// Start with a clear error state so a prior widget's error is not
			// reported as a failed Syphon transfer.
			while (glGetError() != GL_NO_ERROR) {}
			glGenFramebuffersEXT(1, &readFramebuffer);
			glBindFramebufferEXT(GL_READ_FRAMEBUFFER_EXT, readFramebuffer);
			glFramebufferTexture2DEXT(GL_READ_FRAMEBUFFER_EXT, GL_COLOR_ATTACHMENT0_EXT, static_cast<GLenum>(texture.textureTarget),
									  static_cast<GLuint>(texture.textureName), 0);
			const bool complete = readFramebuffer &&
				glCheckFramebufferStatusEXT(GL_READ_FRAMEBUFFER_EXT) == GL_FRAMEBUFFER_COMPLETE_EXT;
			if (complete) {
				glReadBuffer(GL_COLOR_ATTACHMENT0_EXT);
				glReadPixels(0, 0, texture.width, texture.height, GL_RGBA, GL_UNSIGNED_BYTE, glRows.data());
			}
			glDeleteFramebuffersEXT(1, &readFramebuffer);
			const GLenum error = glGetError();
			if (!complete || error != GL_NO_ERROR) {
				lastErrorText = complete ? "Could not read Syphon input pixels" : "Incomplete Syphon input framebuffer";
				return false;
			}
		}

		// GL rows run bottom-up. VRU frames are top-down.
		rgba.resize(byteCount);
		for (int row = 0; row < texture.height; ++row) {
			std::memcpy(rgba.data() + static_cast<size_t>(row) * rowBytes,
						glRows.data() + static_cast<size_t>(texture.height - 1 - row) * rowBytes,
						rowBytes);
		}
		info.width = texture.width;
		info.height = texture.height;
		info.timestampSeconds = texture.timestampSeconds;
		return true;
	}

	std::string lastError() const override {
		return lastErrorText;
	}

private:
	bool allowOffscreen = false;
	RLSyphonOpenGLClient* client = nil;
	RLSyphonOpenGLImage* currentImage = nil;
	CGLContextObj clientContext = nullptr;
	CGLContextObj offscreenContext = nullptr;
	std::vector<unsigned char> glRows;
	std::string lastErrorText;
};

std::unique_ptr<SyphonOutputBridge> createSyphonOutputBridge() {
	return std::make_unique<MacSyphonOutputBridge>();
}

std::unique_ptr<SyphonInputBridge> createSyphonInputBridge(bool allowOffscreen) {
	return std::make_unique<MacSyphonInputBridge>(allowOffscreen);
}

#endif
