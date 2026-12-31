#pragma once

#include "video_bus.hpp"
#include "video_engine.hpp"
#include "raster_scan.hpp"
#include "freeze_frame_store.hpp"
#include "frame_ring.hpp"
#include "video_external_frame.hpp"
#include "scope_timebase.hpp"
#include "signal_ring.hpp"
#include "beam_capture.hpp"
#include "scan_visibility.hpp"
#include "crt_beam.hpp"
#include "video_frame.hpp"
#include "signal_frame.hpp"

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>

// Renders a bus graph to RGBA on the calling (UI) thread. See docs/architecture.md,
// "Renderer recursion and cycles".
//
// Each bus renders directly into its own frame. Consumers borrow the same const picture
// until the pass ends, including when the bus feeds several roots. Only the pictures leaving
// the graph need independent storage.
//
// A Frame Delay (VRU-27) is a leaf of the walk: it returns a stored past picture of its source and does not walk
// into the source, so a loop that goes through one is not a cycle and does not count toward kMaxDepth. Its source
// is drawn separately, at depth 0, after the root of the pass (see drawDelaySources()), and stored for later ticks.
//
// A cycle, or a graph deeper than kMaxDepth, is not rendered. renderBus() then returns the
// last good frame for the same bus and size, and hasCycle() reports true.
class VideoGraphRenderer {
public:
	using Frame = VideoFrame;
	// Lets tests/bus_test.cpp call the private Scope Trace window reader directly.
	friend struct VideoGraphRendererTestAccess;

	VideoGraphRenderer() = default;

	// Optional instrumentation for synchronous offline renders. Exclusive time excludes child nodes.
	// A negative sample updates the signal capacity without counting another draw.
	using ProfileSink = void (*)(int bus, VideoBusNodeType type, int width, int height, double ms, size_t signalBytes);
	static void setProfileSink(ProfileSink sink);

	enum class Status { Ok, Empty, Cycle, Contended };

	// Like picture roots, signal reads in one pass share a render size. Views are borrowed for that pass.
	Status renderSignal(int busId, SignalRead read, int width, int height, int depth, SignalView& view);
	// External signal roots finish the pass's deferred Frame Delay source draws.
	Status renderSignalInPass(int busId, SignalRead read, int width, int height, SignalView& view);

	// One picture of one root bus. It is beginPass() followed by renderBusInPass(), and the returned frame stays
	// valid until the next call. It is empty when nothing renders.
	const Frame& renderBus(int busId, int width, int height);

	// Several root buses in ONE pass (see src/render_service.hpp). beginPass() starts a pass: stateful nodes
	// (generators, Feedback, Freeze Frame, Scope Trace, the CRT beam nodes) advance at most once in it, however many
	// roots reach them. renderBusInPass() renders one root into `out`
	// and returns how it went; `out` is left alone unless the result is Ok. Every root of
	// the pass is also kept as a finished tap, so a later root that reads it borrows it instead of drawing it again.
	// hasSignal(), hasCycle() and wasContended() describe the last root. The last-good hold is the caller's job.
	void beginPass();
	// Full precision between modules (docs/architecture.md, "Precision"). Off (the default): every picture a node
	// hands on is 8-bit, as always. On: the nodes that have been converted hand on float pictures and round to 8 bits
	// only where a picture leaves the graph. The setting is read once, at beginPass() (renderBus() calls it), so a
	// pass is never half one and half the other.
	void setFullPrecision(bool on) {
		fullPrecision.store(on, std::memory_order_relaxed);
	}
	bool fullPrecisionSetting() const {
		return fullPrecision.load(std::memory_order_relaxed);
	}
	// `keepFloatPlane`: when full precision is on and the root picture is a float picture, `out` also gets
	// `out.precise`, the float plane the bytes were rounded from (0..255 units). The bytes in `out` are the same
	// either way, so every byte consumer gets exactly the picture it always got. In every other case
	// `out.precise` is left empty (cleared; the caller frees its capacity if it wants the memory back), and a float reader falls back to the bytes.
	Status renderBusInPass(int busId, int width, int height, Frame& out, bool keepFloatPlane = false);
	// A bus read gave up in the last root because the writer kept interrupting it; the caller should hold its last picture.
	bool wasContended() const {
		return readContended;
	}
	bool hasSignal() const {
		return signal;
	}
	bool hasCycle() const {
		return cycle;
	}
	// How many times the last renderBus() rendered this bus's node (0 when it was not reached, 1 when it was,
	// however many inputs read it). A debug counter for tests/bus_test.cpp.
	int busRenderCount(int busId) const {
		return busId >= 0 && busId <= kVideoBusCount ? renderCounts[static_cast<size_t>(busId)] : 0;
	}

private:
	static constexpr int kMaxDepth = 16;
	Status renderNode(int busId, int width, int height, int depth, const Frame*& result);
	struct SignalBuffer {
		SignalFrame frame;
		uint64_t lastUse = 0;

