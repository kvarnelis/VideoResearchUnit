#include "camera_client.hpp"
#include "camera_wire_mac.hpp"
#include "syphon_bridge.hpp"

#import <AppKit/AppKit.h>
#import <RLSyphon/RLSyphon.h>

#include <algorithm>
#include <cmath>
#include <dlfcn.h>
#include <fcntl.h>
#include <filesystem>
#include <map>
#include <mutex>
#include <signal.h>
#include <sys/file.h>
#include <unistd.h>

namespace camera {
namespace {

Permission permissionFrom(const std::string& name) {
	if (name == "not-asked") return Permission::NotAsked;
	if (name == "granted") return Permission::Granted;
	if (name == "denied") return Permission::Denied;
	if (name == "restricted") return Permission::Restricted;
	return Permission::Unknown;
}

bool parseCatalogReport(NSDictionary* report, Catalog& out, double& heartbeatOut, pid_t& pidOut) {
	@try {
		if (![report isKindOfClass:NSDictionary.class]) return false;
		Catalog parsed {};
		std::string permissionStr;
		int pid = 0;
		int ppid = 0;
		double heartbeat = 0.0;
		if (!wire::readString(report, @"default", parsed.defaultId, true)) return false;
		if (!wire::readString(report, @"permission", permissionStr, true)) return false;
		if (!wire::readInt(report, @"pid", pid, true) || pid <= 1) return false;
		if (!wire::readInt(report, @"ppid", ppid, false)) return false;
		if (!wire::readDouble(report, @"heartbeat", heartbeat, false)) return false;

		id rawDevices = report[@"devices"];
		if (![rawDevices isKindOfClass:NSArray.class]) return false;
		NSArray* devices = static_cast<NSArray*>(rawDevices);
		if (devices.count > wire::maxDeviceCount) return false;

		parsed.devices.reserve(devices.count);
		for (id item in devices) {
			if (![item isKindOfClass:NSDictionary.class]) return false;
			NSDictionary* entry = static_cast<NSDictionary*>(item);
			Device d {};
			if (!wire::readString(entry, @"id", d.id, true) || d.id.empty()) return false;
			if (!wire::readString(entry, @"name", d.name, true)) return false;
			if (!wire::readBool(entry, @"suspended", d.suspended, true)) return false;
			if (!wire::readBool(entry, @"60fps", d.supports60, true)) return false;
			if (!wire::readBool(entry, @"25fps", d.supports25, false)) return false;
			if (!wire::readBool(entry, @"50fps", d.supports50, false)) return false;
			parsed.devices.push_back(std::move(d));
		}

		parsed.permission = permissionFrom(permissionStr);
		parsed.ready = true;
		out = std::move(parsed);
		heartbeatOut = heartbeat;
		pidOut = static_cast<pid_t>(pid);
		return true;
	}
	@catch (NSException*) {
		return false;
	}
}

struct CaptureReport {
	std::string state;
	Permission permission = Permission::Unknown;
	std::string server;
	std::vector<unsigned char> serverDescriptionBytes;
	pid_t pid = 0;
	double heartbeat = 0.0;
	int width = 0;
	int height = 0;
	double rate = 0.0;
	double pixelAspect = 1.0;
};

bool parseCaptureReport(NSDictionary* report, const std::string& directory, const std::string& deviceId,
						CaptureReport& out) {
	@try {
		if (![report isKindOfClass:NSDictionary.class]) return false;
		CaptureReport parsed {};
		std::string permissionStr;
		int pid = 0;
		int ppid = 0;
		int convFailures = 0;
		int respPid = 0;
		if (!wire::readString(report, @"state", parsed.state, true)) return false;
		if (!wire::readString(report, @"permission", permissionStr, true)) return false;
		if (!wire::readString(report, @"server", parsed.server, true)) return false;
		if (!wire::readInt(report, @"pid", pid, true) || pid <= 1) return false;
		if (!wire::readInt(report, @"ppid", ppid, false)) return false;
		if (!wire::readDouble(report, @"heartbeat", parsed.heartbeat, false)) return false;
		if (!wire::readInt(report, @"width", parsed.width, false) || parsed.width < 0) return false;
		if (!wire::readInt(report, @"height", parsed.height, false) || parsed.height < 0) return false;
		if (!wire::readDouble(report, @"rate", parsed.rate, false) || parsed.rate < 0.0) return false;
		double par = 1.0;
		if (!wire::readDouble(report, @"pixelAspect", par, false)) return false;
		if (par > 0.1 && par < 10.0) parsed.pixelAspect = par;
		if (!wire::readInt(report, @"conversionFailures", convFailures, false)) return false;
		if (!wire::readInt(report, @"responsiblePid", respPid, false)) return false;

		id rawDesc = report[@"serverDescription"];
		if (rawDesc) {
			if (![rawDesc isKindOfClass:NSDictionary.class]) return false;
			NSDictionary* desc = static_cast<NSDictionary*>(rawDesc);
			size_t budget = 256u;
			if (!wire::validatePlistTree(desc, 0, budget)) return false;
			std::string descUuid;
			std::string descName;
			if (!wire::readString(desc, RLSyphonServerDescriptionUUIDKey, descUuid, true) || descUuid.empty())
				return false;
			if (!wire::readString(desc, RLSyphonServerDescriptionNameKey, descName, true) || descName.empty())
				return false;
			const std::string expectedServer = wire::serverName(directory, deviceId) + " " + std::to_string(pid);
			if (parsed.server != expectedServer || descName != expectedServer) return false;
			if (!wire::encodePlist(desc, parsed.serverDescriptionBytes)) return false;
		}

		parsed.permission = permissionFrom(permissionStr);
		parsed.pid = static_cast<pid_t>(pid);
		out = std::move(parsed);
		return true;
	}
	@catch (NSException*) {
		return false;
	}
}

class Lease {
public:
	static constexpr int kMaxFailures = 3;
	static constexpr double kShortLivedSeconds = 5.0;
	static constexpr double kLaunchTimeoutSeconds = 10.0;
	static constexpr double kStartupGraceSeconds = 3.0;
	static constexpr double kHungQuitGraceSeconds = 1.5;

