#if defined(__APPLE__)

#include "video_player_decoder.hpp"

#import <AVFoundation/AVFoundation.h>
#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>
#import <Foundation/Foundation.h>

#include <algorithm>
#include <cmath>
#include <exception>
#include <limits>
#include <string>
#include <vector>

namespace video_player {
namespace {

// A seek starts the reader this far before the wanted time, so a frame sitting exactly on it is kept.
constexpr double kSeekSlackSeconds = 1e-4;
// readFrame() drops a frame that is earlier than the wanted time by more than this. The reader starts
// at an earlier key frame, and its first sample is the frame showing at the start of the range, with
// its time set to that start: the slack before the wanted time, give or take one timescale tick. Half
// the slack always drops that sample and always keeps a real frame sitting on the wanted time.
constexpr double kSeekDropMarginSeconds = kSeekSlackSeconds / 2.0;
// Timescale for the reader's start time. Fine enough that rounding never moves it by a visible amount.
constexpr int kSeekTimescale = 90000;

std::string stdStringFromNSString(NSString* value) {
	if (!value) {
		return std::string();
	}
	const char* utf8 = [value UTF8String];
	return utf8 ? std::string(utf8) : std::string();
}

// Readable text for an NSError. Never empty.
std::string describeError(NSError* error) {
	const std::string text = error ? stdStringFromNSString([error localizedDescription]) : std::string();
	return text.empty() ? std::string("unknown AVFoundation error") : text;
}

// The callback can finish after a timeout, so it owns the result and semaphore too.
struct TrackLoad {
	dispatch_semaphore_t ready = dispatch_semaphore_create(0);
	NSArray* tracks = nil;
	NSError* error = nil;

	~TrackLoad() {
		[tracks release];
		[error release];
		dispatch_release(ready);
	}
};

std::shared_ptr<TrackLoad> loadTracks(AVAsset* asset, AVMediaType type) {
	const auto result = std::make_shared<TrackLoad>();
	[asset loadTracksWithMediaType:type completionHandler:^(NSArray<AVAssetTrack*>* tracks, NSError* error) {
		result->tracks = [tracks retain];
		result->error = [error retain];
		dispatch_semaphore_signal(result->ready);
	}];
	if (dispatch_semaphore_wait(result->ready, dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC)) != 0) {
		return nullptr;
	}
	return result;
}

// Clockwise display rotation (0, 90, 180 or 270) from a track's preferredTransform.
// A matrix that matches none of the quarter turns counts as 0.
int rotationDegrees(const CGAffineTransform& transform) {
	// Tolerance for float noise in the matrix; the quarter-turn values are exact in practice.
	const double eps = 1e-3;
	const bool bIsZero = std::fabs(transform.b) < eps;
	const bool cIsZero = std::fabs(transform.c) < eps;
	if (transform.a > eps && transform.d > eps && bIsZero && cIsZero) {
		return 0;
	}
	if (transform.b > eps && transform.c < -eps) {
		return 90;
	}
	if (transform.a < -eps && transform.d < -eps) {
		return 180;
	}
	if (transform.b < -eps && transform.c > eps) {
		return 270;
	}
	return 0;
}

// Rounds to the nearest pixel count, then down to an even count of at least 2.
int evenPixelCount(double value) {
	const int rounded = std::max(static_cast<int>(std::round(value)), 2);
	return rounded - rounded % 2;
}

// Owns one retained CMSampleBufferRef from copyNextSampleBuffer and releases it on scope exit.
class RetainedSample {
public:
	explicit RetainedSample(CMSampleBufferRef sample) : sample_(sample) {}
	~RetainedSample() {
		if (sample_) {
			CFRelease(sample_);
		}
	}
	RetainedSample(const RetainedSample&) = delete;
	RetainedSample& operator=(const RetainedSample&) = delete;
	CMSampleBufferRef get() const {
		return sample_;
	}

private:
	CMSampleBufferRef sample_;
};

// Read-only lock on a pixel buffer that unlocks on scope exit.
class ReadOnlyPixelLock {
public:
	explicit ReadOnlyPixelLock(CVPixelBufferRef pixels)
		: pixels_(pixels), locked_(CVPixelBufferLockBaseAddress(pixels, kCVPixelBufferLock_ReadOnly) == kCVReturnSuccess) {}
	~ReadOnlyPixelLock() {
		if (locked_) {
			CVPixelBufferUnlockBaseAddress(pixels_, kCVPixelBufferLock_ReadOnly);
		}
	}
	ReadOnlyPixelLock(const ReadOnlyPixelLock&) = delete;
	ReadOnlyPixelLock& operator=(const ReadOnlyPixelLock&) = delete;
	bool locked() const {
		return locked_;
	}

private:
	CVPixelBufferRef pixels_;
	bool locked_;
};

}  // namespace