		size_t bytes() const { return frame.v.capacity() * sizeof(float); }
		void expire(uint64_t pass);
	};
	static constexpr size_t kMaxSignalOperands = 6;
	struct WaveformCache {
		std::vector<float> samples;
		uint64_t owner = 0;
		uint64_t capture = 0;
		uint64_t lastUse = 0;
	};
	struct LogicState {
		std::array<uint8_t, video_logic::gridWidth * video_logic::gridHeight> grid{};
		std::array<video_logic::Lane, video_logic::gridWidth> lanes{};
		uint64_t lastUse = 0;
		uint32_t field = 0;
		uint32_t clear = 0;
		uint8_t framePhase = 0;
	};
	struct SignalStore {
		uint64_t incarnation = 0;
		uint64_t pass = 0;
		uint32_t ready = 0;
		int subtree = 0;
		VideoBusNode node;
		std::array<SignalView, kMaxSignalOperands> operands {};
		std::array<SignalBuffer, kMaxSignalOutputs> out;
		std::array<SignalBuffer, kMaxSignalOutputs> outputLuma;
		SignalBuffer luma, color;
		SignalBuffer rampsModulation;
		WaveformCache waveform;
		std::unique_ptr<LogicState> logic;

		size_t bytes() const;
		void expire(uint64_t pass);
	};
	struct SignalRoute {
		uint64_t pass = 0;
		uint64_t busIncarnation = 0;
		uint64_t ownerIncarnation = 0;
		int owner = 0;
		int output = 0;
	};
	struct ResolvedSignal {
		SignalRoute route;
		SignalStore* store = nullptr;
	};
	using SignalBody = Status (VideoGraphRenderer::*)(int owner, SignalStore&, uint32_t mask,
		int width, int height, int depth);
	struct SignalOutputs {
		int count;
		bool primarySignal;
		bool stateful;
		uint32_t (*wanted)(const VideoBusNode&);
		SignalBody draw;
	};
	static thread_local ProfileSink profileSink;
	static const SignalOutputs* signalOutputs(VideoBusNodeType type);
	static bool isSignalPrimary(VideoBusNodeType type);
	bool signalRouteIsCurrent(int busId) const;
	bool memoIsCurrent(int busId) const;
	SignalStore& useSignalStore(int busId, uint64_t incarnation);
	void expireSignalStores();
	Status renderSignalPicture(int busId, const VideoBusNode* node, int width, int height, int depth, const Frame*& result);
	Status resolveSignalOutput(int busId, const VideoBusNode* node, int width, int height, int depth,
		int operandOwner, ResolvedSignal& output);
	Status evaluateSignalOutput(const SignalRoute& route, const VideoBusNode* snapshot,
		int width, int height, int depth, ResolvedSignal& output);
	Status renderSignalOperand(int operandOwner, int busId, SignalRead read,
		int width, int height, int depth, SignalView& view, bool signedOnly = false);
	SignalView readResolvedSignal(const ResolvedSignal&, SignalRead, int width, int height);
	Status renderCoordinateOutputs(int owner, SignalStore&, uint32_t mask, int width, int height, int depth);
	Status renderShapesCoordinates(int owner, const ShapesParams&, int width, int height, int depth, Frame&);
	int resolveRampsInput(int owner, int busId) const;
	Status renderRampsPicture(int owner, const VideoBusNode&, int width, int height, int depth, Frame&);
	Status renderRampsOutputs(int owner, SignalStore&, uint32_t mask, int width, int height, int depth);
	Status renderRampsOperands(int owner, uint64_t incarnation, const RampsParams&, int width, int height, int depth,
		SignalStore*, std::array<SignalView, 2>&, const float*&);
	Status renderArithmeticOutputs(int owner, SignalStore&, uint32_t mask, int width, int height, int depth);
	Status renderColorComponentsOutputs(int owner, SignalStore&, uint32_t mask, int width, int height, int depth);
	Status renderMatrixMixerOutputs(int owner, SignalStore&, uint32_t mask, int width, int height, int depth);
	Status renderChromaKeyerOutputs(int owner, SignalStore&, uint32_t mask, int width, int height, int depth);
	Status renderBandSeparatorOutputs(int owner, SignalStore&, uint32_t mask, int width, int height, int depth);
	Status renderTextureOutputs(int owner, SignalStore&, uint32_t mask, int width, int height, int depth);
	Status renderRouterOutputs(int owner, SignalStore&, uint32_t mask, int width, int height, int depth);
	Status renderVideoLogicOutputs(int owner, SignalStore&, uint32_t mask, int width, int height, int depth);
	static void stepVideoLogic(LogicState&, const VideoLogicParams&, const SignalView&, const SignalView&, int, int);
	Status renderWaveformSamplerOutputs(int owner, SignalStore&, uint32_t mask, int width, int height, int depth);
	Status renderFilterOutputs(int owner, SignalStore&, uint32_t mask, int width, int height, int depth);
	template <size_t N, size_t M>
	Status renderOperands(int owner, const std::array<SignalOperand, N>& operands,
		int width, int height, int depth, std::array<SignalView, M>& views) {
		static_assert(M >= N);
		for (size_t i = 0; i < N; ++i) {
			const Status status = renderSignalOperand(owner, operands[i].busId, operands[i].read,
				width, height, depth + 1, views[i]);
			if (status == Status::Cycle || status == Status::Contended) return status;
		}
		return Status::Ok;
	}

