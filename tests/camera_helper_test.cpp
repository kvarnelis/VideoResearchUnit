#include "../src/Camera.cpp"
#include "camera_helper_fixture.hpp"
#include "video_graph_renderer.hpp"

#include <cmath>
#include <cstdio>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <signal.h>
#include <stdexcept>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

Plugin* pluginInstance = nullptr;

namespace {
using namespace camera::test;

constexpr Module::ProcessArgs args {48000.f, 1.f / 48000.f, 0};

void require(bool ok, const char* message) {
	if (!ok) throw std::runtime_error(message);
}

template <class F>
void waitFor(F predicate, double timeout, const char* message) {
	const double until = now() + timeout;
	do {
		if (predicate()) return;
		pump(0.01);
	} while (now() < until);
	throw std::runtime_error(message);
}

bool alive(pid_t pid) { return pid > 1 && kill(pid, 0) == 0; }

void safeKillHelper(pid_t pid, const std::string& app) {
	// Verify the recorded pid still belongs to the helper executable before signalling it.
	if (alive(pid) && pidMatchesHelper(pid, app)) {
		kill(pid, SIGTERM);
	}
}

void writeRawFile(const std::string& path, const std::string& content) {
	std::ofstream out(path, std::ios::binary | std::ios::trunc);
	out.write(content.data(), static_cast<std::streamsize>(content.size()));
	require(out.good(), "write fixture file");
}

std::string xmlPlist(const std::string& body) {
	return "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
		   "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" "
		   "\"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
		   "<plist version=\"1.0\"><dict>" + body + "</dict></plist>\n";
}

struct Fixture {
	std::string appPath;
	Host host;
	Camera first, second;
	CameraReceiver a, b;

	Fixture(const char* app, const char* rootOverride = nullptr, bool launchHelpers = true)
		: appPath(app), host(app, rootOverride, launchHelpers) {
		require(!host.root().empty(), "test directory");
		a.module = &first;
		b.module = &second;
		a.client = host.client();
		b.client = host.client();
	}

	~Fixture() {
		a.client.reset();
		b.client.reset();
		cleanupWorker(host.catalogPath(), appPath);
		if (!host.capturePath().empty()) cleanupWorker(host.capturePath(), appPath);
	}

	void tick() {
		a.update();
		b.update();
		first.process(args);
		second.process(args);
	}

	std::string capturePath() const { return host.capturePath(); }

	static void cleanupWorker(const std::string& directory, const std::string& app) {
		if (directory.empty()) return;
		const auto pid = workerPid(directory);
		requestQuit(directory);
		const double deadline = now() + 2.;
		while (alive(pid) && now() < deadline) pump(0.01);
		safeKillHelper(pid, app);
	}