class AvFrameSource final : public FrameSource {
public:
	AvFrameSource() = default;
	~AvFrameSource() override {
		releaseResources();
	}
	AvFrameSource(const AvFrameSource&) = delete;
	AvFrameSource& operator=(const AvFrameSource&) = delete;

	bool open(const std::string& path, int maxLongSide) override {
		releaseResources();
		lastErrorText.clear();
		try {
			@try {
				if (openFile(path, maxLongSide)) {
					return true;
				}
			} @catch (NSException* exception) {
				lastErrorText = "AVFoundation exception: " + stdStringFromNSString([exception reason]);
			}
		} catch (const std::exception& error) {
			lastErrorText = std::string("decoder error: ") + error.what();
		} catch (...) {
			lastErrorText = "decoder error";
		}
		releaseResources();
		return false;
	}

	bool nextFrame(DecodedFrame& out) override {
		lastErrorText.clear();
		if (!output) {
			lastErrorText = "decoder is not open";
			return false;
		}
		try {
			@try {
				return readFrame(out);
			} @catch (NSException* exception) {
				lastErrorText = "AVFoundation exception: " + stdStringFromNSString([exception reason]);
			}
		} catch (const std::exception& error) {
			lastErrorText = std::string("decoder error: ") + error.what();
		} catch (...) {
			lastErrorText = "decoder error";
		}
		return false;
	}

	bool rewind() override {
		lastErrorText.clear();
		if (!asset || !track) {
			lastErrorText = "decoder is not open";
			return false;
		}
		try {
			@try {
				return startReading();
			} @catch (NSException* exception) {
				lastErrorText = "AVFoundation exception: " + stdStringFromNSString([exception reason]);
			}
		} catch (const std::exception& error) {
			lastErrorText = std::string("decoder error: ") + error.what();
		} catch (...) {
			lastErrorText = "decoder error";
		}
		releaseReader();
		return false;
	}

	bool seek(double seconds) override {
		lastErrorText.clear();
		if (!asset || !track) {
			lastErrorText = "decoder is not open";
			return false;
		}
		if (!std::isfinite(seconds)) {
			lastErrorText = "bad seek time";
			return false;
		}
		try {
			@try {
				if (videoEnd_ > 0.0 && seconds >= videoEnd_) {
					seconds = std::max(0.0, videoEnd_ - kSeekSlackSeconds);
				}
				return startReading(true, seconds);
			} @catch (NSException* exception) {
				lastErrorText = "AVFoundation exception: " + stdStringFromNSString([exception reason]);
			}
		} catch (const std::exception& error) {
			lastErrorText = std::string("decoder error: ") + error.what();
		} catch (...) {
			lastErrorText = "decoder error";
		}
		releaseReader();
		return false;
	}

	double videoEndSeconds() const override { return videoEnd_; }

	double durationSeconds() const override {
		return duration_;
	}

	int width() const override {
		return width_;
	}

	int height() const override {
		return height_;
	}

	std::string lastError() const override {
		return lastErrorText;
	}

	// ---- Soundtrack. Failures here never set lastErrorText: no sound is not a decode error. ----

	bool openAudio(double sampleRate) override {
		releaseAudioReader();
		audioChannels_ = 0;
		audioRate_ = sampleRate;
		if (!asset || !(sampleRate >= 1000.0)) {
			return false;
		}
		try {
			@try {
				return openAudioTrack();
			} @catch (NSException*) {
			}
		} catch (...) {
		}
		releaseAudioReader();
		audioChannels_ = 0;
		return false;
	}

	int audioChannels() const override {
		return audioChannels_;
	}

	bool seekAudio(double seconds) override {
		if (audioChannels_ == 0 || !std::isfinite(seconds)) {
			return false;
		}
		try {
			@try {
				return startAudioReading(std::max(0.0, seconds));
			} @catch (NSException*) {
			}
		} catch (...) {
		}
		releaseAudioReader();
		return false;
	}