	struct AsyncState {
		std::mutex mutex;
		bool launching = false;
		bool completed = false;
		bool failed = false;
		std::string error;
		pid_t launchedPid = 0;
		double completedAt = 0.;
	};

	explicit Lease(std::string dir, double idle = wire::idleSeconds, bool allowLaunch = true)
		: directory(std::move(dir)), leaseDuration(idle), launchEnabled(allowLaunch),
		  async(std::make_shared<AsyncState>()) {
		@autoreleasepool {
			[NSFileManager.defaultManager createDirectoryAtPath:wire::ns(directory)
				withIntermediateDirectories:NO attributes:@{NSFilePosixPermissions: @0700} error:nil];
		}
	}

	void setIdleSeconds(double seconds) { leaseDuration = seconds; }
	bool isExhausted() const { return exhausted; }
	const std::string& errorReason() const { return reason; }

	void resetRetry() {
		failures = 0;
		exhausted = false;
		reason.clear();
		launchAt = 0.;
		activeLaunchAt = 0.;
		hungQuitAt = 0.;
		hungPid = 0;
		heartbeatAt = 0.;
		lastPid = 0;
		std::lock_guard<std::mutex> lock(async->mutex);
		async->failed = false;
		async->error.clear();
	}

	void requestQuit() {
		@autoreleasepool {
			[NSFileManager.defaultManager createFileAtPath:wire::path(wire::ns(directory), @"quit")
				contents:nil attributes:nil];
		}
		// Intentional quit must not be counted as a short-lived crash.
		activeLaunchAt = 0.;
		hungQuitAt = 0.;
		hungPid = 0;
		heartbeatAt = 0.;
	}

	void noteHealthy(double now, pid_t pid) {
		if (pid > 1) lastPid = pid;
		hungQuitAt = 0.;
		hungPid = 0;
		if (activeLaunchAt > 0. && now - activeLaunchAt >= kShortLivedSeconds) {
			failures = 0;
		}
	}