	void live() {
		waitFor([&] {
			tick();
			return a.status == camera::Status::Live && b.status == camera::Status::Live;
		}, 12., "both clients receive pattern");
		require(a.catalog.devices.size() == 1 && a.catalog.devices[0].id == "vru-test-camera" &&
			a.catalog.permission == camera::Permission::Granted, "catalog from the separate helper");
		require(host.captureCount() == 1, "two clients share one camera session");
		const int catPid = workerPid(host.catalogPath());
		const int capPid = workerPid(capturePath());
		require(alive(catPid) && alive(capPid) && parentPid(capturePath()) != getpid(),
			"LaunchServices launched independent helper processes");

		// Item 24: when launched the way the module launches it, the responsible pid
		// must be the helper's own pid and NOT the launcher's.
		const int catResp = responsiblePid(host.catalogPath());
		const int capResp = responsiblePid(capturePath());
		require(catResp == catPid && catResp != getpid(),
			"catalog helper responsible pid must be its own pid, not launcher");
		require(capResp == capPid && capResp != getpid(),
			"capture helper responsible pid must be its own pid, not launcher");

		// Item 12: private frame server must NOT appear in the public Syphon directory.
		require(!isServerInPublicDirectory("vru-test-camera"),
			"private helper Syphon server must not be listed in the public directory");

		// Item 9: status.plist is not rewritten on every frame/poll; heartbeat advances at ~1 s cadence.
		const double hb1 = reportedHeartbeat(capturePath());
		require(hb1 > 0., "status.plist reports progress heartbeat");
		waitFor([&] {
			tick();
			return reportedHeartbeat(capturePath()) > hb1;
		}, 2.5, "heartbeat advances at ~1 s cadence");
		const double hb2 = reportedHeartbeat(capturePath());
		const double steadyUntil = now() + 0.4;
		while (now() < steadyUntil) {
			tick();
			pump(0.02);
		}
		require(reportedHeartbeat(capturePath()) == hb2,
			"unchanged status.plist is not rewritten multiple times per second");
	}
};

void frames(Fixture& f) {
	auto first = videoExternalFrameReadShared(f.first.externalId);
	auto second = videoExternalFrameReadShared(f.second.externalId);
	require(first && second && first->width == 1280 && first->height == 720, "1280 x 720 default pattern");
	require(first->rgba.front() == 220 && first->rgba[1] == 45 &&
		first->rgba[first->rgba.size() - 3] == 190, "pattern is upright with native proportions");
	auto current = first;
	waitFor([&] {
		f.tick();
		current = videoExternalFrameReadShared(f.first.externalId);
		return current && current->rgba != first->rgba;
	}, 3., "test pattern moves");

	f.second.params[Camera::MIRROR_PARAM].setValue(1.f);
	std::shared_ptr<const ExternalVideoFrame> standard, mirrored;
	waitFor([&] {
		f.tick();
		standard = videoExternalFrameReadShared(f.first.externalId);
		mirrored = videoExternalFrameReadShared(f.second.externalId);
		return standard && mirrored && standard->timestampSeconds == mirrored->timestampSeconds;
	}, 2., "both modules share a source frame");
	require(mirrored->rgba[0] == 25 && mirrored->rgba[4 * (mirrored->width - 1)] == 220,
		"mirror swaps left and right");
	for (int y : {0, standard->height - 1}) {
		for (int x = 0; x < standard->width; ++x) {
			const auto a = (y * standard->width + x) * 4;
			const auto b = (y * standard->width + standard->width - 1 - x) * 4;
			require(std::memcmp(&standard->rgba[a], &mirrored->rgba[b], 4) == 0, "mirrored scanline");
		}
	}

	VideoGraphRenderer renderer;
	const auto fill = renderer.renderBus(f.first.bus.id(), 320, 240);
	require(fill.size() == 320 * 240 * 4 && fill[0] == 220 && fill[3] == 255, "fill uses the full raster");
	VideoBusOwner syphonBus;
	const int syphonId = videoExternalFrameAllocate();
	videoExternalFramePublish(syphonId, standard->rgba.data(), standard->width, standard->height, standard->timestampSeconds);
	videoBusPublishExternalFrame(syphonBus.id(), syphonId);
	const auto syphon = renderer.renderBus(syphonBus.id(), 320, 240);
	videoExternalFrameRelease(syphonId);
	require(fill == syphon, "fill exactly matches the Syphon In external-frame path");

	// Letterbox FIT: 16:9 source in 4:3 picture.
	f.first.params[Camera::FIT_PARAM].setValue(1.f);
	f.tick();
	const auto fit = renderer.renderBus(f.first.bus.id(), 320, 240);
	const size_t active = (30 * 320) * 4;
	require(fit.size() == fill.size() && fit[0] == 0 && fit[3] == 255 &&
		fit[active] == 220 && fit[active - 4] == 0, "fit puts 16:9 in 4:3 with opaque black bars");
	const auto portrait = renderer.renderBus(f.first.bus.id(), 160, 320);
	require(portrait.size() == 160 * 320 * 4 && portrait[0] == 0 &&
		portrait[(115 * 160) * 4] == 220, "fit follows the render size");

	const auto held = videoExternalFrameReadShared(f.first.externalId);
	const auto previousSecond = videoExternalFrameReadShared(f.second.externalId);
	f.first.inputs[Camera::FREEZE_INPUT].channels = 1;
	f.first.inputs[Camera::FREEZE_INPUT].setVoltage(5.f);
	f.first.process(args);
	waitFor([&] {
		f.tick();
		return videoExternalFrameReadShared(f.second.externalId) != previousSecond;
	}, 3., "unfrozen sibling continues");
	require(videoExternalFrameReadShared(f.first.externalId) == held, "gate holds the exact last frame");
	f.first.inputs[Camera::FREEZE_INPUT].setVoltage(0.f);
	f.first.params[Camera::FREEZE_PARAM].setValue(1.f);
	f.first.process(args);
	f.tick();
	require(videoExternalFrameReadShared(f.first.externalId) == held, "button holds the frame");
	f.first.params[Camera::FREEZE_PARAM].setValue(0.f);
	f.first.process(args);
	f.tick();
	require(videoExternalFrameReadShared(f.first.externalId) != held, "release resumes frames");

	const pid_t pid = workerPid(f.capturePath());
	f.host.duplicateLaunch();
	waitFor([&] {
		f.tick();
		return f.host.duplicateReached();
	}, 5., "second LaunchServices instance reached the duplicate lock");
	require(workerPid(f.capturePath()) == pid && alive(pid), "second launch leaves the live helper in place");

	// Size AND rate reach the shared helper (item 26).
	f.first.sizeIndex = 0; // 640x480
	f.first.rate = 60;
	waitFor([&] {
		f.tick();
		auto latest = videoExternalFrameReadShared(f.first.externalId);
		return latest && latest->width == 640 && latest->height == 480 &&
			std::abs(reportedRate(f.capturePath()) - 60.0) < 0.1 &&
			std::abs(f.a.actualRate - 60.0) < 0.1;
	}, 5., "size and 60 fps rate reach the shared helper");

	// Pillarbox FIT: 4:3 source (640x480) in a 16:9 picture (320x180) -> 40 px black bars left and right (item 26).
	const auto pillar = renderer.renderBus(f.first.bus.id(), 320, 180);
	require(pillar.size() == 320 * 180 * 4 &&
		pillar[0] == 0 && pillar[3] == 255 &&
		pillar[39 * 4] == 0 && pillar[39 * 4 + 3] == 255 &&
		pillar[40 * 4] == 220 &&
		pillar[279 * 4] == 25 &&
		pillar[280 * 4] == 0 && pillar[280 * 4 + 3] == 255,
		"pillarbox fit puts 4:3 source in 16:9 picture with opaque black bars");

	// 50 and 25 fps also reach the helper.
	f.first.rate = 50;
	waitFor([&] {
		f.tick();
		return std::abs(reportedRate(f.capturePath()) - 50.0) < 0.1;
	}, 5., "50 fps rate reaches the helper");

	// Item 18: format ownership belongs to the first module that joined the device's session.
	// Bypass first (the current owner) -> second (still at 1280x720@30) takes over!
	f.first.onBypass({});
	f.tick();
	f.first.processBypass(args);
	require(!f.a.client && alive(pid) && f.b.status == camera::Status::Live &&
		f.first.outputs[0].getVoltage() == 0.f, "bypass releases one client and clears its bus");
	waitFor([&] {
		f.tick();
		auto latest = videoExternalFrameReadShared(f.second.externalId);
		return latest && latest->width == 1280 && latest->height == 720 &&
			std::abs(reportedRate(f.capturePath()) - 30.0) < 0.1;
	}, 5., "remaining subscriber takes over format ownership when owner leaves");

	// Item 15 & 27: stalled UI longer than the old 4 s lease keeps the camera alive!
	const pid_t catBeforeStall = workerPid(f.host.catalogPath());
	const pid_t capBeforeStall = workerPid(f.capturePath());
	const auto frameBeforeStall = videoExternalFrameReadShared(f.second.externalId);
	const double stallUntil = now() + 5.0;
	while (now() < stallUntil) pump(0.05);
	require(alive(catBeforeStall) && alive(capBeforeStall),
		"helpers stay alive through a 5 s UI stall (30 s lease)");
	waitFor([&] {
		f.tick();
		auto latest = videoExternalFrameReadShared(f.second.externalId);
		return f.b.status == camera::Status::Live && latest && latest != frameBeforeStall;
	}, 4., "live picture continues immediately after 5 s UI stall");

	// Item 16: catalogue helper restart keeps last good catalogue and does not interrupt running capture!
	requestQuit(f.host.catalogPath());
	waitFor([&] {
		f.tick();
		require(f.b.status == camera::Status::Live, "running capture stayed live during catalogue restart");
		require(f.b.catalog.ready && !f.b.catalog.devices.empty(),
			"last good catalogue kept during catalogue restart");
		const pid_t currentCat = workerPid(f.host.catalogPath());
		return currentCat > 1 && currentCat != catBeforeStall && alive(currentCat);
	}, 10., "catalogue helper restarted while capture stayed live");
}

// Item 18: an older module switching to a camera a newer module already uses does not change format;
// when the newer module leaves, the older one takes over.
void testFormatOwnershipOrder(const char* app, const std::string& subRoot) {
	Host host(app, subRoot.c_str());
	auto older = host.client();
	auto newer = host.client();
	// Newer joins the camera FIRST with 640x480@25.
	waitFor([&] {
		newer->catalog();
		auto s = newer->sample("vru-test-camera", {640, 480, 25});
		return s.status == camera::Status::Live && s.frame && s.frame->width == 640 &&
			std::abs(reportedRate(host.capturePath()) - 25.0) < 0.1;
	}, 12., "newer client joins camera first at 640x480@25");

	// Older joins LATER requesting 1920x1080@60 -> must NOT steal format!
	const double checkUntil = now() + 1.5;
	while (now() < checkUntil) {
		older->sample("vru-test-camera", {1920, 1080, 60});
		auto s = newer->sample("vru-test-camera", {640, 480, 25});
		require(!s.frame || (s.frame->width == 640 && s.frame->height == 480),
			"older client joining later must not steal format from newer owner");
		pump(0.05);
	}
	require(std::abs(reportedRate(host.capturePath()) - 25.0) < 0.1,
		"rate stays at newer owner's 25 fps");

	// Newer leaves -> older takes over and format changes to 1920x1080@60.
	newer->releaseCapture();
	waitFor([&] {
		auto s = older->sample("vru-test-camera", {1920, 1080, 60});
		return s.status == camera::Status::Live && s.frame && s.frame->width == 1920 &&
			s.frame->height == 1080 && std::abs(reportedRate(host.capturePath()) - 60.0) < 0.1;
	}, 5., "older client takes over format when newer owner leaves");

	// Item 15: releasing the last subscriber writes quit and stops the capture helper promptly.
	const pid_t capPid = workerPid(host.capturePath());
	const pid_t catPid = workerPid(host.catalogPath());
	older.reset();
	newer.reset();
	waitFor([&] { return !alive(capPid) && !alive(catPid); }, 4.,
		"explicit quit stops helpers promptly when last subscriber leaves");
}

// Item 7: helper accepts extra system-injected launch arguments (e.g. -psn_0_12345) and
// Item 26: exits by quit request ALONE (no SIGTERM), and also exits by idle timeout.
void testExtraArgsQuitAndIdle(const char* app, const std::string& subRoot) {
	Host host(app, subRoot.c_str(), false);
	const std::string extraDir = subRoot + "/extra-args";
	writeLease(extraDir, 10.0, {640, 480, 30});
	host.launchWithExtraArg(extraDir, "", "-psn_0_12345");
	pid_t pid = 0;
	waitFor([&] {
		pid = workerPid(extraDir);
		return alive(pid);
	}, 8., "helper started with unknown system launch argument");
	require(responsiblePid(extraDir) == pid && responsiblePid(extraDir) != getpid(),
		"responsible pid matches helper pid with extra args");
	// Assert exit by quit request ALONE (no SIGTERM sent!).
	requestQuit(extraDir);
	waitFor([&] { return !alive(pid); }, 3., "helper exits by quit request alone");

	// Item 6: SIGTERM triggers clean shutdown (retires frame server and exits).
	const std::string termDir = subRoot + "/sigterm-clean";
	writeLease(termDir, 10.0, {640, 480, 30});
	host.launchWithExtraArg(termDir, "vru-test-camera", "-psn_0_54321");
	pid_t termPid = 0;
	waitFor([&] {
		termPid = workerPid(termDir);
		return alive(termPid);
	}, 8., "helper started for SIGTERM clean-exit check");
	require(pidMatchesHelper(termPid, app), "SIGTERM target pid verified as helper");
	kill(termPid, SIGTERM);
	waitFor([&] { return !alive(termPid); }, 3., "helper exits cleanly on SIGTERM");

	// Idle timeout test with a short 1.5 s lease (no quit file written).
	const std::string idleDir = subRoot + "/idle-only";
	writeLease(idleDir, 1.5, {640, 480, 30});
	host.launchWithExtraArg(idleDir, "", "-ApplePersistenceIgnoreState");
	pid_t idlePid = 0;
	waitFor([&] {
		idlePid = workerPid(idleDir);
		return alive(idlePid);
	}, 8., "helper started for idle timeout check");
	waitFor([&] { return !alive(idlePid); }, 5., "helper exits cleanly on idle timeout");
}

// Item 13, 19, 27: malformed control files (wrong types at every field, oversized, symlink)
// and written denied / restricted / no-picture status files through the real client code.
void testMalformedAndWrittenStatus(const char* app, const std::string& subRoot) {
	Host host(app, subRoot.c_str(), false);
	auto client = host.client();
	const std::string catDir = host.catalogPath();
	const std::string catStatus = catDir + "/status.plist";

	auto expectInvalidCatalog = [&](const char* label) {
		host.resetPollTimers();
		const auto& c = client->catalog();
		require(!c.ready, label);
	};

	// 1. Symlink status.plist rejected.
	const std::string realTarget = catDir + "/real.plist";
	writeRawFile(realTarget, xmlPlist(
		"<key>devices</key><array/>"
		"<key>default</key><string></string>"
		"<key>permission</key><string>granted</string>"
		"<key>pid</key><integer>12345</integer>"));
	unlink(catStatus.c_str());
	require(symlink(realTarget.c_str(), catStatus.c_str()) == 0, "create symlink");
	expectInvalidCatalog("symlink status.plist rejected");
	unlink(catStatus.c_str());

	// 2. Oversized (> 256 KiB) status.plist rejected.
	writeRawFile(catStatus, xmlPlist(
		"<key>devices</key><array/>"
		"<key>default</key><string>" + std::string(300000, 'a') + "</string>"
		"<key>permission</key><string>granted</string>"
		"<key>pid</key><integer>12345</integer>"));
	expectInvalidCatalog("oversized status.plist rejected");

	// 3. Corrupted non-plist bytes rejected.
	writeRawFile(catStatus, "not a property list at all \x00\xff\xfe");
	expectInvalidCatalog("corrupt status.plist rejected");

	// 4. Wrong types at every field of catalog status.plist (must never throw ObjC exception!).
	const std::vector<std::string> badCatalogs {
		// devices is a string instead of array
		"<key>devices</key><string>bad</string><key>default</key><string></string><key>permission</key><string>granted</string><key>pid</key><integer>99</integer>",
		// devices element is a string instead of dict
		"<key>devices</key><array><string>bad</string></array><key>default</key><string></string><key>permission</key><string>granted</string><key>pid</key><integer>99</integer>",
		// device id is integer
		"<key>devices</key><array><dict><key>id</key><integer>1</integer><key>name</key><string>x</string><key>suspended</key><false/><key>60fps</key><true/></dict></array><key>default</key><string></string><key>permission</key><string>granted</string><key>pid</key><integer>99</integer>",
		// device name is array
		"<key>devices</key><array><dict><key>id</key><string>x</string><key>name</key><array/><key>suspended</key><false/><key>60fps</key><true/></dict></array><key>default</key><string></string><key>permission</key><string>granted</string><key>pid</key><integer>99</integer>",
		// suspended is string
		"<key>devices</key><array><dict><key>id</key><string>x</string><key>name</key><string>x</string><key>suspended</key><string>no</string><key>60fps</key><true/></dict></array><key>default</key><string></string><key>permission</key><string>granted</string><key>pid</key><integer>99</integer>",
		// 60fps is dict
		"<key>devices</key><array><dict><key>id</key><string>x</string><key>name</key><string>x</string><key>suspended</key><false/><key>60fps</key><dict/></dict></array><key>default</key><string></string><key>permission</key><string>granted</string><key>pid</key><integer>99</integer>",
		// default is number
		"<key>devices</key><array/><key>default</key><integer>5</integer><key>permission</key><string>granted</string><key>pid</key><integer>99</integer>",
		// permission is array
		"<key>devices</key><array/><key>default</key><string></string><key>permission</key><array/><key>pid</key><integer>99</integer>",
		// pid is string
		"<key>devices</key><array/><key>default</key><string></string><key>permission</key><string>granted</string><key>pid</key><string>99</string>",
	};
	for (const auto& body : badCatalogs) {
		writeRawFile(catStatus, xmlPlist(body));
		expectInvalidCatalog("malformed catalog field rejected");
	}

	// 5. Written denied & restricted catalog status through real NativeClient + CameraReceiver:
	// must show NO PERMISSION and must NOT create/launch any capture session!
	for (const char* perm : {"denied", "restricted"}) {
		writeRawFile(catStatus, xmlPlist(
			"<key>devices</key><array><dict>"
			"<key>id</key><string>cam-1</string><key>name</key><string>Cam 1</string>"
			"<key>suspended</key><false/><key>60fps</key><true/></dict></array>"
			"<key>default</key><string>cam-1</string>"
			"<key>permission</key><string>" + std::string(perm) + "</string>"
			"<key>pid</key><integer>12345</integer>"));
		host.resetPollTimers();
		Camera mod;
		CameraReceiver rec;
		rec.module = &mod;
		rec.client = host.client();
		rec.update();
		require(rec.displayStatus() == camera::Status::NoPermission,
			"denied/restricted catalog shows NO PERMISSION through real client");
		require(host.captureCount() == 0,
			"denied/restricted catalog must not launch a capture session");
	}

	// 6. Malformed capture status.plist fields and written "no-picture" status through real client.
	writeRawFile(catStatus, xmlPlist(
		"<key>devices</key><array><dict>"
		"<key>id</key><string>cam-1</string><key>name</key><string>Cam 1</string>"
		"<key>suspended</key><false/><key>60fps</key><true/></dict></array>"
		"<key>default</key><string>cam-1</string>"
		"<key>permission</key><string>granted</string>"
		"<key>pid</key><integer>12345</integer>"));
	host.resetPollTimers();
	Camera mod;
	CameraReceiver rec;
	rec.module = &mod;
	rec.client = host.client();
	rec.update();
	const std::string capDir = host.capturePath("cam-1");
	require(!capDir.empty(), "capture directory created");
	const std::string capStatus = capDir + "/status.plist";

	// Malformed capture status files rejected without crashing.
	const std::vector<std::string> badCaptures {
		"<key>state</key><integer>1</integer><key>permission</key><string>granted</string><key>server</key><string></string><key>pid</key><integer>99</integer>",
		"<key>state</key><string>ready</string><key>permission</key><array/><key>server</key><string></string><key>pid</key><integer>99</integer>",
		"<key>state</key><string>ready</string><key>permission</key><string>granted</string><key>server</key><integer>1</integer><key>pid</key><integer>99</integer>",
		"<key>state</key><string>ready</string><key>permission</key><string>granted</string><key>server</key><string></string><key>pid</key><string>99</string>",
		"<key>state</key><string>ready</string><key>permission</key><string>granted</string><key>server</key><string>x</string><key>pid</key><integer>99</integer><key>serverDescription</key><string>bad</string>",
	};
	for (const auto& body : badCaptures) {
		writeRawFile(capStatus, xmlPlist(body));
		host.resetPollTimers();
		rec.update();
		require(rec.displayStatus() == camera::Status::Waiting, "malformed capture status treated as no report");
	}

	// Valid "no-picture" report reaches CameraReceiver as NO PICTURE.
	writeRawFile(capStatus, xmlPlist(
		"<key>state</key><string>no-picture</string>"
		"<key>permission</key><string>granted</string>"
		"<key>server</key><string></string>"
		"<key>pid</key><integer>12345</integer>"));
	host.resetPollTimers();
	rec.update();
	require(rec.displayStatus() == camera::Status::NoPicture, "no-picture report shows NO PICTURE");
}

// Items 14, 17, 27: host gating, missing helper, immediate-exit helper retry budget + Try again,
// and hung-worker stale-heartbeat detection with pid identity verification.
void testHostGatingAndFailures(const char* app, const std::string& subRoot) {
	// No bundle ID (headless CLI) -> null client.
	require(createHostGatedClient("", app) == nullptr, "empty bundle id returns null client");

	// Non-Rack host bundle ID (e.g. Rack hosted inside a DAW) with existing helper -> valid client!
	{
		auto hosted = createHostGatedClient("com.example.hostdaw", app);
		require(hosted != nullptr, "non-Rack host bundle id gets a live client when helper exists");
	}

	// Missing helper app -> HELPER FAILED with reason!
	{
		Camera mod;
		CameraReceiver rec;
		rec.module = &mod;
		rec.client = createHostGatedClient("com.example.hostdaw", subRoot + "/Missing.app");
		require(rec.client != nullptr, "missing helper returns failed client");
		rec.update();
		require(rec.displayStatus() == camera::Status::HelperFailed && !rec.failureReason.empty(),
			"missing helper shows HELPER FAILED with reason");
	}

	// Helper that exits immediately -> 3 launches -> stops retrying, HELPER FAILED, Try again resets.
	{
		const std::string fakeApp = subRoot + "/ExitNow.app";
		std::filesystem::create_directories(fakeApp + "/Contents/MacOS");
		std::filesystem::copy_file("/usr/bin/false", fakeApp + "/Contents/MacOS/ExitNow");
		chmod((fakeApp + "/Contents/MacOS/ExitNow").c_str(), 0755);
		writeRawFile(fakeApp + "/Contents/Info.plist", xmlPlist(
			"<key>CFBundleIdentifier</key><string>org.videoresearchunit.camera.exitnow</string>"
			"<key>CFBundleName</key><string>ExitNow</string>"
			"<key>CFBundleExecutable</key><string>ExitNow</string>"
			"<key>CFBundlePackageType</key><string>APPL</string>"
			"<key>CFBundleVersion</key><string>1</string>"
			"<key>LSUIElement</key><true/>"));

		const std::string failRoot = subRoot + "/exit-now-root";
		std::filesystem::create_directories(failRoot);
		chmod(failRoot.c_str(), 0700);
		Host failHost(fakeApp.c_str(), failRoot.c_str(), true);
		Camera mod;
		CameraReceiver rec;
		rec.module = &mod;
		rec.client = failHost.client();
		waitFor([&] {
			rec.update();
			return rec.displayStatus() == camera::Status::HelperFailed;
		}, 12., "immediate-exit helper reaches HELPER FAILED after retry budget");
		require(!rec.failureReason.empty(), "HELPER FAILED records reason");

		// "Try again" resets retry state back to WAITING (then retries and exhausts again).
		rec.retry();
		rec.update();
		require(rec.displayStatus() == camera::Status::Waiting, "Try again resets retry budget");
		waitFor([&] {
			rec.update();
			return rec.displayStatus() == camera::Status::HelperFailed;
		}, 12., "after Try again, failing helper exhausts budget again");
	}

	// Hung worker: lock held with stale heartbeat -> client writes quit and verifies pid before killing.
	{
		const std::string hungRoot = subRoot + "/hung-root";
		std::filesystem::create_directories(hungRoot);
		chmod(hungRoot.c_str(), 0700);
		Host hungHost(app, hungRoot.c_str(), true);
		const std::string catDir = hungHost.catalogPath();
		const int lockFd = open((catDir + "/worker.lock").c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0600);
		require(lockFd >= 0 && flock(lockFd, LOCK_EX | LOCK_NB) == 0, "hold worker.lock for hung test");
		const double stale = std::max(1.0, now() - 20.0);
		char hbBuf[64];
		std::snprintf(hbBuf, sizeof(hbBuf), "%.3f", stale);
		// Use our own pid (which is NOT VRU Camera) to verify pidMatchesHelper refuses to signal it!
		writeRawFile(catDir + "/status.plist", xmlPlist(
			"<key>devices</key><array/>"
			"<key>default</key><string></string>"
			"<key>permission</key><string>granted</string>"
			"<key>pid</key><integer>" + std::to_string(getpid()) + "</integer>"
			"<key>heartbeat</key><real>" + std::string(hbBuf) + "</real>"));
		require(!pidMatchesHelper(getpid(), app), "test process pid does not match helper executable");
		auto c = hungHost.client();
		waitFor([&] {
			c->catalog();
			return std::filesystem::exists(catDir + "/quit");
		}, 3., "hung worker with stale heartbeat is asked to quit");
		// Wait past the 1.5 s grace period -> must NOT kill our own non-helper pid, and still alive!
		const double grace = now() + 1.8;
		while (now() < grace) {
			c->catalog();
			pump(0.05);
		}
		close(lockFd);
		// Clean up the quit marker.
		unlink((catDir + "/quit").c_str());
	}
}

} // namespace

