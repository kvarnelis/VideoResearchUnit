#include "camera_client.hpp"
#include "camera_mode.hpp"
#include "camera_wire_mac.hpp"
#include "gl_video_texture.hpp"

#import <AppKit/AppKit.h>
#import <AVFoundation/AVFoundation.h>
#import <OpenGL/OpenGL.h>
#import <OpenGL/gl.h>
#import <RLSyphon/RLSyphon.h>
#import <VideoToolbox/VideoToolbox.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <dlfcn.h>
#include <fcntl.h>
#include <mutex>
#include <set>
#include <signal.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

using camera::wire::ns;
using camera::wire::str;

namespace {

struct Options {
	camera::HelperMode mode = camera::HelperMode::TestPattern;
	pid_t parent = 0;
	__strong NSString* directory = nil;
	__strong NSString* id = nil;
};

bool parse(NSArray<NSString*>* args, Options& out) {
	std::vector<std::string> raw;
	raw.reserve(args.count);
	for (NSString* arg in args) raw.push_back(str(arg));
	camera::ParsedHelperArgs parsed {};
	if (!camera::parseHelperArgs(raw, parsed)) return false;
	if (parsed.parent == getpid()) return false;

	struct stat directory {};
	if (lstat(parsed.directory.c_str(), &directory) != 0 ||
		!S_ISDIR(directory.st_mode) || directory.st_uid != getuid() || (directory.st_mode & 077) != 0)
		return false;

	out.mode = parsed.mode;
	out.parent = static_cast<pid_t>(parsed.parent);
	out.directory = ns(parsed.directory);
	out.id = ns(parsed.device);
	return true;
}

int lockFile(NSString* filePath) {
	const int fd = camera::wire::openLock(filePath);
	if (fd >= 0 && flock(fd, LOCK_EX | LOCK_NB) == 0) return fd;
	if (fd >= 0) close(fd);
	return -1;
}

NSDictionary* lease(const Options& options) {
	if (kill(options.parent, 0) != 0) return nil;
	NSDictionary* data = camera::wire::read(options.directory, @"lease.plist");
	if (!data) return nil;
	double until = 0.0;
	if (!camera::wire::readDouble(data, @"until", until, true)) return nil;
	int w = 0, h = 0, r = 0;
	if (!camera::wire::readInt(data, @"width", w, false) ||
		!camera::wire::readInt(data, @"height", h, false) ||
		!camera::wire::readInt(data, @"rate", r, false))
		return nil;
	const double now = camera::wire::now();
	return until > now && until < now + camera::wire::idleSeconds + 1. ? data : nil;
}

camera::Format requestFrom(NSDictionary* data) {
	if (!data) return {};
	int w = 0, h = 0, r = 30;
	camera::wire::readInt(data, @"width", w, false);
	camera::wire::readInt(data, @"height", h, false);
	camera::wire::readInt(data, @"rate", r, false);
	for (auto size : camera::sizes) {
		if (w == size.width && h == size.height) {
			size.rate = camera::isSupportedRate(r) ? r : 30;
			return size;
		}
	}
	camera::Format fallback {};
	fallback.rate = camera::isSupportedRate(r) ? r : 30;
	return fallback;
}

std::string captureServerName(NSString* directory, NSString* id) {
	return camera::wire::serverName(str(directory), str(id)) + " " + std::to_string(getpid());
}

// Writes status.plist only when the logical payload changed, or at a ~1 s cadence
// to advance the progress timestamp so the client can distinguish a live worker from a hung one.
class StatusWriter {
public:
	explicit StatusWriter(NSString* dir) : directory(dir) {}

	void write(NSDictionary* logicalPayload, bool force = false) {
		std::lock_guard<std::mutex> lock(mutex);
		const double now = camera::wire::now();
		const bool changed = !lastPayload || ![lastPayload isEqualToDictionary:logicalPayload];
		if (!force && !changed && now - lastWrittenAt < 1.0) return;
		NSMutableDictionary* withHeartbeat = [logicalPayload mutableCopy];
		withHeartbeat[@"heartbeat"] = @(now);
		if (camera::wire::write(directory, @"status.plist", withHeartbeat)) {
			lastPayload = [logicalPayload copy];
			lastWrittenAt = now;
		}
	}

private:
	std::mutex mutex;
	__strong NSString* directory = nil;
	__strong NSDictionary* lastPayload = nil;
	double lastWrittenAt = -10.0;
};

// Only called in --test-pattern mode to provide evidence of process responsibility.
NSNumber* testPatternResponsiblePid() {
	using ResponsiblePidFn = pid_t (*)(pid_t);
	auto fn = reinterpret_cast<ResponsiblePidFn>(dlsym(RTLD_DEFAULT, "responsibility_get_pid_responsible_for_pid"));
	if (!fn) return nil;
	return @(fn(getpid()));
}

class Publisher {
public:
	void setName(std::string value) { name = std::move(value); }

	bool publish(const unsigned char* rgba, int width, int height) {
		if (!context) {
			const CGLPixelFormatAttribute attributes[] = {kCGLPFAAccelerated, kCGLPFAOpenGLProfile,
				static_cast<CGLPixelFormatAttribute>(kCGLOGLPVersion_Legacy), static_cast<CGLPixelFormatAttribute>(0)};
			CGLPixelFormatObj format = nullptr;
			GLint count = 0;
			if (CGLChoosePixelFormat(attributes, &format, &count) != kCGLNoError || !format) return false;
			CGLCreateContext(format, nullptr, &context);
			CGLDestroyPixelFormat(format);
			if (!context) return false;
		}
		const auto previous = CGLGetCurrentContext();
		if (CGLSetCurrentContext(context) != kCGLNoError) return false;
		const bool uploaded = texture.uploadRgba(rgba, width, height);
		if (uploaded) {
			if (!server) {
				server = [[RLSyphonOpenGLServer alloc] initWithName:ns(name) context:context
															options:@{RLSyphonServerOptionIsPrivate: @YES}];
				if (server) {
					id clean = camera::wire::sanitizePlist(server.serverDescription);
					std::lock_guard<std::mutex> lock(descMutex);
					safeDescription = [clean isKindOfClass:NSDictionary.class] ?
						static_cast<NSDictionary*>(clean) : nil;
				}
			}
			if (server) {
				const auto info = texture.info();
				const NSSize size = NSMakeSize(width, height);
				[server publishFrameTexture:info.textureName textureTarget:info.textureTarget
					imageRegion:NSMakeRect(0, 0, width, height) textureDimensions:size flipped:YES];
			}
		}
		CGLSetCurrentContext(previous);
		return uploaded && server != nil;
	}

