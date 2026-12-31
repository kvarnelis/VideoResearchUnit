#include "camera_client.hpp"

#ifndef VRU_CAMERA_NATIVE
std::unique_ptr<camera::Client> camera::createClient() {
	return {};
}
#endif