	int readAudio(float* interleaved, int maxFrames) override {
		if (!audioOutput || audioChannels_ == 0 || maxFrames <= 0) {
			return 0;
		}
		try {
			@try {
				return readAudioFrames(interleaved, maxFrames);
			} @catch (NSException*) {
			}
		} catch (...) {
		}
		releaseAudioReader();
		return 0;
	}

private:
	// Finds the first audio track and its channel count (1, or 2 for anything wider).
	bool openAudioTrack() {
		@autoreleasepool {
			if (!audioTrack) {
				const auto loaded = loadTracks(asset, AVMediaTypeAudio);
				NSArray* audioTracks = loaded ? loaded->tracks : nil;
				if ([audioTracks count] == 0) {
					return false;
				}
				audioTrack = [[audioTracks objectAtIndex:0] retain];
				int channels = 2;
				NSArray* formats = [audioTrack formatDescriptions];
				if ([formats count] > 0) {
					const AudioStreamBasicDescription* description =
						CMAudioFormatDescriptionGetStreamBasicDescription((CMAudioFormatDescriptionRef)[formats objectAtIndex:0]);
					if (description && description->mChannelsPerFrame > 0) {
						channels = static_cast<int>(description->mChannelsPerFrame);
					}
				}
				audioNativeChannels_ = channels;
			}
			audioChannels_ = audioNativeChannels_ == 1 ? 1 : 2;
			// Not started yet: the engine seeks before it reads.
			return true;
		}
	}

	// Replaces the audio reader with one that starts at startSeconds and runs to the end of the clip.
	bool startAudioReading(double startSeconds) {
		@autoreleasepool {
			releaseAudioReader();
			NSError* error = nil;
			audioReader = [[AVAssetReader alloc] initWithAsset:asset error:&error];
			if (!audioReader) {
				return false;
			}
			NSDictionary* settings = @{
				AVFormatIDKey : @(kAudioFormatLinearPCM),
				AVLinearPCMBitDepthKey : @32,
				AVLinearPCMIsFloatKey : @YES,
				AVLinearPCMIsBigEndianKey : @NO,
				AVLinearPCMIsNonInterleaved : @NO,
				AVSampleRateKey : @(audioRate_),
				AVNumberOfChannelsKey : @(audioChannels_)
			};
			audioOutput = [[AVAssetReaderTrackOutput alloc] initWithTrack:audioTrack outputSettings:settings];
			if (!audioOutput || ![audioReader canAddOutput:audioOutput]) {
				releaseAudioReader();
				return false;
			}
			[audioReader addOutput:audioOutput];
			if (startSeconds > 0.0) {
				const CMTime from = CMTimeMakeWithSeconds(startSeconds, kSeekTimescale);
				[audioReader setTimeRange:CMTimeRangeMake(from, kCMTimePositiveInfinity)];
			}
			if (![audioReader startReading]) {
				releaseAudioReader();
				return false;
			}
			audioStartSeconds_ = startSeconds;
			audioNeedTrim_ = startSeconds > 0.0;
			audioPending_.clear();
			audioPendingPos_ = 0;
			return true;
		}
	}

	// Fills interleaved with up to maxFrames frames, pulling sample buffers from the reader as needed.
	int readAudioFrames(float* interleaved, int maxFrames) {
		const size_t channels = static_cast<size_t>(audioChannels_);
		size_t written = 0;
		const size_t wanted = static_cast<size_t>(maxFrames);
		while (written < wanted) {
			const size_t availableFrames = (audioPending_.size() - audioPendingPos_) / channels;
			if (availableFrames > 0) {
				const size_t take = std::min(availableFrames, wanted - written);
				std::copy_n(audioPending_.begin() + static_cast<std::ptrdiff_t>(audioPendingPos_), take * channels,
					interleaved + written * channels);
				audioPendingPos_ += take * channels;
				written += take;
				continue;
			}
			audioPending_.clear();
			audioPendingPos_ = 0;
			if (!pullAudioBuffer()) {
				break;
			}
		}
		return static_cast<int>(written);
	}