	NSDictionary* serverDescription() {
		std::lock_guard<std::mutex> lock(descMutex);
		return safeDescription;
	}

	void stop() {
		{
			std::lock_guard<std::mutex> lock(descMutex);
			safeDescription = nil;
		}
		if (!context) return;
		const auto previous = CGLGetCurrentContext();
		CGLSetCurrentContext(context);
		[server stop];
		server = nil;
		texture.destroy();
		CGLSetCurrentContext(previous == context ? nullptr : previous);
		CGLDestroyContext(context);
		context = nullptr;
	}

private:
	std::string name;
	CGLContextObj context = nullptr;
	__strong RLSyphonOpenGLServer* server = nil;
	OpenGlVideoTexture texture;
	std::mutex descMutex;
	__strong NSDictionary* safeDescription = nil;
};

void drawPattern(std::vector<unsigned char>& rgba, int width, int height, unsigned tick) {
	rgba.resize(static_cast<size_t>(width) * height * 4);
	const int line = static_cast<int>((tick * 7u) % static_cast<unsigned>(width));
	for (int y = 0; y < height; ++y) {
		for (int x = 0; x < width; ++x) {
			const size_t i = (static_cast<size_t>(y) * width + x) * 4;
			rgba[i] = x < width / 2 ? 220 : 25;
			rgba[i + 1] = y < height / 2 ? 45 : 190;
			rgba[i + 2] = x >= line && x < line + 5 ? 240 : 33;
			rgba[i + 3] = 255;
		}
	}
}

NSString* permissionName(AVAuthorizationStatus state) {
	switch (state) {
	case AVAuthorizationStatusNotDetermined: return @"not-asked";
	case AVAuthorizationStatusAuthorized: return @"granted";
	case AVAuthorizationStatusDenied: return @"denied";
	case AVAuthorizationStatusRestricted: return @"restricted";
	}
	return @"unknown";
}

NSArray<AVCaptureDeviceType>* discoveryTypes() {
	NSMutableArray<AVCaptureDeviceType>* types = [NSMutableArray arrayWithObject:AVCaptureDeviceTypeBuiltInWideAngleCamera];
	if (@available(macOS 14, *)) {
		[types addObjectsFromArray:@[AVCaptureDeviceTypeExternal, AVCaptureDeviceTypeContinuityCamera]];
	}
	else {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
		[types addObject:AVCaptureDeviceTypeExternalUnknown];
#pragma clang diagnostic pop
	}
	if (@available(macOS 13, *)) [types addObject:AVCaptureDeviceTypeDeskViewCamera];
	return types;
}

AVCaptureDevice* systemPreferredCamera() {
	AVCaptureDevice* preferred = nil;
	if (@available(macOS 13, *)) preferred = AVCaptureDevice.systemPreferredCamera;
	if (!preferred) preferred = [AVCaptureDevice defaultDeviceWithMediaType:AVMediaTypeVideo];
	return preferred;
}

NSArray<AVCaptureDevice*>* availableDevices(AVCaptureDeviceDiscoverySession* discovery, AVCaptureDevice** preferredOut = nullptr) {
	NSMutableDictionary<NSString*, AVCaptureDevice*>* devices = [NSMutableDictionary dictionary];
	auto add = [devices](AVCaptureDevice* device) {
		if (device && device.uniqueID.length && ([device hasMediaType:AVMediaTypeVideo] ||
			[device hasMediaType:AVMediaTypeMuxed])) devices[device.uniqueID] = device;
	};
	for (AVCaptureDevice* device in discovery.devices) add(device);

	// Discovery requires an explicit list of types. Supplement it with the type-agnostic
	// inventory on macOS so devices with a future type or a muxed stream remain selectable.
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
	if ([AVCaptureDevice respondsToSelector:@selector(devices)]) {
		for (AVCaptureDevice* device in AVCaptureDevice.devices) add(device);
	}
#pragma clang diagnostic pop
	// Always include the system's preferred camera even if discovery did not return it.
	AVCaptureDevice* preferred = systemPreferredCamera();
	if (preferred && preferred.uniqueID.length) devices[preferred.uniqueID] = preferred;

	if (@available(macOS 13, *)) {
		for (AVCaptureDevice* device in devices.allValues) add(device.companionDeskViewCamera);
	}
	NSArray<AVCaptureDevice*>* sorted = [devices.allValues sortedArrayUsingComparator:^NSComparisonResult(AVCaptureDevice* a, AVCaptureDevice* b) {
		NSComparisonResult order = [a.localizedName localizedStandardCompare:b.localizedName];
		return order == NSOrderedSame ? [a.uniqueID compare:b.uniqueID] : order;
	}];
	if (preferredOut) *preferredOut = preferred ?: sorted.firstObject;
	return sorted;
}

bool supportsRate(AVCaptureDevice* device, double target) {
	for (AVCaptureDeviceFormat* format in device.formats) {
		if (CMFormatDescriptionGetMediaType(format.formatDescription) != kCMMediaType_Video) continue;
		for (AVFrameRateRange* range in format.videoSupportedFrameRateRanges) {
			if (range.minFrameRate <= target + 0.1 && range.maxFrameRate >= target - 0.1) return true;
		}
	}
	return false;
}

double pixelAspectFromFormatDescription(CMFormatDescriptionRef desc) {
	if (!desc) return 1.0;
	CFDictionaryRef par = static_cast<CFDictionaryRef>(
		CMFormatDescriptionGetExtension(desc, kCMFormatDescriptionExtension_PixelAspectRatio));
	if (par && CFGetTypeID(par) == CFDictionaryGetTypeID()) {
		CFNumberRef hNum = static_cast<CFNumberRef>(
			CFDictionaryGetValue(par, kCMFormatDescriptionKey_PixelAspectRatioHorizontalSpacing));
		CFNumberRef vNum = static_cast<CFNumberRef>(
			CFDictionaryGetValue(par, kCMFormatDescriptionKey_PixelAspectRatioVerticalSpacing));
		double h = 0.0, v = 0.0;
		if (hNum && vNum &&
			CFNumberGetValue(hNum, kCFNumberDoubleType, &h) &&
			CFNumberGetValue(vNum, kCFNumberDoubleType, &v) &&
			h > 0.0 && v > 0.0) {
			const double ratio = h / v;
			if (std::isfinite(ratio) && ratio > 0.1 && ratio < 10.0) return ratio;
		}
	}
	return 1.0;
}

double pixelAspectFromPixelBuffer(CVPixelBufferRef pixels) {
	if (!pixels) return 1.0;
	CFTypeRef attachment = CVBufferCopyAttachment(pixels, kCVImageBufferPixelAspectRatioKey, nullptr);
	if (!attachment) return 1.0;
	double ratio = 1.0;
	if (CFGetTypeID(attachment) == CFDictionaryGetTypeID()) {
		CFDictionaryRef par = static_cast<CFDictionaryRef>(attachment);
		CFNumberRef hNum = static_cast<CFNumberRef>(
			CFDictionaryGetValue(par, kCVImageBufferPixelAspectRatioHorizontalSpacingKey));
		CFNumberRef vNum = static_cast<CFNumberRef>(
			CFDictionaryGetValue(par, kCVImageBufferPixelAspectRatioVerticalSpacingKey));
		double h = 0.0, v = 0.0;
		if (hNum && vNum &&
			CFNumberGetValue(hNum, kCFNumberDoubleType, &h) &&
			CFNumberGetValue(vNum, kCFNumberDoubleType, &v) &&
			h > 0.0 && v > 0.0) {
			const double candidate = h / v;
			if (std::isfinite(candidate) && candidate > 0.1 && candidate < 10.0) ratio = candidate;
		}
	}
	CFRelease(attachment);
	return ratio;
}

std::vector<camera::ModeCandidate> collectCandidates(AVCaptureDevice* device) {
	std::vector<camera::ModeCandidate> list;
	NSArray<AVCaptureDeviceFormat*>* formats = device.formats;
	for (NSUInteger fi = 0; fi < formats.count; ++fi) {
		AVCaptureDeviceFormat* format = formats[fi];
		CMFormatDescriptionRef desc = format.formatDescription;
		if (!desc) continue;
		const bool isVideo = CMFormatDescriptionGetMediaType(desc) == kCMMediaType_Video;
		const auto dims = CMVideoFormatDescriptionGetDimensions(desc);
		if (dims.width <= 0 || dims.height <= 0) continue;
		const uint32_t subType = CMFormatDescriptionGetMediaSubType(desc);
		bool progressive = true;
		CFTypeRef fieldCount = CMFormatDescriptionGetExtension(desc, kCMFormatDescriptionExtension_FieldCount);
		if (fieldCount && CFGetTypeID(fieldCount) == CFNumberGetTypeID()) {
			int fields = 1;
			if (CFNumberGetValue(static_cast<CFNumberRef>(fieldCount), kCFNumberIntType, &fields) && fields > 1)
				progressive = false;
		}
		NSArray<AVFrameRateRange*>* ranges = format.videoSupportedFrameRateRanges;
		for (NSUInteger ri = 0; ri < ranges.count; ++ri) {
			AVFrameRateRange* range = ranges[ri];
			list.push_back({dims.width, dims.height, range.minFrameRate, range.maxFrameRate,
				subType, progressive, isVideo, static_cast<int>(fi), static_cast<int>(ri)});
		}
	}
	return list;
}

void publishCatalog(StatusWriter& writer, AVCaptureDeviceDiscoverySession* discovery) {
	AVCaptureDevice* preferred = nil;
	const auto devices = availableDevices(discovery, &preferred);
	NSMutableArray* entries = [NSMutableArray arrayWithCapacity:devices.count];
	for (AVCaptureDevice* device in devices) {
		[entries addObject:@{@"id": device.uniqueID, @"name": device.localizedName ?: device.uniqueID,
			@"suspended": @(device.isSuspended), @"60fps": @(supportsRate(device, 60.0)),
			@"25fps": @(supportsRate(device, 25.0)), @"50fps": @(supportsRate(device, 50.0))}];
	}
	writer.write(@{@"devices": entries, @"default": preferred.uniqueID ?: @"",
		@"permission": permissionName([AVCaptureDevice authorizationStatusForMediaType:AVMediaTypeVideo]),
		@"pid": @(getpid()), @"ppid": @(getppid())});
}

bool sameFormat(camera::Format a, camera::Format b) {
	return a.width == b.width && a.height == b.height && a.rate == b.rate;
}

} // namespace