	void update(const std::string& app, const std::string& mode, const std::string& id,
				Format request, double now, bool reportValid, double reportHeartbeat, pid_t reportPid) {
		if (reportValid && reportPid > 1) lastPid = reportPid;
		if (exhausted) return;

		bool currentlyLaunching = false;
		bool launchCompleted = false;
		bool launchFailed = false;
		std::string launchError;
		pid_t launchedPid = 0;
		double completedAt = 0.;
		{
			std::lock_guard<std::mutex> lock(async->mutex);
			currentlyLaunching = async->launching;
			launchCompleted = async->completed;
			launchFailed = async->failed;
			launchError = async->error;
			launchedPid = async->launchedPid;
			completedAt = async->completedAt;
			if (launchFailed) {
				async->failed = false;
				async->error.clear();
			}
		}

		if (launchFailed) {
			recordFailure(launchError.empty() ? "Could not start VRU Camera helper." : launchError, now);
			return;
		}

		if (currentlyLaunching) {
			if (now - launchStartedAt >= kLaunchTimeoutSeconds) {
				{
					std::lock_guard<std::mutex> lock(async->mutex);
					async->launching = false;
				}
				recordFailure("VRU Camera helper did not start in time.", now);
			}
			return;
		}

		const auto dir = wire::ns(directory);
		if (now >= heartbeatAt) {
			heartbeatAt = now + wire::leaseInterval;
			// An atomically replaced file carries both the request and the live interest.
			if (!wire::write(dir, @"lease.plist",
					@{@"until": @(now + leaseDuration), @"width": @(request.width),
					  @"height": @(request.height), @"rate": @(request.rate)}))
				return;
		}

		if (!launchEnabled) return;

		const int fd = wire::openLock(wire::path(dir, @"worker.lock"));
		if (fd < 0) return;
		const bool lockFree = flock(fd, LOCK_EX | LOCK_NB) == 0;
		close(fd);

		if (!lockFree) {
			// Worker is holding the lock. Check whether its progress timestamp went stale.
			const bool staleReport = reportValid && reportHeartbeat > 0. &&
				now - reportHeartbeat >= wire::hungWorkerSeconds;
			const bool missingStartupReport = !reportValid && activeLaunchAt > 0. &&
				now - activeLaunchAt >= wire::hungWorkerSeconds;
			if (staleReport || missingStartupReport) {
				if (hungQuitAt == 0.) {
					hungQuitAt = now;
					hungPid = reportPid > 1 ? reportPid : (lastPid > 1 ? lastPid : launchedPid);
					[NSFileManager.defaultManager createFileAtPath:wire::path(dir, @"quit")
						contents:nil attributes:nil];
				}
				else if (now - hungQuitAt >= kHungQuitGraceSeconds) {
					if (wire::pidMatchesHelper(hungPid, app)) {
						kill(hungPid, SIGKILL);
					}
					hungQuitAt = 0.;
					hungPid = 0;
					recordFailure("VRU Camera helper stopped responding.", now);
				}
			}
			else {
				hungQuitAt = 0.;
				hungPid = 0;
			}
			return;
		}

		// Lock is free: no worker currently holds it.
		if (activeLaunchAt > 0.) {
			// Give a newly launched process that is still alive a brief window to acquire worker.lock.
			const bool launchedStillAlive = launchCompleted && launchedPid > 1 && kill(launchedPid, 0) == 0;
			if (launchedStillAlive && now - completedAt < kStartupGraceSeconds) {
				return;
			}
			const double lived = now - activeLaunchAt;
			if (lived < kShortLivedSeconds) {
				recordFailure("VRU Camera helper exited unexpectedly.", now);
				if (exhausted) return;
			}
			else {
				failures = 0;
				activeLaunchAt = 0.;
			}
		}

		if (now < launchAt) return;

		// Remove any stale quit marker and stale status before launching a fresh helper.
		[NSFileManager.defaultManager removeItemAtPath:wire::path(dir, @"quit") error:nil];
		[NSFileManager.defaultManager removeItemAtPath:wire::path(dir, @"status.plist") error:nil];

		{
			std::lock_guard<std::mutex> lock(async->mutex);
			async->launching = true;
			async->completed = false;
			async->failed = false;
			async->error.clear();
			async->launchedPid = 0;
			async->completedAt = 0.;
		}
		launchStartedAt = now;
		activeLaunchAt = now;
		launchAt = now + 0.5;
		hungQuitAt = 0.;
		hungPid = 0;
		launch(app, mode, directory, id, async);
	}