	// Picture as modulation: draws the modulation bus at this node's size and fills modLuma (see the definition).
	Status renderModulation(int ownBusId, int modBusId, float amount, int width, int height, int depth, const float*& luma);
	Status renderNodeBody(int busId, const VideoBusNode& node, int width, int height, int depth, Frame& out);
	// Frame Delay: the stored picture `frames` ticks old, resampled to this size, or black when none is that old.
	struct DelayJob;
	DelayJob& readFrameDelay(int busId, const VideoBusNode&);
	bool isSignalDelaySource(int busId) const;
	SignalView readDelaySignal(DelayJob&, SignalRead, int width, int height);
	const SignalFrame& delaySignalFrame(const DelayJob&, int width, int height);
	void renderFrameDelayLeaf(const FrameRingFrame* past, Frame& out, int width, int height);
	// After a root has rendered: draws the source of every Frame Delay the pass met and stores it (once per tick).
	void drawDelaySources(int width, int height);
	// Called after all children have rendered. Only one widening buffer is needed per renderer.
	const Frame& floatInput(const Frame& src);
	Frame widened;
	double profileChildren = 0.0;

	bool renderScopeTraceFrame(int busId, int width, int height, int scopeTraceSlotId, const ScopeTraceParams& params, Frame& out);
	// Fills out with the window to draw. Oscilloscope and Dual start it at a trigger (see scopeFindTrigger).
	bool readScopeWindow(int scopeTraceSlotId, const ScopeTraceParams& params, SignalWindow& out);
	void depositScopeTrace(crt::EnergyField& energy, int width, int height, const ScopeTraceParams& params, const SignalWindow& window);
	void renderDeflectionYokeFrame(int busId, const Frame& src, Frame& out, int width, int height, const DeflectionYokeParams& params, const Frame* const mod[2]);
	void drawDeflectionYokeField(const Frame& source, int width, int height, int lines, int slow,
		const DeflectionYokeParams& params, const Frame* const mod[2], const SignalWindow& signal, crt::EnergyField& energy);
	void renderScanProcessorFrame(int busId, const Frame& src, const Frame* liftSrc, Frame& out, int width, int height, const ScanProcessorParams& params);
	void renderLineFieldFrame(const Frame& src, Frame& out, int width, int height, const LineFieldParams& params);
	void renderLayeredColorizerFrame(const Frame* const sources[4], Frame& out, int width, int height, const LayeredColorizerParams& params);
	void renderColorizerFrame(const Frame& src, Frame& out, int width, int height, const ColorizerParams& params);
	void renderColorLabFrame(const Frame& src, Frame& out, int width, int height, const ColorLabParams& params, const float* modLuma = nullptr);
	void renderKeyerFrame(const Frame& src, Frame& out, int width, int height, const KeyerParams& params, const float* modLuma = nullptr);
	// One span of the Keyer's picture, bytes spanBegin up to spanEnd; renderKeyerFrame shares the spans out over the pool.
	static void renderKeyerSpan(const Frame& src, Frame& out, size_t spanBegin, size_t spanEnd, const KeyerParams& params, const float* modLuma);
	void renderBusMixerFrame(const Frame& a, const Frame& b, const Frame* matte, Frame& out, int width, int height, const BusMixerParams& params);
	void renderWaveShaperFrame(const Frame& src, Frame& out, int width, int height, const WaveShaperParams& params);
	void renderFreezeFrame(const Frame& src, Frame& out, int width, int height, const FreezeFrameParams& params);
	void renderFeedbackFrame(const Frame& src, Frame& out, int width, int height, const FeedbackParams& params);
	void toneMapOutput(const crt::EnergyField& energy, float k, Frame& out, int width, int height);
	bool readFeedbackHistory(int slotId);
	void feedbackHistoryAsOutput(Frame& out, int width, int height);
	void renderFocusFrame(const Frame& src, Frame& out, int width, int height, const FocusParams& params);
	void renderRotatorFrame(const Frame& src, Frame& out, int width, int height, const RotatorParams& params);
	Status renderVideoMixerNode(const VideoMixerParams& params, int width, int height, int depth, Frame& out);
	void renderVideoMixerFrame(const Frame* onAir, const Frame* next, const Frame* pattern, const Frame* key, const Frame* matte, Frame& out, int width, int height, const VideoMixerParams& params, const Frame* const* pictures = nullptr);
	void resampleInto(const std::vector<unsigned char>& src, int srcWidth, int srcHeight, Frame& out, int width, int height);
	static void resampleIntoF(const std::vector<float>& src, int srcWidth, int srcHeight, std::vector<float>& out, int width, int height);