@interface CameraCapture : NSObject <AVCaptureVideoDataOutputSampleBufferDelegate>
- (instancetype)initWithOptions:(const Options&)options;
- (void)update:(camera::Format)request;
- (void)shutdownWithCompletion:(void (^)(void))completion;
@end

@implementation CameraCapture {
	NSString* directory;
	NSString* cameraId;
	NSString* serverName;
	StatusWriter* statusWriter;
	dispatch_queue_t sessionQueue;
	dispatch_queue_t frameQueue;
	std::atomic<bool> pending;
	std::atomic<bool> stopping;
	// Session-queue owned state
	AVCaptureDeviceDiscoverySession* discovery;
	AVCaptureDevice* device;
	AVCaptureSession* session;
	AVCaptureConnection* connection;
	id rotation;
	id<NSObject> activity;
	camera::Format currentRequest;
	std::vector<camera::RankedMode> candidates;
	size_t candidateIndex;
	bool candidatesExhausted;
	double sessionStartedAt;
	double retryAt;
	bool asked;
	int permissionLock;
	int actualWidth;
	int actualHeight;
	double actualRate;
	double formatPixelAspect;
	// Frame-queue owned state
	AVCaptureConnection* frameConnection;
	Publisher publisher;
	VTPixelTransferSessionRef pixelTransfer;
	CVPixelBufferRef converted;
	std::vector<unsigned char> rgba;
	// Shared atomic diagnostics
	std::atomic<uint64_t> framesPublished;
	std::atomic<uint64_t> conversionFailures;
	std::atomic<double> samplePixelAspect;
}

