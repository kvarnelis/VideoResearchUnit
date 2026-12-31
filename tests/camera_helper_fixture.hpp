#pragma once

#include "camera_client.hpp"

#include <memory>
#include <string>

namespace camera::test {

class Host {
public:
	explicit Host(const char* app, const char* rootOverride = nullptr, bool launchHelpers = true);
	~Host();
	std::unique_ptr<Client> client();
	std::string root() const;
	std::string catalogPath() const;
	std::string capturePath(const std::string& id = "vru-test-camera") const;
	size_t captureCount() const;
	void setIdleSeconds(double seconds);
	void resetPollTimers();
	void duplicateLaunch() const;
	bool duplicateReached() const;
	void launchWithExtraArg(const std::string& directory, const std::string& id,
							const std::string& extraArg) const;

private:
	struct State;
	std::unique_ptr<State> state;
};

std::unique_ptr<Client> createHostGatedClient(const std::string& bundleId, const std::string& appPath);
void pump(double seconds);
double now();
int workerPid(const std::string& directory);
int parentPid(const std::string& directory);
int responsiblePid(const std::string& directory);
double reportedRate(const std::string& directory);
double reportedHeartbeat(const std::string& directory);
bool isServerInPublicDirectory(const std::string& substring);
bool pidMatchesHelper(int pid, const std::string& appBundlePath);
void requestQuit(const std::string& directory);
void writeLease(const std::string& directory, double idleSeconds, Format format = {});

} // namespace camera::test