	static void launch(const std::string& app, const std::string& mode,
					   const std::string& directory, const std::string& id,
					   const std::shared_ptr<AsyncState>& state = nullptr,
					   const std::vector<std::string>& extraArgs = {}) {
		@try {
			auto* config = [NSWorkspaceOpenConfiguration configuration];
			config.activates = NO;
			config.addsToRecentItems = NO;
			config.createsNewApplicationInstance = YES;
			config.allowsRunningApplicationSubstitution = NO;
			config.promptsUserIfNeeded = NO;
			NSMutableArray<NSString*>* args = [NSMutableArray arrayWithObjects:
				wire::ns(mode), @"--parent", [NSString stringWithFormat:@"%d", getpid()],
				@"--directory", wire::ns(directory), @"--device", wire::ns(id), nil];
			for (const auto& extra : extraArgs) [args addObject:wire::ns(extra)];
			config.arguments = args;

			std::weak_ptr<AsyncState> weakState = state;
			[NSWorkspace.sharedWorkspace openApplicationAtURL:[NSURL fileURLWithPath:wire::ns(app) isDirectory:YES]
				configuration:config completionHandler:^(NSRunningApplication* running, NSError* error) {
					auto locked = weakState.lock();
					if (!locked) return;
					std::lock_guard<std::mutex> guard(locked->mutex);
					locked->launching = false;
					locked->completed = true;
					locked->completedAt = wire::now();
					if (error) {
						locked->failed = true;
						locked->error = wire::str(error.localizedDescription);
						locked->launchedPid = 0;
					}
					else {
						locked->failed = false;
						locked->launchedPid = running ? running.processIdentifier : 0;
					}
				}];
		}
		@catch (NSException* e) {
			if (state) {
				std::lock_guard<std::mutex> guard(state->mutex);
				state->launching = false;
				state->completed = true;
				state->failed = true;
				state->error = wire::str(e.reason);
			}
		}
	}

	std::string directory;
	double leaseDuration = wire::idleSeconds;
	bool launchEnabled = true;

private:
	void recordFailure(const std::string& message, double now) {
		++failures;
		reason = message;
		activeLaunchAt = 0.;
		if (failures >= kMaxFailures) {
			exhausted = true;
		}
		else {
			launchAt = now + 0.4;
		}
	}

	std::shared_ptr<AsyncState> async;
	double heartbeatAt = 0.;
	double launchAt = 0.;
	double launchStartedAt = 0.;
	double activeLaunchAt = 0.;
	double hungQuitAt = 0.;
	pid_t hungPid = 0;
	pid_t lastPid = 0;
	int failures = 0;
	bool exhausted = false;
	std::string reason;
};

struct Session {
	explicit Session(const std::string& path, double idle, bool allowLaunch)
		: lease(path, idle, allowLaunch) {}

	Lease lease;
	uint64_t nextOrder = 0;
	std::string server;
	std::vector<unsigned char> serverDescriptionBytes;
	std::map<uint64_t, Format> requests;
	std::unique_ptr<SyphonInputBridge> bridge;
	ExternalVideoFrame frame;
	double pollAt = 0.;
	double connectAt = 0.;
	double connectedAt = 0.;
	double receivedAt = 0.;
	bool lastReportValid = false;
	double lastReportHeartbeat = 0.;
	pid_t lastReportPid = 0;
	int actualWidth = 0;
	int actualHeight = 0;
	double actualRate = 0.0;
	float pixelAspect = 1.f;
	Status state = Status::Waiting;

	void disconnect() {
		bridge.reset();
		receivedAt = 0.;
	}

	void stopAndQuit() {
		disconnect();
		server.clear();
		serverDescriptionBytes.clear();
		actualWidth = 0;
		actualHeight = 0;
		actualRate = 0.0;
		pixelAspect = 1.f;
		state = Status::Waiting;
		pollAt = 0.;
		lease.requestQuit();
	}