- (instancetype)initWithOptions:(const Options&)options {
	if (!(self = [super init])) return nil;
	directory = options.directory;
	cameraId = options.id;
	statusWriter = new StatusWriter(directory);
	permissionLock = -1;
	sessionQueue = dispatch_queue_create("org.videoresearchunit.camera.session", DISPATCH_QUEUE_SERIAL);
	frameQueue = dispatch_queue_create("org.videoresearchunit.camera.frame", DISPATCH_QUEUE_SERIAL);
	pending.store(false);
	stopping.store(false);
	framesPublished.store(0);
	conversionFailures.store(0);
	samplePixelAspect.store(1.0);
	formatPixelAspect = 1.0;
	const auto name = captureServerName(directory, cameraId);
	serverName = ns(name);
	publisher.setName(name);
	return self;
}

- (void)dealloc {
	delete statusWriter;
}

- (void)endActivity {
	if (activity) {
		[NSProcessInfo.processInfo endActivity:activity];
		activity = nil;
	}
}

- (void)beginActivity {
	if (!activity) {
		activity = [NSProcessInfo.processInfo
			beginActivityWithOptions:(NSActivityUserInitiatedAllowingIdleSystemSleep | NSActivityLatencyCritical)
							  reason:@"Capturing and publishing live camera frames for Video Research Unit"];
	}
}

- (void)writeStatus:(NSString*)state permission:(NSString*)permission includeServer:(BOOL)includeServer {
	NSMutableDictionary* payload = [NSMutableDictionary dictionaryWithDictionary:@{
		@"state": state,
		@"permission": permission,
		@"server": includeServer ? serverName : @"",
		@"pid": @(getpid()),
		@"ppid": @(getppid()),
		@"conversionFailures": @(conversionFailures.load(std::memory_order_relaxed)),
	}];
	if (includeServer) {
		NSDictionary* desc = publisher.serverDescription();
		if (desc) payload[@"serverDescription"] = desc;
		if (actualWidth > 0 && actualHeight > 0) {
			payload[@"width"] = @(actualWidth);
			payload[@"height"] = @(actualHeight);
		}
		if (actualRate > 0.0) payload[@"rate"] = @(actualRate);
		const double par = samplePixelAspect.load(std::memory_order_relaxed);
		const double effectivePar = (par > 0.1 && par < 10.0 && std::abs(par - 1.0) > 1e-4) ? par : formatPixelAspect;
		payload[@"pixelAspect"] = @(effectivePar);
	}
	statusWriter->write(payload);
}

// Always runs on sessionQueue. Stops the session first, then drains frameQueue
// synchronously before tearing down publisher and conversion buffers.
- (void)stopCapture {
	if (session) {
		@try {
			[session stopRunning];
		}
		@catch (NSException*) {}
	}
	dispatch_sync(frameQueue, ^{
		self->frameConnection = nil;
		self->publisher.stop();
		if (self->pixelTransfer) {
			VTPixelTransferSessionInvalidate(self->pixelTransfer);
			CFRelease(self->pixelTransfer);
			self->pixelTransfer = nullptr;
		}
		if (self->converted) {
			CVPixelBufferRelease(self->converted);
			self->converted = nullptr;
		}
		self->rgba.clear();
	});
	session = nil;
	device = nil;
	connection = nil;
	rotation = nil;
	actualWidth = 0;
	actualHeight = 0;
	actualRate = 0.0;
	formatPixelAspect = 1.0;
	framesPublished.store(0, std::memory_order_relaxed);
	conversionFailures.store(0, std::memory_order_relaxed);
	samplePixelAspect.store(1.0, std::memory_order_relaxed);
	[self endActivity];
}

- (void)shutdownWithCompletion:(void (^)(void))completion {
	stopping.store(true, std::memory_order_release);
	dispatch_async(sessionQueue, ^{
		@autoreleasepool {
			[self stopCapture];
			if (self->permissionLock >= 0) {
				close(self->permissionLock);
				self->permissionLock = -1;
			}
			if (completion) completion();
		}
	});
}

- (void)orient {
	if (@available(macOS 14, *)) {
		if (!connection || !rotation) return;
		@try {
			const CGFloat angle = [(AVCaptureDeviceRotationCoordinator*)rotation videoRotationAngleForHorizonLevelCapture];
			if ([connection isVideoRotationAngleSupported:angle] && connection.videoRotationAngle != angle)
				connection.videoRotationAngle = angle;
		}
		@catch (NSException*) {}
	}
}