	static void prepare(Frame& frame, int width, int height);
	void beginOutput(Frame& out, size_t count) const;
	static void drawLine(Frame& dst, int width, int height, float x0, float y0, float x1, float y1, float r, float g, float b, float alpha, int thickness);
	static void plotLinePixel(Frame& dst, int width, int height, int x, int y, float r, float g, float b, float alpha);

	using GradientTable = std::array<std::array<unsigned char, 3>, 256>;
	static void gradientTable(const float hue[4], const float level[4], const float sat[4], int bands, float offset, GradientTable& table);
	// The same table before it is cut to bytes: 0..255 units, clamped. gradientTable() truncates this.
	using GradientTableF = std::array<std::array<float, 3>, 256>;
	static void gradientTableF(const float hue[4], const float level[4], const float sat[4], int bands, float offset, GradientTableF& table);
	static float clamp01(float value);
	static float lumaAt(const std::vector<unsigned char>& frame, int width, int height, int x, int y);
	static float fract(float value);
	static void hsvToRgb(float h, float s, float v, unsigned char& r, unsigned char& g, unsigned char& b);
	static void hsvToRgb255(float h, float s, float v, float& r, float& g, float& b);
	static void rgbToHsv(float r, float g, float b, float& h, float& s, float& v);
	static void sampleBilinear(const std::vector<unsigned char>& frame, int width, int height, float x, float y, unsigned char* out);
	// The same lookup on a float picture (0..255 units); nothing is rounded.
	static void sampleBilinearF(const std::vector<float>& frame, int width, int height, float x, float y, float* out);