	Sample update(const std::string& app, const std::string& mode, const std::string& id) {
		const auto now = wire::now();
		if (now >= pollAt) {
			pollAt = now + wire::leaseInterval;
			NSDictionary* raw = wire::read(wire::ns(lease.directory), @"status.plist");
			CaptureReport report {};
			lastReportValid = parseCaptureReport(raw, lease.directory, id, report);
			if (lastReportValid) {
				lastReportHeartbeat = report.heartbeat;
				lastReportPid = report.pid;
				lease.noteHealthy(now, report.pid);
				actualWidth = report.width;
				actualHeight = report.height;
				actualRate = report.rate;
				pixelAspect = static_cast<float>(report.pixelAspect);
				if (server != report.server || serverDescriptionBytes != report.serverDescriptionBytes) {
					disconnect();
					server = std::move(report.server);
					serverDescriptionBytes = std::move(report.serverDescriptionBytes);
					connectAt = 0.;
				}
				if (report.permission == Permission::Denied || report.permission == Permission::Restricted) {
					state = Status::NoPermission;
					disconnect();
				}
				else if (report.state == "missing") {
					state = Status::NoCamera;
					disconnect();
				}
				else if (report.state == "no-picture") {
					state = Status::NoPicture;
					disconnect();
				}
				else {
					state = Status::Waiting;
				}
			}
			else {
				lastReportHeartbeat = 0.;
				lastReportPid = 0;
				if (state == Status::NoPermission || state == Status::NoCamera || state == Status::NoPicture) {
					state = Status::Waiting;
				}
			}
		}

		if (requests.empty()) return {};
		lease.update(app, mode, id, requests.begin()->second, now,
			lastReportValid, lastReportHeartbeat, lastReportPid);

		if (lease.isExhausted()) {
			disconnect();
			return {nullptr, Status::HelperFailed, lease.errorReason()};
		}
		if (state == Status::NoPermission || state == Status::NoCamera || state == Status::NoPicture) {
			return {nullptr, state};
		}
		if (server.empty() || serverDescriptionBytes.empty()) {
			return {nullptr, Status::Waiting};
		}

		if (!bridge) bridge = createSyphonInputBridge(true);
		if (!bridge->isConnected() && now >= connectAt) {
			connectAt = now + 0.25;
			receivedAt = 0.;
			if (bridge->connectServerDescription(serverDescriptionBytes)) {
				connectedAt = now;
			}
		}
		if (bridge->hasNewFrame()) {
			SyphonFrameInfo info;
			if (bridge->copyLatestRgbaFrame(frame.rgba, info)) {
				frame.width = info.width;
				frame.height = info.height;
				frame.timestampSeconds = now;
				frame.pixelAspect = pixelAspect;
				receivedAt = now;
			}
			else {
				disconnect();
			}
		}
		if (receivedAt && now - receivedAt < 2.) {
			return {&frame, Status::Live, {}, actualWidth > 0 ? actualWidth : frame.width,
				actualHeight > 0 ? actualHeight : frame.height, actualRate};
		}
		if (bridge && bridge->isConnected() && now - std::max(connectedAt, receivedAt) >= 2.) {
			disconnect();
			connectAt = now + 0.25;
		}
		return {nullptr, Status::Waiting};
	}
};

struct Hub {
	Hub(std::string appPath, bool test, std::string rootOverride = {}, bool allowLaunch = true)
		: app(std::move(appPath)), testPattern(test), launchEnabled(allowLaunch),
		  ownsRoot(rootOverride.empty()),
		  root(rootOverride.empty() ? makeDirectory() : std::move(rootOverride)) {
		if (!root.empty()) {
			catalogLease = std::make_unique<Lease>(root + "/catalog", idleDuration, launchEnabled);
		}
	}

	~Hub() {
		if (catalogLease && launchEnabled) catalogLease->requestQuit();
		if (ownsRoot && !root.empty()) {
			std::error_code error;
			std::filesystem::remove_all(root, error);
		}
	}