- (void)readActualModeFrom:(AVCaptureDevice*)selected {
	actualWidth = 0;
	actualHeight = 0;
	actualRate = 0.0;
	formatPixelAspect = 1.0;
	AVCaptureDeviceFormat* active = selected.activeFormat;
	if (active && active.formatDescription) {
		const auto dims = CMVideoFormatDescriptionGetDimensions(active.formatDescription);
		if (dims.width > 0 && dims.height > 0) {
			actualWidth = dims.width;
			actualHeight = dims.height;
		}
		formatPixelAspect = pixelAspectFromFormatDescription(active.formatDescription);
	}
	CMTime dur = selected.activeVideoMinFrameDuration;
	if (!CMTIME_IS_VALID(dur) || dur.value <= 0 || dur.timescale <= 0)
		dur = selected.activeVideoMaxFrameDuration;
	if (CMTIME_IS_VALID(dur) && dur.value > 0 && dur.timescale > 0) {
		actualRate = static_cast<double>(dur.timescale) / static_cast<double>(dur.value);
	}
	else if (active && active.videoSupportedFrameRateRanges.count > 0) {
		actualRate = active.videoSupportedFrameRateRanges.firstObject.maxFrameRate;
	}
}

- (BOOL)start:(AVCaptureDevice*)selected ranked:(const camera::RankedMode*)mode useDefault:(BOOL)useDefault {
	@try {
		NSError* inputError = nil;
		AVCaptureDeviceInput* input = [AVCaptureDeviceInput deviceInputWithDevice:selected error:&inputError];
		if (!input) return NO;

		AVCaptureSession* candidate = [[AVCaptureSession alloc] init];
		AVCaptureVideoDataOutput* output = [[AVCaptureVideoDataOutput alloc] init];
		output.alwaysDiscardsLateVideoFrames = YES;
		[output setSampleBufferDelegate:self queue:frameQueue];

		[candidate beginConfiguration];
		if (![candidate canAddInput:input] || ![candidate canAddOutput:output]) {
			[candidate commitConfiguration];
			return NO;
		}
		[candidate addInput:input];
		[candidate addOutput:output];
		if (!useDefault && [output.availableVideoCVPixelFormatTypes containsObject:@(kCVPixelFormatType_32BGRA)]) {
			output.videoSettings = @{(id)kCVPixelBufferPixelFormatTypeKey: @(kCVPixelFormatType_32BGRA)};
		}

		AVCaptureConnection* videoConnection = [output connectionWithMediaType:AVMediaTypeVideo];
		if (!videoConnection || !videoConnection.isEnabled) {
			[candidate commitConfiguration];
			return NO;
		}
		if (videoConnection.isVideoMirroringSupported) {
			videoConnection.automaticallyAdjustsVideoMirroring = NO;
			videoConnection.videoMirrored = NO;
		}
		connection = videoConnection;
		if (@available(macOS 14, *)) {
			rotation = [[AVCaptureDeviceRotationCoordinator alloc] initWithDevice:selected previewLayer:nil];
			[self orient];
		}

		AVCaptureDeviceFormat* chosenFormat = nil;
		CMTime chosenDuration = kCMTimeInvalid;
		if (!useDefault && mode) {
			NSArray<AVCaptureDeviceFormat*>* formats = selected.formats;
			if (mode->candidate.formatIndex >= 0 &&
				static_cast<NSUInteger>(mode->candidate.formatIndex) < formats.count) {
				chosenFormat = formats[static_cast<NSUInteger>(mode->candidate.formatIndex)];
				NSArray<AVFrameRateRange*>* ranges = chosenFormat.videoSupportedFrameRateRanges;
				if (mode->candidate.rangeIndex >= 0 &&
					static_cast<NSUInteger>(mode->candidate.rangeIndex) < ranges.count) {
					AVFrameRateRange* range = ranges[static_cast<NSUInteger>(mode->candidate.rangeIndex)];
					if (std::abs(mode->clampedRate - range.minFrameRate) < 1e-6)
						chosenDuration = range.maxFrameDuration;
					else if (std::abs(mode->clampedRate - range.maxFrameRate) < 1e-6)
						chosenDuration = range.minFrameDuration;
					else if (mode->clampedRate > 0.0)
						chosenDuration = CMTimeMake(1, static_cast<int32_t>(std::lround(mode->clampedRate)));
				}
			}
		}

		// Publish the active connection to frameQueue before starting the session.
		dispatch_sync(frameQueue, ^{
			self->frameConnection = videoConnection;
			self->framesPublished.store(0, std::memory_order_relaxed);
			self->conversionFailures.store(0, std::memory_order_relaxed);
			self->samplePixelAspect.store(1.0, std::memory_order_relaxed);
		});

		// Hold the device configuration lock across commitConfiguration and startRunning
		// so the session does not overwrite the chosen activeFormat and frame durations.
		BOOL locked = NO;
		@try {
			if (chosenFormat) {
				locked = [selected lockForConfiguration:nil];
				if (locked) {
					selected.activeFormat = chosenFormat;
					if (CMTIME_IS_VALID(chosenDuration) && chosenDuration.value > 0 && chosenDuration.timescale > 0) {
						@try {
							const CMTime currentMax = selected.activeVideoMaxFrameDuration;
							if (CMTIME_IS_VALID(currentMax) && CMTimeCompare(chosenDuration, currentMax) > 0) {
								selected.activeVideoMaxFrameDuration = chosenDuration;
								selected.activeVideoMinFrameDuration = chosenDuration;
							}
							else {
								selected.activeVideoMinFrameDuration = chosenDuration;
								selected.activeVideoMaxFrameDuration = chosenDuration;
							}
						}
						@catch (NSException*) {
							// Fall back to the format's default frame rate.
							@try {
								selected.activeVideoMinFrameDuration = kCMTimeInvalid;
								selected.activeVideoMaxFrameDuration = kCMTimeInvalid;
							}
							@catch (NSException*) {}
						}
					}
				}
			}
			[candidate commitConfiguration];
			[candidate startRunning];
		}
		@finally {
			if (locked) [selected unlockForConfiguration];
		}

		if (!candidate.isRunning || !videoConnection.isEnabled || !videoConnection.isActive) {
			device = selected;
			session = candidate;
			[self stopCapture];
			return NO;
		}
		device = selected;
		session = candidate;
		sessionStartedAt = camera::wire::now();
		[self readActualModeFrom:selected];
		[self beginActivity];
		return YES;
	}
	@catch (NSException*) {
		[self stopCapture];
		return NO;
	}
}