int main(int argc, char** argv) {
	if (argc < 2) return 2;
	const char* app = argv[1];
	const char* rootArg = nullptr;
	bool parentExit = false;
	for (int i = 2; i < argc; ++i) {
		const std::string a = argv[i];
		if (a == "--parent-exit") parentExit = true;
		else if (a == "--root" && i + 1 < argc) rootArg = argv[++i];
		else return 2;
	}

	try {
		std::string mainRoot;
		if (rootArg) {
			mainRoot = std::string(rootArg) + "/main";
			std::filesystem::create_directories(mainRoot);
			chmod(mainRoot.c_str(), 0700);
		}

		if (parentExit) {
			Fixture fixture(app, rootArg ? mainRoot.c_str() : nullptr);
			fixture.live();
			std::printf("%d %d\n%s\n", workerPid(fixture.capturePath()),
				workerPid(fixture.host.catalogPath()), fixture.host.root().c_str());
			std::fflush(stdout);
			_exit(0); // Leave valid leases behind for the parent-exit test.
		}

		{
			Fixture fixture(app, rootArg ? mainRoot.c_str() : nullptr);
			fixture.live();
			frames(fixture);
			// Explicit quit when last subscriber drops (30 s lease does not block release!).
			const pid_t capture = workerPid(fixture.capturePath());
			const pid_t catalog = workerPid(fixture.host.catalogPath());
			fixture.b.client.reset();
			waitFor([&] { return !alive(capture) && !alive(catalog); }, 4.,
				"both helpers exit promptly on last subscriber release");

			// Re-subscribing removes stale quit file and starts fresh helpers.
			fixture.b.client = fixture.host.client();
			waitFor([&] {
				fixture.tick();
				return fixture.b.status == camera::Status::Live &&
					workerPid(fixture.capturePath()) != capture;
			}, 12., "new helper delivers frames after explicit quit and relaunch");

			// Item 26: assert exit by quit request ALONE (no SIGTERM sent!).
			const auto restarted = workerPid(fixture.capturePath());
			requestQuit(fixture.capturePath());
			waitFor([&] { return !alive(restarted); }, 3., "helper accepts quit request alone");
		}

		auto makeSub = [&](const char* name) {
			std::string dir = rootArg ? (std::string(rootArg) + "/" + name) :
				(std::string("/tmp/vru-cam-sub-") + std::to_string(getpid()) + "-" + name);
			std::filesystem::create_directories(dir);
			chmod(dir.c_str(), 0700);
			return dir;
		};

		testFormatOwnershipOrder(app, makeSub("ownership"));
		testExtraArgsQuitAndIdle(app, makeSub("extra-idle"));
		testMalformedAndWrittenStatus(app, makeSub("malformed"));
		testHostGatingAndFailures(app, makeSub("failures"));

		if (!rootArg) {
			for (const char* name : {"ownership", "extra-idle", "malformed", "failures"}) {
				std::error_code ec;
				std::filesystem::remove_all(
					std::string("/tmp/vru-cam-sub-") + std::to_string(getpid()) + "-" + name, ec);
			}
		}

		std::puts("Camera LaunchServices test-pattern round trip passed");
	}
	catch (const std::exception& e) {
		std::fprintf(stderr, "Camera helper test: %s\n", e.what());
		return 1;
	}
}