	std::array<std::unique_ptr<PreviewVideoEngine>, kVideoBusCount + 1> generatorEngines;
	std::array<const Frame*, kVideoBusCount + 1> tap {};
	std::array<bool, kVideoBusCount + 1> onStack {};
	// One finished picture per bus for the current pass (shared taps). A bus that two inputs read is rendered once;
	// both taps read this frame. memoHeight is how many levels the bus's own subtree reaches below it, so a
	// reuse still honours kMaxDepth exactly as a fresh render would. The frames keep their capacity between passes.
	std::array<Frame, kVideoBusCount + 1> memo;
	std::array<uint64_t, kVideoBusCount + 1> memoPass {};
	std::array<int, kVideoBusCount + 1> memoHeight {};
	std::array<int, kVideoBusCount + 1> renderCounts {};
	// Frame Delays the pass has met and not yet stored a picture for: their own bus, source bus and settings. A delay
	// is queued once per pass (delayQueued); drawDelaySources() works through the list, which may grow as sources
	// that hold other delays are drawn. A bus can be queued once, so the list never outgrows the bus count.
	struct DelayJob {
		int busId = 0;
		int sourceBusId = 0;
		FrameDelayParams params;
		uint64_t incarnation = 0;
		std::shared_ptr<const FrameRingFrame> past;
		uint64_t readPass = 0;
	};
	static constexpr int kMaxDelayJobs = kVideoBusCount * 4;
	std::array<unsigned, kVideoBusCount + 1> delayJobIndex {};
	std::array<DelayJob, kMaxDelayJobs> delayJobs {};
	int delayJobCount = 0;
	int delayJobNext = 0;  // jobs before this index have had their source drawn in this pass
	std::array<uint64_t, kVideoBusCount + 1> delayQueued {};
	std::vector<std::shared_ptr<const FrameRingFrame>> retiredDelayFrames;
	int deepest = 0;  // deepest level the walk has reached since it was last reset in renderNode
	uint64_t passId = 0;