- (void)buildCandidatesFor:(AVCaptureDevice*)selected request:(camera::Format)request {
	candidates.clear();
	candidateIndex = 0;
	candidatesExhausted = false;
	const auto all = camera::rankModes(collectCandidates(selected), request);
	std::set<int> seenFormats;
	for (const auto& entry : all) {
		if (seenFormats.insert(entry.candidate.formatIndex).second) {
			candidates.push_back(entry);
			if (candidates.size() >= 6) break;
		}
	}
}

- (void)poll:(camera::Format)request {
	if (stopping.load(std::memory_order_acquire)) return;
	const auto state = [AVCaptureDevice authorizationStatusForMediaType:AVMediaTypeVideo];
	if (!discovery) discovery = [AVCaptureDeviceDiscoverySession discoverySessionWithDeviceTypes:discoveryTypes()
		mediaType:nil position:AVCaptureDevicePositionUnspecified];

	AVCaptureDevice* selected = [AVCaptureDevice deviceWithUniqueID:cameraId];
	if (!selected.isConnected) {
		selected = nil;
		for (AVCaptureDevice* entry in availableDevices(discovery))
			if ([entry.uniqueID isEqualToString:cameraId]) { selected = entry; break; }
	}
	NSString* permission = permissionName(state);
	if (!selected || selected.isSuspended || state != AVAuthorizationStatusAuthorized) {
		if (session) [self stopCapture];
		candidates.clear();
		candidateIndex = 0;
		candidatesExhausted = false;
		[self writeStatus:(selected ? @"waiting" : @"missing") permission:permission includeServer:NO];
		if (selected && !selected.isSuspended && state == AVAuthorizationStatusNotDetermined && !asked) {
			permissionLock = lockFile(camera::wire::path(directory.stringByDeletingLastPathComponent, @"permission.lock"));
			if (permissionLock >= 0) {
				const auto latest = [AVCaptureDevice authorizationStatusForMediaType:AVMediaTypeVideo];
				if (latest == AVAuthorizationStatusNotDetermined) {
					asked = true;
					[AVCaptureDevice requestAccessForMediaType:AVMediaTypeVideo completionHandler:^(BOOL) {
						dispatch_async(self->sessionQueue, ^{
							if (self->permissionLock >= 0) {
								close(self->permissionLock);
								self->permissionLock = -1;
							}
						});
					}];
				}
				else {
					close(permissionLock);
					permissionLock = -1;
				}
			}
		}
		return;
	}

	const double now = camera::wire::now();
	const bool requestChanged = !sameFormat(currentRequest, request);
	if (requestChanged || device != selected) {
		if (session) [self stopCapture];
		currentRequest = request;
		[self buildCandidatesFor:selected request:request];
		retryAt = 0.0;
	}

	// If a running session never delivers a usable frame within a bounded time,
	// advance to the next candidate mode and finally the device's default settings.
	if (session) {
		const uint64_t published = framesPublished.load(std::memory_order_acquire);
		const uint64_t failures = conversionFailures.load(std::memory_order_relaxed);
		if (!session.isRunning) {
			[self stopCapture];
			retryAt = now + 0.5;
		}
		else if (published == 0 && (now - sessionStartedAt >= 3.0 || failures >= 15)) {
			[self stopCapture];
			++candidateIndex;
			retryAt = now;
		}
	}

	if (!session && !candidatesExhausted && now >= retryAt) {
		// Candidate indices 0..candidates.size()-1 try ranked modes; index == candidates.size()
		// tries the device's default settings; beyond that all attempts have failed.
		while (candidateIndex <= candidates.size()) {
			const bool useDefault = candidateIndex == candidates.size();
			const camera::RankedMode* ranked = useDefault ? nullptr : &candidates[candidateIndex];
			if ([self start:selected ranked:ranked useDefault:useDefault]) break;
			++candidateIndex;
		}
		if (!session && candidateIndex > candidates.size()) {
			candidatesExhausted = true;
		}
		retryAt = now + 1.0;
	}

	if (session) [self orient];
	const bool ready = session && framesPublished.load(std::memory_order_acquire) > 0 &&
		publisher.serverDescription() != nil;
	NSString* statusString = ready ? @"ready" : candidatesExhausted ? @"no-picture" : @"waiting";
	[self writeStatus:statusString permission:permission includeServer:ready];
}

- (void)update:(camera::Format)request {
	if (stopping.load(std::memory_order_acquire)) return;
	if (pending.exchange(true)) return;
	dispatch_async(sessionQueue, ^{
		@autoreleasepool {
			[self poll:request];
			self->pending.store(false);
		}
	});
}

// Runs exclusively on frameQueue.
- (CVPixelBufferRef)bgraBuffer:(CVPixelBufferRef)source {
	if (CVPixelBufferGetPixelFormatType(source) == kCVPixelFormatType_32BGRA) return source;
	const size_t width = CVPixelBufferGetWidth(source), height = CVPixelBufferGetHeight(source);
	if (!width || !height || width > 16384 || height > 16384) return nullptr;
	if (!pixelTransfer && VTPixelTransferSessionCreate(nullptr, &pixelTransfer) != noErr) return nullptr;
	if (converted && (CVPixelBufferGetWidth(converted) != width || CVPixelBufferGetHeight(converted) != height)) {
		CVPixelBufferRelease(converted);
		converted = nullptr;
	}
	if (!converted && CVPixelBufferCreate(nullptr, width, height, kCVPixelFormatType_32BGRA,
			(__bridge CFDictionaryRef)@{(id)kCVPixelBufferIOSurfacePropertiesKey: @{}}, &converted) != kCVReturnSuccess)
		return nullptr;
	return VTPixelTransferSessionTransferImage(pixelTransfer, source, converted) == noErr ? converted : nullptr;
}

