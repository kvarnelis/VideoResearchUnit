#pragma once

#include "video_engine.hpp"
#include "coordinate_math.hpp"
#include "video_arithmetic_math.hpp"
#include "color_components_math.hpp"
#include "matrix_mixer_math.hpp"
#include "chroma_keyer_math.hpp"
#include "band_separator_math.hpp"
#include "texture_math.hpp"
#include "video_router_math.hpp"
#include "video_filter_math.hpp"
#include "video_logic_math.hpp"
#include "waveform_sampler_math.hpp"

#include <array>
#include <atomic>
#include <mutex>

// Video bus model (see docs/architecture.md, "Video bus model"):
//
// - Every module instance that has a video output owns one bus id in 1..kVideoBusCount,
//   claimed with VideoBusOwner when the module is constructed and released when it is destroyed.
//   Extra outputs can claim their own tap ids on connection.
// - The output cable carries that id as its voltage (id 1 = 1 V, id 2 = 2 V, ...). Consumers
//   convert the voltage back with videoBusIdFromVoltage(). A voltage that is not a bus id
//   (0 V, or above the bus count) resolves to 0, which means "no bus".
// - Each bus holds one graph node. The owning module publishes the node from the audio thread
//   once per sample. Readers on the UI thread take a consistent copy of the whole node
//   (seqlock). One writer per bus id.
// - Unpatched processor inputs read bus 1 (legacy default). Unpatched Bus Mixer B and MAT
//   inputs mean "absent" and are not bus 1.

constexpr int kVideoBusCount = 64;
constexpr int kMaxSignalOutputs = 8;

enum class VideoBusNodeType : int {
	Empty = 0,
	Generator = 1,
	DeflectionYoke = 2,
	LineField = 3,
	ExternalFrame = 4,
	ScopeTrace = 5,
	ColorLab = 6,
	Keyer = 7,
	BusMixer = 8,
	WaveShaper = 9,
	FreezeFrame = 10,
	ScanProcessor = 11,
	Colorizer = 12,
	Ramps = 13,
	Feedback = 14,
	Rotator = 15,
	Shapes = 16,
	VideoMixer = 17,
	Focus = 18,
	FrameDelay = 19,
	Raster = 20,
	LayeredColorizer = 21,
	OutputTap = 22,
	CoordinateProcessor = 23,
	VideoArithmetic = 24,
	ColorComponents = 25,
	MatrixMixer = 26,
	ChromaKeyer = 27,
	BandSeparator = 28,
	TextureGenerator = 29,
	VideoRouter = 30,
	VideoFilter = 31,
	VideoLogic = 32,
	WaveformSampler = 33,
};

struct OutputTapParams { int index = 0; };

// Snapshot of a bus. The seqlock carries only the active parameter block and its routing.
// Keep this type standard-layout and trivially copyable, and register new blocks in payloadFor().
struct VideoBusNode {
	VideoBusNodeType type = VideoBusNodeType::Empty;
	VideoParams generator;
	int sourceBusId = 0;
	DeflectionYokeParams deflectionYoke;
	LineFieldParams lineField;
	int externalFrameId = 0;
	int scopeTraceSlotId = 0;
	ScopeTraceParams scopeTrace;
	ColorLabParams colorLab;
	KeyerParams keyer;
	BusMixerParams busMixer;
	WaveShaperParams waveShaper;
	FreezeFrameParams freezeFrame;
	ScanProcessorParams scanProcessor;
	ColorizerParams colorizer;
	RampsParams ramps;
	FeedbackParams feedback;
	RotatorParams rotator;
	ShapesParams shapes;
	VideoMixerParams videoMixer;
	FocusParams focus;
	FrameDelayParams frameDelay;
	RasterParams raster;
	LayeredColorizerParams layeredColorizer;
	OutputTapParams outputTap;
	CoordinateParams coordinate;
	VideoArithmeticParams arithmetic;
	ColorComponentsParams colorComponents;
	MatrixMixerParams matrixMixer;
	ChromaKeyerParams chromaKeyer;
	BandSeparatorParams bandSeparator;
	TextureParams texture;
	VideoRouterParams router;
	VideoFilterParams filter;
	VideoLogicParams videoLogic;
	WaveformSamplerParams waveformSampler;
	uint64_t incarnation = 0;
	uint64_t tapOwnerIncarnation = 0;
};

// Publishing (audio thread, owner of busId only). Each call replaces the whole node.
void videoBusPublish(int busId, const VideoParams& params);
void videoBusPublishDeflectionYoke(int busId, int sourceBusId, const DeflectionYokeParams& params);
void videoBusPublishLineField(int busId, int sourceBusId, const LineFieldParams& params);
void videoBusPublishExternalFrame(int busId, int externalFrameId);
void videoBusPublishScopeTrace(int busId, int scopeTraceSlotId, const ScopeTraceParams& params);
void videoBusPublishColorLab(int busId, int sourceBusId, const ColorLabParams& params);
void videoBusPublishKeyer(int busId, int sourceBusId, const KeyerParams& params);
// busB or matteBus of 0 means "absent".
void videoBusPublishBusMixer(int busId, int sourceBusId, const BusMixerParams& params);
void videoBusPublishWaveShaper(int busId, int sourceBusId, const WaveShaperParams& params);
void videoBusPublishFreezeFrame(int busId, int sourceBusId, const FreezeFrameParams& params);
void videoBusPublishScanProcessor(int busId, int sourceBusId, const ScanProcessorParams& params);
void videoBusClear(int busId);