	static std::string makeDirectory() {
		@autoreleasepool {
			std::string path = wire::str(NSTemporaryDirectory()) + "vru-camera.XXXXXX";
			if (char* dir = mkdtemp(path.data())) return dir;
			return {};
		}
	}

	void setIdleSeconds(double seconds) {
		idleDuration = seconds;
		if (catalogLease) catalogLease->setIdleSeconds(seconds);
		for (auto& [_, slot] : sessions) {
			if (auto s = slot.session.lock()) s->lease.setIdleSeconds(seconds);
		}
	}

	void resetRetries(const std::string& selectedId) {
		if (catalogLease) catalogLease->resetRetry();
		catalog.failed = false;
		catalog.failureReason.clear();
		catalogPollAt = 0.;
		if (!selectedId.empty()) {
			auto it = sessions.find(selectedId);
			if (it != sessions.end()) {
				if (auto s = it->second.session.lock()) {
					s->lease.resetRetry();
					s->pollAt = 0.;
				}
			}
		}
		else {
			for (auto& [_, slot] : sessions) {
				if (auto s = slot.session.lock()) {
					s->lease.resetRetry();
					s->pollAt = 0.;
				}
			}
		}
	}

	const Catalog& readCatalog() {
		@autoreleasepool {
			@try {
				if (!catalogLease) return catalog;
				const double now = wire::now();
				if (now >= catalogPollAt) {
					catalogPollAt = now + 0.25;
					NSDictionary* raw = wire::read(wire::ns(catalogLease->directory), @"status.plist");
					Catalog parsed {};
					double hb = 0.;
					pid_t pid = 0;
					catalogReportValid = parseCatalogReport(raw, parsed, hb, pid);
					if (catalogReportValid) {
						catalogReportHeartbeat = hb;
						catalogReportPid = pid;
						catalogLease->noteHealthy(now, pid);
						catalog = std::move(parsed);
					}
					else {
						catalogReportHeartbeat = 0.;
						catalogReportPid = 0;
						// Keep the last good catalogue while the catalogue helper restarts.
					}
				}
				catalogLease->update(app, testPattern ? "--test-pattern" : "--catalog", "", {}, now,
					catalogReportValid, catalogReportHeartbeat, catalogReportPid);
				if (catalogLease->isExhausted()) {
					catalog.failed = true;
					catalog.failureReason = catalogLease->errorReason();
				}
				return catalog;
			}
			@catch (NSException*) {
				return catalog;
			}
		}
	}

	std::shared_ptr<Session> acquire(const std::string& id) {
		auto [entry, added] = sessions.try_emplace(id);
		if (added) entry->second.path = root + "/camera-" + std::to_string(sessions.size());
		auto session = entry->second.session.lock();
		if (!session) {
			session = std::make_shared<Session>(entry->second.path, idleDuration, launchEnabled);
			entry->second.session = session;
		}
		return session;
	}

	struct Slot {
		std::string path;
		std::weak_ptr<Session> session;
	};

	const std::string app;
	const bool testPattern;
	const bool launchEnabled;
	const bool ownsRoot;
	const std::string root;
	double idleDuration = wire::idleSeconds;
	std::unique_ptr<Lease> catalogLease;
	Catalog catalog;
	double catalogPollAt = 0.;
	bool catalogReportValid = false;
	double catalogReportHeartbeat = 0.;
	pid_t catalogReportPid = 0;
	size_t activeClients = 0;
	std::map<std::string, Slot> sessions;
};

class NativeClient final : public Client {
public:
	explicit NativeClient(std::shared_ptr<Hub> shared) : hub(std::move(shared)) {
		++hub->activeClients;
	}

	~NativeClient() override {
		releaseCapture();
		if (hub->activeClients > 0) --hub->activeClients;
		if (hub->activeClients == 0 && hub->catalogLease && hub->launchEnabled) {
			hub->catalogLease->requestQuit();
		}
	}

	const Catalog& catalog() override { return hub->readCatalog(); }