// Runs exclusively on frameQueue.
- (void)captureOutput:(AVCaptureOutput*)output didOutputSampleBuffer:(CMSampleBufferRef)sample
	   fromConnection:(AVCaptureConnection*)sender {
	if (sender != frameConnection || stopping.load(std::memory_order_acquire)) return;
	CVPixelBufferRef source = CMSampleBufferGetImageBuffer(sample);
	if (!source) {
		conversionFailures.fetch_add(1, std::memory_order_relaxed);
		return;
	}
	double par = pixelAspectFromPixelBuffer(source);
	if (std::abs(par - 1.0) <= 1e-4) {
		par = pixelAspectFromFormatDescription(CMSampleBufferGetFormatDescription(sample));
	}
	CVPixelBufferRef pixels = [self bgraBuffer:source];
	if (!pixels || CVPixelBufferLockBaseAddress(pixels, kCVPixelBufferLock_ReadOnly) != kCVReturnSuccess) {
		conversionFailures.fetch_add(1, std::memory_order_relaxed);
		return;
	}
	const size_t width = CVPixelBufferGetWidth(pixels), height = CVPixelBufferGetHeight(pixels);
	const size_t stride = CVPixelBufferGetBytesPerRow(pixels);
	const auto* base = static_cast<const unsigned char*>(CVPixelBufferGetBaseAddress(pixels));
	if (base && width && height && width <= 16384 && height <= 16384 && stride >= width * 4) {
		rgba.resize(width * height * 4);
		for (size_t y = 0; y < height; ++y) {
			const auto* row = base + y * stride;
			auto* dst = rgba.data() + y * width * 4;
			for (size_t x = 0; x < width; ++x) {
				dst[x * 4] = row[x * 4 + 2];
				dst[x * 4 + 1] = row[x * 4 + 1];
				dst[x * 4 + 2] = row[x * 4];
				dst[x * 4 + 3] = 255;
			}
		}
	}
	else {
		rgba.clear();
	}
	CVPixelBufferUnlockBaseAddress(pixels, kCVPixelBufferLock_ReadOnly);
	if (!rgba.empty() && publisher.publish(rgba.data(), static_cast<int>(width), static_cast<int>(height))) {
		samplePixelAspect.store(par, std::memory_order_relaxed);
		framesPublished.fetch_add(1, std::memory_order_release);
	}
	else {
		conversionFailures.fetch_add(1, std::memory_order_relaxed);
	}
}

@end

namespace {

struct PatternState {
	std::unique_ptr<Publisher> publisher;
	std::unique_ptr<StatusWriter> writer;
	std::vector<unsigned char> rgba;
	__strong NSTimer* timer = nil;
	__strong id<NSObject> activity = nil;
	__strong NSNumber* responsiblePid = nil;
	std::string serverName;
	unsigned tick = 0;
	double nextFrameAt = 0.0;
};

void stopPattern(PatternState& state) {
	[state.timer invalidate];
	state.timer = nil;
	if (state.publisher) state.publisher->stop();
	if (state.activity) {
		[NSProcessInfo.processInfo endActivity:state.activity];
		state.activity = nil;
	}
}

void runPattern(const Options& options, PatternState& state) {
	state.writer = std::make_unique<StatusWriter>(options.directory);
	state.responsiblePid = testPatternResponsiblePid();
	if (!options.id.length) {
		auto writeCatalog = [&state] {
			NSMutableDictionary* payload = [NSMutableDictionary dictionaryWithDictionary:@{
				@"devices": @[@{@"id": @"vru-test-camera", @"name": @"Test Pattern",
					@"suspended": @NO, @"60fps": @YES, @"25fps": @YES, @"50fps": @YES}],
				@"default": @"vru-test-camera",
				@"permission": @"granted",
				@"pid": @(getpid()),
				@"ppid": @(getppid()),
			}];
			if (state.responsiblePid) payload[@"responsiblePid"] = state.responsiblePid;
			state.writer->write(payload);
		};
		writeCatalog();
		state.timer = [NSTimer scheduledTimerWithTimeInterval:0.5 repeats:YES block:^(NSTimer*) {
			writeCatalog();
		}];
		return;
	}
	state.publisher = std::make_unique<Publisher>();
	state.serverName = captureServerName(options.directory, options.id);
	state.publisher->setName(state.serverName);
	state.activity = [NSProcessInfo.processInfo
		beginActivityWithOptions:(NSActivityUserInitiatedAllowingIdleSystemSleep | NSActivityLatencyCritical)
						  reason:@"Publishing test pattern frames for Video Research Unit"];

	const auto directory = options.directory;
	auto* statePtr = &state;
	auto publishOnce = [directory, statePtr](bool forceStatus) {
		const auto request = requestFrom(camera::wire::read(directory, @"lease.plist"));
		drawPattern(statePtr->rgba, request.width, request.height, statePtr->tick++);
		if (statePtr->publisher->publish(statePtr->rgba.data(), request.width, request.height)) {
			NSMutableDictionary* payload = [NSMutableDictionary dictionaryWithDictionary:@{
				@"state": @"ready",
				@"permission": @"granted",
				@"server": ns(statePtr->serverName),
				@"pid": @(getpid()),
				@"ppid": @(getppid()),
				@"width": @(request.width),
				@"height": @(request.height),
				@"rate": @(static_cast<double>(request.rate)),
				@"pixelAspect": @(1.0),
			}];
			if (NSDictionary* desc = statePtr->publisher->serverDescription())
				payload[@"serverDescription"] = desc;
			if (statePtr->responsiblePid) payload[@"responsiblePid"] = statePtr->responsiblePid;
			statePtr->writer->write(payload, forceStatus);
		}
	};
	publishOnce(true);
	state.timer = [NSTimer scheduledTimerWithTimeInterval:1. / 120. repeats:YES block:^(NSTimer*) {
		const double now = camera::wire::now();
		if (now < statePtr->nextFrameAt) return;
		const auto request = requestFrom(camera::wire::read(directory, @"lease.plist"));
		statePtr->nextFrameAt = now + 1. / request.rate - 0.003;
		publishOnce(false);
	}];
}

struct CatalogState {
	__strong AVCaptureDeviceDiscoverySession* discovery = nil;
	std::unique_ptr<StatusWriter> writer;
	__strong NSTimer* timer = nil;
	__strong NSMutableArray* observers = nil;
};

void stopCatalog(CatalogState& state) {
	[state.timer invalidate];
	state.timer = nil;
	for (id obs in state.observers) [NSNotificationCenter.defaultCenter removeObserver:obs];
	[state.observers removeAllObjects];
}

void runCatalog(NSString* directory, CatalogState& state) {
	state.discovery = [AVCaptureDeviceDiscoverySession discoverySessionWithDeviceTypes:discoveryTypes()
		mediaType:nil position:AVCaptureDevicePositionUnspecified];
	state.writer = std::make_unique<StatusWriter>(directory);
	state.observers = [NSMutableArray array];
	auto* statePtr = &state;
	auto update = ^{ publishCatalog(*statePtr->writer, statePtr->discovery); };
	update();
	for (NSString* event in @[AVCaptureDeviceWasConnectedNotification, AVCaptureDeviceWasDisconnectedNotification]) {
		id obs = [NSNotificationCenter.defaultCenter addObserverForName:event object:nil queue:NSOperationQueue.mainQueue
			usingBlock:^(NSNotification*) { update(); }];
		[state.observers addObject:obs];
	}
	// Availability can change without physically reconnecting a camera.
	state.timer = [NSTimer scheduledTimerWithTimeInterval:1. repeats:YES block:^(NSTimer*) { update(); }];
}

} // namespace