	// Appends the next sample buffer's float samples to audioPending_. False at the end or on error.
	bool pullAudioBuffer() {
		@autoreleasepool {
			if (!audioOutput) {
				return false;
			}
			RetainedSample sample([audioOutput copyNextSampleBuffer]);
			if (!sample.get()) {
				return false;
			}
			CMBlockBufferRef block = CMSampleBufferGetDataBuffer(sample.get());
			if (!block) {
				return true;  // an empty buffer; ask again
			}
			const size_t bytes = CMBlockBufferGetDataLength(block);
			const size_t channels = static_cast<size_t>(audioChannels_);
			const size_t frames = bytes / (sizeof(float) * channels);
			if (frames == 0) {
				return true;
			}
			audioPending_.resize(frames * channels);
			if (CMBlockBufferCopyDataBytes(block, 0, frames * channels * sizeof(float), audioPending_.data()) != kCMBlockBufferNoErr) {
				audioPending_.clear();
				return false;
			}
			if (audioNeedTrim_) {
				// The reader may hand over a buffer that starts a little before the wanted time.
				audioNeedTrim_ = false;
				const double bufferStart = CMTimeGetSeconds(CMSampleBufferGetPresentationTimeStamp(sample.get()));
				if (std::isfinite(bufferStart) && bufferStart < audioStartSeconds_) {
					const size_t skip = std::min(frames, static_cast<size_t>(std::llround((audioStartSeconds_ - bufferStart) * audioRate_)));
					audioPendingPos_ = skip * channels;
				}
			}
			return true;
		}
	}

	void releaseAudioReader() {
		audioPending_.clear();
		audioPendingPos_ = 0;
		if (audioOutput) {
			[audioOutput release];
			audioOutput = nil;
		}
		if (audioReader) {
			if ([audioReader status] == AVAssetReaderStatusReading) {
				[audioReader cancelReading];
			}
			[audioReader release];
			audioReader = nil;
		}
	}

	// Loads the asset and its first video track, then starts reading. Returns false with lastErrorText set.
	bool openFile(const std::string& path, int maxLongSide) {
		@autoreleasepool {
			NSString* filePath = [NSString stringWithUTF8String:path.c_str()];
			BOOL isDirectory = NO;
			if (!filePath || ![[NSFileManager defaultManager] fileExistsAtPath:filePath isDirectory:&isDirectory] || isDirectory) {
				lastErrorText = "file not found";
				return false;
			}

			asset = [[AVURLAsset alloc] initWithURL:[NSURL fileURLWithPath:filePath] options:nil];
			// The synchronous tracksWithMediaType: is deprecated from macOS 15, so wait on the async loader.
			const auto loaded = loadTracks(asset, AVMediaTypeVideo);
			if (!loaded || loaded->error) {
				lastErrorText = loaded ? "cannot read tracks: " + describeError(loaded->error) : "video track load timed out";
				return false;
			}
			NSArray* videoTracks = loaded->tracks;
			if ([videoTracks count] == 0) {
				lastErrorText = "no video track";
				return false;
			}
			track = [[videoTracks objectAtIndex:0] retain];

			const CGSize natural = [track naturalSize];
			const bool usable = std::isfinite(natural.width) && std::isfinite(natural.height) &&
			                    natural.width >= 1.0 && natural.height >= 1.0;
			if (!usable) {
				lastErrorText = "video track has no usable size";
				return false;
			}
			rotation = rotationDegrees([track preferredTransform]);
			const bool quarterTurn = rotation == 90 || rotation == 270;

			// Scale on the display long side and never upscale. The raw (unrotated) size is what AVFoundation outputs.
			const double displayLong = std::max(natural.width, natural.height);
			const double limit = maxLongSide > 0 ? static_cast<double>(maxLongSide) : displayLong;
			const double scale = std::min(1.0, limit / displayLong);
			rawWidth = evenPixelCount(natural.width * scale);
			rawHeight = evenPixelCount(natural.height * scale);
			width_ = quarterTurn ? rawHeight : rawWidth;
			height_ = quarterTurn ? rawWidth : rawHeight;

			const double seconds = CMTimeGetSeconds([asset duration]);
			duration_ = std::isfinite(seconds) ? seconds : 0.0;
			const double trackEnd = CMTimeGetSeconds(CMTimeRangeGetEnd([track timeRange]));
			videoEnd_ = std::isfinite(trackEnd) ? trackEnd : 0.0;
			return startReading();
		}
	}