	Sample sample(const std::string& deviceId, Format request) override {
		@autoreleasepool {
			@try {
				if (deviceId.empty() || hub->root.empty()) return {};
				if (deviceId != selected) {
					releaseCapture();
					selected = deviceId;
					capture = hub->acquire(deviceId);
					// Assign format ownership order when joining this device's session.
					joinOrder = ++capture->nextOrder;
				}
				capture->requests[joinOrder] = request;
				return capture->update(hub->app, hub->testPattern ? "--test-pattern" : "--capture", deviceId);
			}
			@catch (NSException*) {
				return {};
			}
		}
	}

	void releaseCapture() override {
		if (capture) {
			capture->requests.erase(joinOrder);
			if (capture->requests.empty() && hub->launchEnabled) {
				capture->stopAndQuit();
			}
		}
		capture.reset();
		selected.clear();
		joinOrder = 0;
	}

	void retry() override {
		hub->resetRetries(selected);
	}

private:
	std::shared_ptr<Hub> hub;
	uint64_t joinOrder = 0;
	std::string selected;
	std::shared_ptr<Session> capture;
};

class MissingHelperClient final : public Client {
public:
	explicit MissingHelperClient(std::string reason) {
		failedCatalog.failed = true;
		failedCatalog.failureReason = std::move(reason);
	}

	const Catalog& catalog() override { return failedCatalog; }

	Sample sample(const std::string&, Format) override {
		return {nullptr, Status::HelperFailed, failedCatalog.failureReason};
	}

	void releaseCapture() override {}

private:
	Catalog failedCatalog;
};

std::unique_ptr<Client> createClientForHost(const std::string& bundleId, const std::string& appPath,
											bool testPattern) {
	if (bundleId.empty()) return {};
	@autoreleasepool {
		BOOL isDir = NO;
		if (appPath.empty() ||
			![NSFileManager.defaultManager fileExistsAtPath:wire::ns(appPath) isDirectory:&isDir] || !isDir) {
			return std::make_unique<MissingHelperClient>(
				"VRU Camera helper application is missing from the plugin folder.");
		}
		if (testPattern) {
			auto hub = std::make_shared<Hub>(appPath, true);
			if (hub->root.empty()) {
				return std::make_unique<MissingHelperClient>("Could not create temporary control folder.");
			}
			return std::make_unique<NativeClient>(hub);
		}
		// All clients are used on Rack's UI thread. Keep paths stable across bypass and re-add.
		static auto hub = std::make_shared<Hub>(appPath, false);
		if (hub->root.empty()) {
			return std::make_unique<MissingHelperClient>("Could not create temporary control folder.");
		}
		return std::make_unique<NativeClient>(hub);
	}
}

} // namespace

std::unique_ptr<Client> createClient() {
#ifdef VRU_CAMERA_TEST
	return {}; // This fixture starts the helper only through its explicit test-pattern hub.
#else
	@autoreleasepool {
		NSString* bundle = NSBundle.mainBundle.bundleIdentifier;
		if (!bundle.length) return {};

		Dl_info info {};
		if (!dladdr(reinterpret_cast<const void*>(&createClient), &info) || !info.dli_fname) {
			return std::make_unique<MissingHelperClient>("Could not locate the plugin folder.");
		}
		NSString* plugin = wire::ns(info.dli_fname).stringByDeletingLastPathComponent;
		NSString* app = wire::path(plugin, @"helpers/VRU Camera.app");
		return createClientForHost(wire::str(bundle), wire::str(app), false);
	}
#endif
}

} // namespace camera

#ifdef VRU_CAMERA_TEST
#include "../tests/camera_helper_fixture.hpp"