int main() {
	@autoreleasepool {
		Options options {};
		if (!parse(NSProcessInfo.processInfo.arguments, options) || !lease(options)) return 2;
		// A second LaunchServices instance for the same camera exits before any AVFoundation call.
		if (lockFile(camera::wire::path(options.directory, @"worker.lock")) < 0) {
			if (options.mode == camera::HelperMode::TestPattern)
				[NSFileManager.defaultManager createFileAtPath:camera::wire::path(options.directory, @"duplicate")
					contents:nil attributes:nil];
			return 0;
		}

		[NSApplication sharedApplication];
		[NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];

		CameraCapture* capture = nil;
		PatternState patternState;
		CatalogState catalogState;
		if (options.mode == camera::HelperMode::TestPattern) runPattern(options, patternState);
		else if (options.mode == camera::HelperMode::Catalog) runCatalog(options.directory, catalogState);
		else capture = [[CameraCapture alloc] initWithOptions:options];

		__block NSTimer* watchdogTimer = nil;
		auto* shuttingDown = new std::atomic<bool>(false);
		auto* patternPtr = &patternState;
		auto* catalogPtr = &catalogState;
		void (^beginShutdown)(void) = ^{
			if (shuttingDown->exchange(true)) return;
			// Fallback hard exit so a stuck driver cannot keep the helper alive indefinitely.
			dispatch_after(dispatch_time(DISPATCH_TIME_NOW, static_cast<int64_t>(1.5 * NSEC_PER_SEC)),
				dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{ _exit(0); });
			dispatch_async(dispatch_get_main_queue(), ^{
				[watchdogTimer invalidate];
				watchdogTimer = nil;
				stopPattern(*patternPtr);
				stopCatalog(*catalogPtr);
				if (capture) {
					[capture shutdownWithCompletion:^{ _exit(0); }];
				}
				else {
					_exit(0);
				}
			});
		};

		// Watch parent exit.
		dispatch_source_t parent = dispatch_source_create(DISPATCH_SOURCE_TYPE_PROC, options.parent,
			DISPATCH_PROC_EXIT, dispatch_get_global_queue(QOS_CLASS_UTILITY, 0));
		if (!parent) {
			stopPattern(patternState);
			stopCatalog(catalogState);
			return 2;
		}
		dispatch_source_set_event_handler(parent, beginShutdown);
		dispatch_activate(parent);

		// Handle SIGTERM cleanly so capture stops and the frame server retires.
		signal(SIGTERM, SIG_IGN);
		dispatch_source_t sigterm = dispatch_source_create(DISPATCH_SOURCE_TYPE_SIGNAL, SIGTERM, 0,
			dispatch_get_global_queue(QOS_CLASS_UTILITY, 0));
		if (sigterm) {
			dispatch_source_set_event_handler(sigterm, beginShutdown);
			dispatch_activate(sigterm);
		}

		if (!lease(options)) {
			beginShutdown();
		}

		watchdogTimer = [NSTimer scheduledTimerWithTimeInterval:0.2 repeats:YES block:^(NSTimer*) {
			if (shuttingDown->load(std::memory_order_acquire)) return;
			auto* request = lease(options);
			if (!request || [NSFileManager.defaultManager fileExistsAtPath:
				camera::wire::path(options.directory, @"quit")]) {
				beginShutdown();
				return;
			}
			if (capture) [capture update:requestFrom(request)];
		}];

		[NSApp run];
		dispatch_source_cancel(parent);
		if (sigterm) dispatch_source_cancel(sigterm);
	}
}
