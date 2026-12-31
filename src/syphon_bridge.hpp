#pragma once

#include "gl_video_texture.hpp"

#include <memory>
#include <string>
#include <vector>

using SyphonTextureInfo = OpenGlTextureInfo;

struct SyphonFrameInfo {
	int width = 0;
	int height = 0;
	double timestampSeconds = 0.0;
};

struct SyphonServerInfo {
	std::string name;
	std::string uuid;
};

class SyphonOutputBridge {
public:
	virtual ~SyphonOutputBridge() = default;
	virtual bool isAvailable() const = 0;
	virtual void setServerName(const std::string& name) = 0;
	virtual void stop() = 0;
	virtual bool publishTexture(const SyphonTextureInfo& texture) = 0;
	virtual bool publishRgbaFrame(const unsigned char* rgba, int width, int height) = 0;
	virtual std::string lastError() const = 0;
};

class SyphonInputBridge {
public:
	virtual ~SyphonInputBridge() = default;
	virtual bool isAvailable() const = 0;
	virtual std::vector<SyphonServerInfo> servers() const = 0;
	std::vector<std::string> serverNames() const {
		std::vector<std::string> names;
		for (const auto& server : servers()) {
			names.push_back(server.name);
		}
		return names;
	}
	// Name-only callers require a unique match; a menu choice connects by UUID.
	virtual bool connect(const std::string& serverName) = 0;
	virtual bool connectServer(const std::string& uuid) = 0;
	// Connects directly from a property-list-encoded Syphon server description (for private servers).
	virtual bool connectServerDescription(const std::vector<unsigned char>& plistData) {
		(void)plistData;
		return false;
	}
	virtual void disconnect() = 0;
	virtual bool isConnected() const = 0;
	virtual bool hasNewFrame() const = 0;
	virtual bool copyLatestTexture(SyphonTextureInfo& texture) = 0;
	virtual bool copyLatestRgbaFrame(std::vector<unsigned char>& rgba, SyphonFrameInfo& info) = 0;
	virtual std::string lastError() const = 0;
};

class NullSyphonOutputBridge final : public SyphonOutputBridge {
public:
	void stop() override {}

	bool isAvailable() const override {
		return false;
	}

	void setServerName(const std::string&) override {
	}

	bool publishTexture(const SyphonTextureInfo&) override {
		return false;
	}

	bool publishRgbaFrame(const unsigned char*, int, int) override {
		return false;
	}

	std::string lastError() const override {
		return "Syphon bridge is not linked in this build";
	}
};

class NullSyphonInputBridge final : public SyphonInputBridge {
public:
	bool isAvailable() const override {
		return false;
	}

	std::vector<SyphonServerInfo> servers() const override {
		return {};
	}

	bool connect(const std::string&) override {
		return false;
	}

	bool connectServer(const std::string&) override { return false; }
	void disconnect() override {}
	bool isConnected() const override { return false; }
	bool hasNewFrame() const override { return false; }

	bool copyLatestTexture(SyphonTextureInfo&) override {
		return false;
	}

	bool copyLatestRgbaFrame(std::vector<unsigned char>&, SyphonFrameInfo&) override {
		return false;
	}

	std::string lastError() const override {
		return "Syphon bridge is not linked in this build";
	}
};

std::unique_ptr<SyphonOutputBridge> createSyphonOutputBridge();
std::unique_ptr<SyphonInputBridge> createSyphonInputBridge(bool allowOffscreen = false);