// Reading (any thread). Returns a consistent snapshot. False when the bus is empty.
bool videoBusRead(int busId, VideoParams& params);
// False when the bus is empty. With `contended`, a false that came only from the writer interrupting
// every attempt (not from an empty bus) sets *contended, so a caller can keep its last picture.
bool videoBusReadNode(int busId, VideoBusNode& node, bool* contended = nullptr);
bool videoBusIsActive(int busId);
// A slot's identity changes on claim and release, and when its tap is cleared or repointed.
uint64_t videoBusIncarnation(int busId);

// Bus id allocation (UI/construction thread only).
// Claims preferredId when free, else the lowest free id. Returns 0 when all buses are in use.
int videoBusAllocate(int preferredId = 0);
// Clears the bus and makes its id available again.
void videoBusRelease(int busId);

// Voltage <-> bus id. Returns 0 when the voltage is not a valid bus id.
int videoBusIdFromVoltage(float voltage);

// Voltage a pass-through (THRU) output carries: the input's token when patched, 0 V (no bus) when not.
inline float videoThruVoltage(bool connected, float inputVoltage) {
	return connected ? inputVoltage : 0.f;
}

class VideoOutputTaps;

// Owns the bus id of one module instance for the lifetime of the module.
class VideoBusOwner {
public:
	VideoBusOwner();
	~VideoBusOwner();
	VideoBusOwner(const VideoBusOwner&) = delete;
	VideoBusOwner& operator=(const VideoBusOwner&) = delete;

	int id() const {
		return busId.load(std::memory_order_relaxed);
	}
	float voltage() const {
		return static_cast<float>(id());
	}
	// Used on patch load. Takes preferredId when it is free; otherwise keeps a fresh free id.
	void claimPreferred(int preferredId, VideoOutputTaps* taps = nullptr);
	// Retry allocation on the UI thread when all slots were occupied at construction.
	void claimIfMissing();

	// Audio-thread retry for an owner with no bus. Slot acquisition never waits.
	void tryClaimIfMissing();

private:
	static_assert(std::atomic<int>::is_always_lock_free);
	// Patch serialization can read the id while an audio callback first claims it.
	std::atomic<int> busId {0};
	std::mutex claimMutex;
};

void videoBusPublishColorizer(int busId, int sourceBusId, const ColorizerParams& params);
void videoBusPublishLayeredColorizer(int busId, int singleSourceBusId, const LayeredColorizerParams& params);
void videoBusPublishRamps(int busId, const RampsParams& params);
void videoBusPublishFeedback(int busId, int sourceBusId, const FeedbackParams& params);
void videoBusPublishRotator(int busId, int sourceBusId, const RotatorParams& params);
void videoBusPublishShapes(int busId, const ShapesParams& params);
// The Video Mixer reads its four pictures, pattern, key and matte buses from the params (0 = absent).
void videoBusPublishVideoMixer(int busId, const VideoMixerParams& params, int singleSourceBusId = 0);
void videoBusPublishFocus(int busId, int sourceBusId, const FocusParams& params);
// A delay is a leaf for the renderer's walk: its picture comes from the ring, so a loop through it is not a cycle.
void videoBusPublishFrameDelay(int busId, int sourceBusId, const FrameDelayParams& params);
// Dormant processors remain empty to renderers, but record explicitly patched inputs for mixer startup.
void videoBusPublishWaitingFrameDelay(int busId, int sourceBusId);
bool videoBusIsWaitingFrameDelay(int busId, int sourceBusId);
void videoBusPublishWaitingFeedback(int busId, int sourceBusId);
void videoBusPublishWaitingYoke(int busId, int sourceBusId);
void videoBusPublishWaitingProcessor(int busId, int sourceBusId);
// A cold return can follow single-source processors back to the mixer if it includes a Frame Delay.
bool videoBusIsWaitingDelayedReturn(int returnBusId, int mixerBusId);
// Raster (VRU-29): a source with no bus input; its picture comes from the signal ring named in the params.
void videoBusPublishRaster(int busId, const RasterParams& params);

void videoBusPublishOutputTap(int busId, int ownerBusId, const OutputTapParams& params);
void videoBusPublishCoordinate(int busId, const CoordinateParams& params);
void videoBusPublishArithmetic(int busId, const VideoArithmeticParams& params);
void videoBusPublishColorComponents(int busId, const ColorComponentsParams& params);
void videoBusPublishMatrixMixer(int busId, const MatrixMixerParams& params);
void videoBusPublishChromaKeyer(int busId, const ChromaKeyerParams& params);
void videoBusPublishBandSeparator(int busId, const BandSeparatorParams& params);
void videoBusPublishTexture(int busId, const TextureParams& params);
void videoBusPublishRouter(int busId, const VideoRouterParams& params);
void videoBusPublishFilter(int busId, const VideoFilterParams& params);
void videoBusPublishVideoLogic(int busId, const VideoLogicParams& params);
void videoBusPublishWaveformSampler(int busId, const WaveformSamplerParams& params);

// Declare after the VideoBusOwner so its taps are released before the owner.
class VideoOutputTaps {
public:
	VideoOutputTaps() = default;
	~VideoOutputTaps();
	VideoOutputTaps(const VideoOutputTaps&) = delete;
	VideoOutputTaps& operator=(const VideoOutputTaps&) = delete;

	float publish(int index, int ownerBusId, bool connected);
	void clear();

private:
	struct Tap {
		int id = 0;
		unsigned retry = 0;
		bool published = false;
	};
	std::array<Tap, kMaxSignalOutputs - 1> taps {};
};