	// Replaces any earlier reader with a new one on the same asset and track, then starts it.
	// By default the reader covers the whole clip. With fromTime it starts at startSeconds instead,
	// and readFrame() skips whatever the reader still hands over from before that time.
	bool startReading(bool fromTime = false, double startSeconds = 0.0, bool keepCoveringSample = false) {
		@autoreleasepool {
			releaseReader();
			NSError* error = nil;
			reader = [[AVAssetReader alloc] initWithAsset:asset error:&error];
			if (!reader) {
				lastErrorText = "cannot open video: " + describeError(error);
				releaseReader();
				return false;
			}
			NSDictionary* settings = @{
				(id)kCVPixelBufferPixelFormatTypeKey : @(kCVPixelFormatType_32BGRA),
				(id)kCVPixelBufferWidthKey : @(rawWidth),
				(id)kCVPixelBufferHeightKey : @(rawHeight)
			};
			output = [[AVAssetReaderTrackOutput alloc] initWithTrack:track outputSettings:settings];
			if (!output || ![reader canAddOutput:output]) {
				lastErrorText = "cannot decode video track";
				releaseReader();
				return false;
			}
			[reader addOutput:output];
			double dropBefore = -std::numeric_limits<double>::infinity();
			if (fromTime) {
				// The range can only be set before reading starts. It runs to the end of the clip.
				if (!keepCoveringSample) {
					dropBefore = startSeconds - kSeekDropMarginSeconds;
				}
				const double slack = keepCoveringSample ? 0.0 : kSeekSlackSeconds;
				const CMTime from = CMTimeMakeWithSeconds(std::max(0.0, startSeconds - slack), kSeekTimescale);
				[reader setTimeRange:CMTimeRangeMake(from, kCMTimePositiveInfinity)];
			}
			if (![reader startReading]) {
				lastErrorText = "cannot start reading: " + describeError([reader error]);
				releaseReader();
				return false;
			}
			dropBeforeSeconds_ = dropBefore;
			return true;
		}
	}

	// Reads the next sample into out. Returns false at the end of the clip (no error text) or on error.
	// After a seek, samples from before the wanted time are dropped here without copying their pixels:
	// the reader may start at an earlier key frame and hand those over first.
	bool readFrame(DecodedFrame& out) {
		for (;;) {
			@autoreleasepool {
				RetainedSample sample([output copyNextSampleBuffer]);
				if (!sample.get()) {
					if ([reader status] == AVAssetReaderStatusFailed) {
						lastErrorText = "read failed: " + describeError([reader error]);
					}
					else if (std::isfinite(dropBeforeSeconds_)) {
						// A seek within the last held frame has no later sample. Read the
						// frame covering the requested time, clipped to the new range start.
						const double target = dropBeforeSeconds_ + kSeekDropMarginSeconds;
						if (startReading(true, target, true)) {
							continue;
						}
					}
					return false;
				}
				if (std::isfinite(dropBeforeSeconds_)) {
					const double seconds = CMTimeGetSeconds(CMSampleBufferGetPresentationTimeStamp(sample.get()));
					if (std::isfinite(seconds) && seconds < dropBeforeSeconds_) {
						continue;
					}
					// The first sample that counts ends the skipping for this reader.
					dropBeforeSeconds_ = -std::numeric_limits<double>::infinity();
				}
				return convertFrame(sample.get(), out);
			}
		}
	}