namespace camera::test {

struct Host::State {
	State(const char* app, const char* rootOverride, bool launchHelpers)
		: hub(std::make_shared<Hub>(app ? app : "", true, rootOverride ? rootOverride : "", launchHelpers)) {}
	std::shared_ptr<Hub> hub;
};

Host::Host(const char* app, const char* rootOverride, bool launchHelpers)
	: state(std::make_unique<State>(app, rootOverride, launchHelpers)) {}
Host::~Host() = default;

std::unique_ptr<Client> Host::client() { return std::make_unique<NativeClient>(state->hub); }
std::string Host::root() const { return state->hub->root; }
std::string Host::catalogPath() const { return state->hub->catalogLease->directory; }
std::string Host::capturePath(const std::string& id) const {
	auto slot = state->hub->sessions.find(id);
	return slot == state->hub->sessions.end() ? "" : slot->second.path;
}
size_t Host::captureCount() const { return state->hub->sessions.size(); }
void Host::setIdleSeconds(double seconds) { state->hub->setIdleSeconds(seconds); }
void Host::resetPollTimers() {
	state->hub->catalogPollAt = 0.;
	for (auto& [_, slot] : state->hub->sessions) {
		if (auto s = slot.session.lock()) s->pollAt = 0.;
	}
}
void Host::duplicateLaunch() const {
	@autoreleasepool {
		Lease::launch(state->hub->app, "--test-pattern", capturePath(), "vru-test-camera");
	}
}

bool Host::duplicateReached() const {
	@autoreleasepool {
		return [NSFileManager.defaultManager fileExistsAtPath:
			wire::path(wire::ns(capturePath()), @"duplicate")];
	}
}

void Host::launchWithExtraArg(const std::string& directory, const std::string& id,
							  const std::string& extraArg) const {
	@autoreleasepool {
		Lease::launch(state->hub->app, "--test-pattern", directory, id, nullptr, {extraArg});
	}
}

std::unique_ptr<Client> createHostGatedClient(const std::string& bundleId, const std::string& appPath) {
	return createClientForHost(bundleId, appPath, true);
}

void pump(double seconds) {
	@autoreleasepool {
		[NSRunLoop.currentRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:seconds]];
	}
}

double now() { return wire::now(); }

int workerPid(const std::string& directory) {
	@autoreleasepool {
		NSDictionary* d = wire::read(wire::ns(directory), @"status.plist");
		int pid = 0;
		return d && wire::readInt(d, @"pid", pid, true) ? pid : 0;
	}
}

int parentPid(const std::string& directory) {
	@autoreleasepool {
		NSDictionary* d = wire::read(wire::ns(directory), @"status.plist");
		int ppid = 0;
		return d && wire::readInt(d, @"ppid", ppid, true) ? ppid : 0;
	}
}

int responsiblePid(const std::string& directory) {
	@autoreleasepool {
		NSDictionary* d = wire::read(wire::ns(directory), @"status.plist");
		int pid = 0;
		return d && wire::readInt(d, @"responsiblePid", pid, true) ? pid : 0;
	}
}

double reportedRate(const std::string& directory) {
	@autoreleasepool {
		NSDictionary* d = wire::read(wire::ns(directory), @"status.plist");
		double r = 0.;
		return d && wire::readDouble(d, @"rate", r, true) ? r : 0.;
	}
}

double reportedHeartbeat(const std::string& directory) {
	@autoreleasepool {
		NSDictionary* d = wire::read(wire::ns(directory), @"status.plist");
		double hb = 0.;
		return d && wire::readDouble(d, @"heartbeat", hb, true) ? hb : 0.;
	}
}

bool isServerInPublicDirectory(const std::string& substring) {
	@autoreleasepool {
		auto bridge = createSyphonInputBridge(true);
		for (const auto& entry : bridge->servers()) {
			if (entry.name.find(substring) != std::string::npos) return true;
		}
		return false;
	}
}

bool pidMatchesHelper(int pid, const std::string& appBundlePath) {
	return wire::pidMatchesHelper(static_cast<pid_t>(pid), appBundlePath);
}

void requestQuit(const std::string& directory) {
	@autoreleasepool {
		[NSFileManager.defaultManager createFileAtPath:wire::path(wire::ns(directory), @"quit")
			contents:nil attributes:nil];
	}
}

void writeLease(const std::string& directory, double idleSeconds, Format format) {
	@autoreleasepool {
		[NSFileManager.defaultManager createDirectoryAtPath:wire::ns(directory)
			withIntermediateDirectories:YES attributes:@{NSFilePosixPermissions: @0700} error:nil];
		wire::write(wire::ns(directory), @"lease.plist",
			@{@"until": @(wire::now() + idleSeconds), @"width": @(format.width),
			  @"height": @(format.height), @"rate": @(format.rate)});
	}
}

} // namespace camera::test
#endif