	std::vector<float> modLuma;  // brightness of the modulation picture, one value per pixel (renderModulation)
	struct FoldMap {
		int width = 0;
		int height = 0;
		int folds = 0;
		float centerX = 0.f;
		float centerY = 0.f;
		bool ready = false;
		std::vector<std::array<float, 2>> points;
	};
	FoldMap foldMap;
	struct RampsSnapshot {
		uint64_t pass = 0;
		uint64_t incarnation = 0;
		RampsParams params;
		uint64_t operandsPass = 0;
		int operandsDepth = 0;
		std::array<SignalView, 2> views {};
		bool hasModulation = false;
		int modBus = 0;
		uint64_t modIncarnation = 0;
	};
	std::array<RampsSnapshot, kVideoBusCount + 1> rampsSnapshots;
	RampsGeometry rampsGeometry;  // Ramps' ANGLE coordinates at this renderer's picture size (renderRamps)
	// Bus Mixer's tables for byte pictures with no matte (renderBusMixerFrame): a small LRU cache of 64 KiB
	// tables keyed by (mode, mix), so multi-mixer graphs do not rebuild a table on every node every frame.
	struct BusMixerTableEntry {
		std::vector<unsigned char> table;
		int mode = 0;
		float mix = 0.f;
		uint64_t used = 0;
		bool valid = false;
	};
	static constexpr size_t kBusMixerTableCacheSize = 16;
	std::array<BusMixerTableEntry, kBusMixerTableCacheSize> busMixerTables;
	uint64_t busMixerTableClock = 0;
	std::vector<unsigned char> busMixerTableWork;
	Frame none;
	Frame lastGood;
	int lastGoodBus = 0;
	int lastGoodWidth = 0;
	int lastGoodHeight = 0;
	std::shared_ptr<const FreezeFrameData> frozenData;
	std::vector<unsigned char> frozenBytes;
	Frame frozenResampled;
	Frame delayFallbackPicture;
	std::vector<unsigned char> delayBytes;  // a float picture rounded to bytes when a Frame Delay is over its float budget
	std::vector<float> frozenResampledF;
	std::shared_ptr<const FrameRingFrame> feedbackPrev;
	std::vector<unsigned char> feedbackPrevBytes;
	Frame feedbackResampled;
	// Feedback's float history, used only while its fade option is on: the stored plane converted from 8-bit when
	// a frame has none, the plane resampled to this renderer's size, and the plane being written this tick.
	std::vector<float> feedbackPrevF;
	std::vector<float> feedbackResampledF;
	std::vector<float> feedbackOutF;
	// Focus scratch: three planar float pictures (R, G, B planes of width x height each), private padded rows
	// per job and a running sum per channel and column. Sized on the first frame and when the picture size changes, never per frame.
	std::vector<float> focusPlanes[3];
	std::vector<float> focusRows;
	std::vector<float> focusColumn;
	// Filters borrow these buffers only after their input has finished rendering.
	std::array<SignalBuffer, 3> filterPlanes;
	std::vector<float> filterRows;
	std::vector<float> filterColumns;
	uint64_t filterWorkspaceUse = 0;
	std::shared_ptr<const ExternalVideoFrame> externalFrame;
	Frame externalFitted;
	// CRT beam state (see crt_beam.hpp). Each beam node on a bus (Scope Trace, DeflectionYoke) has its own
	// energy field: it decays once per render and takes new beam energy on top, so persistence is a
	// per-node trail. Kept per renderer, so Display and Syphon Out each have their own trails.
	struct BeamState {
		crt::EnergyField energy;
		bool hasBeam = false;
		BeamCapture capture;
		double lastExposure = -1.0;
		uint64_t scopeCaptureId = 0;
		uint32_t scopeClearSerial = 0;  // Scope Trace RESET counter last seen (see ScopeTraceParams)
		int yokeSlot = 0;
		int64_t yokeField = -1;
		int64_t yokeReset = -1;
		float yokeSampleRate = 0.f;
		double yokeFieldSeconds = 0.0;
	};
	std::array<BeamState, kVideoBusCount + 1> beam;
	crt::Glow glow;
	SignalWindow scopeWindow;
	std::array<raster_scan::Held, kVideoBusCount + 1> rasterPictures;
	SignalWindow scopeSpan;  // trigger search span: the newest W + S samples
	// Scope Trace polyline scratch: the decimated window as screen pixels (trace A, trace B for Dual
	// Trace, and Z), so a first pass can measure the mean segment length before any stroke is drawn.
	struct ScopePoint {
		float x;
		float y;
		float x2;
		float y2;
		float z;
		float lenA;
		float lenB;
	};
	std::vector<ScopePoint> scopePoints;
	struct ScopeStroke {
		float x0;
		float y0;
		float x1;
		float y1;
		float energy;
		float minY;
		float maxY;
		uint8_t trace;
	};
	std::vector<ScopeStroke> scopeStrokes;
	std::vector<std::array<float, 2>> scopeStrokeBounds;
	SignalWindow beamWindow;
	SignalWindow previousYokeField;
	SignalWindow recoveredYokeField;
	crt::EnergyField beamDraw;
	std::array<std::vector<float>, 2> yokeMap;
	// DeflectionYoke scratch: scanline colours (lines x width x RGB), beam landing corners per scanline
	// (x, y), and the vertical extent of each scanline's corners (min, max).
	// A row band only visits the short sections of a beam stroke that can reach it.
	// Yoke and Scan Processor run sequentially, so they share this storage.
	std::vector<std::array<float, 2>> strokeBounds;
	std::array<std::vector<float>, 4> coilSamples;
	std::vector<float> wobbleSums;
	std::vector<float> wobbleColour;
	std::vector<std::array<float, 2>> wobbleCorners;
	std::vector<std::array<float, 2>> wobbleBounds;
	// Scan Processor scratch. The beam is drawn in scan space (lines are rows, the sweep runs along columns)
	// into scanField, then added to the node's energy. ROTATE 90 transposes that add. Each line keeps
	// S + 1 points (S = scan width): landed position, energy factor (0 while blanked, else the Z-INTENSITY
	// factor) and beam colour. scanProcessorBounds holds each line's vertical extent for band culling.
	struct ScanProcessorPoint {
		float x;
		float y;
		float energy;
		bool sampled;
		float r;
		float g;
		float b;
	};
	crt::EnergyField scanField;
	std::vector<ScanProcessorPoint> scanProcessorPoints;
	std::vector<std::array<float, 2>> scanProcessorBounds;
	std::vector<float> scanDepth;  // projected z, only when shaping the scan
	scan_surface::Visibility scanVisibility;

	std::atomic<bool> fullPrecision{false};  // the setting, as last set
	bool passFloat = false;                  // the setting as beginPass() read it: this pass's picture format
	bool readContended = false;  // a bus read gave up because the writer kept interrupting it
	bool signal = false;
	bool cycle = false;

	std::array<std::unique_ptr<SignalStore>, kVideoBusCount + 1> signalStores;
	std::array<SignalRoute, kVideoBusCount + 1> signalRoutes {};
	std::array<uint64_t, kVideoBusCount + 1> memoIncarnation {};
	std::array<bool, kVideoBusCount + 1> memoSignal {};
	std::array<VideoBusNodeType, kVideoBusCount + 1> memoProfileType {};
	// Already-borrowed planes must survive when a bus is reused before the pass ends.
	std::vector<std::unique_ptr<SignalStore>> retiredSignalStores;
};
