#pragma once

#include "video_external_frame.hpp"

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

namespace camera {

enum class Permission { Unknown, NotAsked, Granted, Denied, Restricted };
enum class Status { Waiting, Live, NoCamera, NoPermission, NoPicture, NoFreeSlot, HelperFailed };

inline const char* statusText(Status status) {
	switch (status) {
	case Status::Waiting: return "WAITING";
	case Status::Live: return "LIVE";
	case Status::NoCamera: return "NO CAMERA";
	case Status::NoPermission: return "NO PERMISSION";
	case Status::NoPicture: return "NO PICTURE";
	case Status::NoFreeSlot: return "NO FREE SLOT";
	case Status::HelperFailed: return "HELPER FAILED";
	}
	return "WAITING";
}

inline constexpr const char* permissionHelp =
	"Open System Settings, Privacy & Security, Camera, and allow VRU Camera.";

inline constexpr const char* noPictureHelp =
	"The camera is connected but is not sending a picture this module can use.";

struct Format {
	int width = 1280;
	int height = 720;
	int rate = 30;
};

inline constexpr Format sizes[] = {{640, 480, 30}, {1280, 720, 30}, {1920, 1080, 30}};
// Appended so saved values keep their meaning (30, 60, 25, 50).
inline constexpr int rates[] = {30, 60, 25, 50};

inline bool isSupportedRate(int rate) {
	return std::find(std::begin(rates), std::end(rates), rate) != std::end(rates);
}

struct Device {
	std::string id;
	std::string name;
	bool suspended = false;
	bool supports60 = false;
	bool supports25 = false;
	bool supports50 = false;
};

struct Catalog {
	std::vector<Device> devices;
	std::string defaultId;
	Permission permission = Permission::Unknown;
	bool ready = false;
	bool failed = false;
	std::string failureReason;
};

struct Sample {
	const ExternalVideoFrame* frame = nullptr;
	Status status = Status::Waiting;
	std::string failureReason;
	int actualWidth = 0;
	int actualHeight = 0;
	double actualRate = 0.0;
};

class Client {
public:
	virtual ~Client() = default;
	virtual const Catalog& catalog() = 0;
	virtual Sample sample(const std::string& deviceId, Format request) = 0;
	virtual void releaseCapture() = 0;
	virtual void retry() {}
};

// Only the native plugin has a production client. Headless hosts link the stub.
std::unique_ptr<Client> createClient();

} // namespace camera