	// Copies the BGRA sample into out as RGBA, applying the track rotation while copying.
	bool convertFrame(CMSampleBufferRef sample, DecodedFrame& out) {
		CVPixelBufferRef pixels = CMSampleBufferGetImageBuffer(sample);
		if (!pixels) {
			lastErrorText = "frame has no image";
			return false;
		}
		if (CVPixelBufferGetPixelFormatType(pixels) != kCVPixelFormatType_32BGRA ||
		    static_cast<int>(CVPixelBufferGetWidth(pixels)) != rawWidth ||
		    static_cast<int>(CVPixelBufferGetHeight(pixels)) != rawHeight) {
			lastErrorText = "frame size or format differs from the request";
			return false;
		}

		ReadOnlyPixelLock pixelLock(pixels);
		const unsigned char* source = static_cast<const unsigned char*>(CVPixelBufferGetBaseAddress(pixels));
		if (!pixelLock.locked() || !source) {
			lastErrorText = "cannot read frame pixels";
			return false;
		}
		const size_t stride = CVPixelBufferGetBytesPerRow(pixels);

		const int outWidth = width_;
		const int outHeight = height_;
		out.width = outWidth;
		out.height = outHeight;
		out.rgba.resize(static_cast<size_t>(outWidth) * static_cast<size_t>(outHeight) * 4);
		unsigned char* dest = out.rgba.data();
		for (int oy = 0; oy < outHeight; ++oy) {
			for (int ox = 0; ox < outWidth; ++ox) {
				// Map each display pixel back to its raw pixel for the track rotation.
				int rx = ox;
				int ry = oy;
				switch (rotation) {
					case 90:
						rx = oy;
						ry = rawHeight - 1 - ox;
						break;
					case 180:
						rx = rawWidth - 1 - ox;
						ry = rawHeight - 1 - oy;
						break;
					case 270:
						rx = rawWidth - 1 - oy;
						ry = ox;
						break;
					default:
						break;
				}
				const unsigned char* in = source + static_cast<size_t>(ry) * stride + static_cast<size_t>(rx) * 4;
				unsigned char* px = dest + (static_cast<size_t>(oy) * static_cast<size_t>(outWidth) + static_cast<size_t>(ox)) * 4;
				px[0] = in[2];  // R from BGRA
				px[1] = in[1];  // G
				px[2] = in[0];  // B
				px[3] = 255;
			}
		}

		const double seconds = CMTimeGetSeconds(CMSampleBufferGetPresentationTimeStamp(sample));
		out.presentationSeconds = std::isfinite(seconds) ? seconds : 0.0;
		const double duration = CMTimeGetSeconds(CMSampleBufferGetDuration(sample));
		out.durationSeconds = std::isfinite(duration) && duration > 0.0 ? duration : 0.0;
		if (videoEnd_ > out.presentationSeconds && out.durationSeconds > 0.0) {
			out.durationSeconds = std::min(out.durationSeconds, videoEnd_ - out.presentationSeconds);
		}
		return true;
	}

	void releaseReader() {
		dropBeforeSeconds_ = -std::numeric_limits<double>::infinity();
		if (output) {
			[output release];
			output = nil;
		}
		if (reader) {
			if ([reader status] == AVAssetReaderStatusReading) {
				[reader cancelReading];
			}
			[reader release];
			reader = nil;
		}
	}

	void releaseResources() {
		releaseReader();
		releaseAudioReader();
		if (audioTrack) {
			[audioTrack release];
			audioTrack = nil;
		}
		audioChannels_ = 0;
		audioNativeChannels_ = 0;
		if (track) {
			[track release];
			track = nil;
		}
		if (asset) {
			[asset release];
			asset = nil;
		}
		rotation = 0;
		rawWidth = 0;
		rawHeight = 0;
		width_ = 0;
		height_ = 0;
		duration_ = 0.0;
		videoEnd_ = 0.0;
	}

	AVURLAsset* asset = nil;
	AVAssetTrack* track = nil;
	AVAssetReader* reader = nil;
	AVAssetReaderTrackOutput* output = nil;
	AVAssetTrack* audioTrack = nil;
	AVAssetReader* audioReader = nil;
	AVAssetReaderTrackOutput* audioOutput = nil;
	int audioChannels_ = 0;        // what readAudio() delivers: 1 or 2
	int audioNativeChannels_ = 0;  // what the track has
	double audioRate_ = 48000.0;
	double audioStartSeconds_ = 0.0;
	bool audioNeedTrim_ = false;
	std::vector<float> audioPending_;
	size_t audioPendingPos_ = 0;
	// After a seek: samples earlier than this are skipped. -infinity when the reader covers the whole clip.
	double dropBeforeSeconds_ = -std::numeric_limits<double>::infinity();
	int rotation = 0;  // degrees clockwise: 0, 90, 180 or 270
	int rawWidth = 0;  // decoded (unrotated) size requested from AVFoundation
	int rawHeight = 0;
	int width_ = 0;    // display size
	int height_ = 0;
	double duration_ = 0.0;
	double videoEnd_ = 0.0;
	std::string lastErrorText;
};

bool platformSupportsPlayback() {
	return true;
}

std::unique_ptr<FrameSource> createFrameSource() {
	return std::make_unique<AvFrameSource>();
}

}  // namespace video_player

#endif  // defined(__APPLE__)
