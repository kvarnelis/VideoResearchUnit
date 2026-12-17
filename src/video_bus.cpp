#include "video_bus.hpp"
#include "video_slot_allocator.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <cstddef>
#include <type_traits>

namespace {
static_assert(std::is_trivially_copyable_v<VideoBusNode> && std::is_standard_layout_v<VideoBusNode>);
static_assert(std::atomic<uint64_t>::is_always_lock_free, "the audio writer needs lock-free 64-bit stores");

constexpr size_t kPayloadWords = (sizeof(VideoBusNode) + sizeof(uint64_t) - 1) / sizeof(uint64_t);
constexpr int kMaxReadAttempts = 256;

// Only one node type is active on a bus. Its tag and source (or Scope Trace slot)
// fit in one atomic word. The remaining words contain just that type's controls.
// This keeps new video effects from increasing every module's audio-thread work.
struct Header {
	VideoBusNodeType type;
	int source;
};
static_assert(sizeof(Header) == sizeof(uint64_t));

struct Payload {
	size_t offset;
	size_t bytes;
	constexpr size_t words() const { return (bytes + sizeof(uint64_t) - 1) / sizeof(uint64_t); }
};

constexpr Payload payloadFor(VideoBusNodeType type) {
	switch (type) {
	case VideoBusNodeType::Generator: return {offsetof(VideoBusNode, generator), sizeof(VideoBusNode::generator)};
	case VideoBusNodeType::DeflectionYoke: return {offsetof(VideoBusNode, deflectionYoke), sizeof(VideoBusNode::deflectionYoke)};
	case VideoBusNodeType::LineField: return {offsetof(VideoBusNode, lineField), sizeof(VideoBusNode::lineField)};
	case VideoBusNodeType::ExternalFrame: return {offsetof(VideoBusNode, externalFrameId), sizeof(VideoBusNode::externalFrameId)};
	case VideoBusNodeType::ScopeTrace: return {offsetof(VideoBusNode, scopeTrace), sizeof(VideoBusNode::scopeTrace)};
	case VideoBusNodeType::ColorLab: return {offsetof(VideoBusNode, colorLab), sizeof(VideoBusNode::colorLab)};
	case VideoBusNodeType::Keyer: return {offsetof(VideoBusNode, keyer), sizeof(VideoBusNode::keyer)};
	case VideoBusNodeType::BusMixer: return {offsetof(VideoBusNode, busMixer), sizeof(VideoBusNode::busMixer)};
	case VideoBusNodeType::WaveShaper: return {offsetof(VideoBusNode, waveShaper), sizeof(VideoBusNode::waveShaper)};
	case VideoBusNodeType::FreezeFrame: return {offsetof(VideoBusNode, freezeFrame), sizeof(VideoBusNode::freezeFrame)};
	case VideoBusNodeType::ScanProcessor: return {offsetof(VideoBusNode, scanProcessor), sizeof(VideoBusNode::scanProcessor)};
	case VideoBusNodeType::Colorizer: return {offsetof(VideoBusNode, colorizer), sizeof(VideoBusNode::colorizer)};
	case VideoBusNodeType::Ramps: return {offsetof(VideoBusNode, ramps), sizeof(VideoBusNode::ramps)};
	case VideoBusNodeType::Feedback: return {offsetof(VideoBusNode, feedback), sizeof(VideoBusNode::feedback)};
	case VideoBusNodeType::Focus: return {offsetof(VideoBusNode, focus), sizeof(VideoBusNode::focus)};
	case VideoBusNodeType::FrameDelay: return {offsetof(VideoBusNode, frameDelay), sizeof(VideoBusNode::frameDelay)};
	case VideoBusNodeType::Rotator: return {offsetof(VideoBusNode, rotator), sizeof(VideoBusNode::rotator)};
	case VideoBusNodeType::Shapes: return {offsetof(VideoBusNode, shapes), sizeof(VideoBusNode::shapes)};
	case VideoBusNodeType::VideoMixer: return {offsetof(VideoBusNode, videoMixer), sizeof(VideoBusNode::videoMixer)};
	case VideoBusNodeType::Raster: return {offsetof(VideoBusNode, raster), sizeof(VideoBusNode::raster)};
	case VideoBusNodeType::Empty: return {};
	}
	return {};
}

// Seqlock: the writer makes sequence odd, writes the payload, then makes it even again.
// A reader retries when it sees an odd sequence or a sequence that changed while it copied.
// Payload words are atomics accessed with relaxed ordering, so there is no data race.
struct BusSlot {
	std::atomic<uint32_t> sequence {0};
	std::atomic<uint64_t> header {0};
	std::array<std::atomic<uint64_t>, kPayloadWords> words {};
	// Cheap "is this bus occupied" flag for the audio thread. Written after each commit.
	std::atomic<bool> occupied {false};
};

// Static storage is zero-initialised, which is a valid empty node (type Empty = 0).
std::array<BusSlot, kVideoBusCount> buses;
VideoSlotAllocator<kVideoBusCount> busIds;

bool validBusId(int busId) {
	return busId >= 1 && busId <= kVideoBusCount;
}

template <VideoBusNodeType Type, typename T>
void commitNode(int busId, int source, const T& params) {
	if (!validBusId(busId)) return;
	constexpr Payload payload = payloadFor(Type);
	static_assert(Type == VideoBusNodeType::Empty || (payload.bytes == sizeof(T) && std::is_trivially_copyable_v<T>));
	const Header header{Type, source};
	uint64_t tag;
	std::memcpy(&tag, &header, sizeof(tag));
	std::array<uint64_t, payload.words()> local {};
	if constexpr (payload.bytes > 0) std::memcpy(local.data(), &params, payload.bytes);

	BusSlot& slot = buses[static_cast<size_t>(busId - 1)];
	const uint32_t sequence = slot.sequence.load(std::memory_order_relaxed);
	slot.sequence.store(sequence + 1u, std::memory_order_relaxed);
	std::atomic_thread_fence(std::memory_order_release);
	slot.header.store(tag, std::memory_order_relaxed);
	for (size_t i = 0; i < local.size(); ++i) {
		slot.words[i].store(local[i], std::memory_order_relaxed);
	}
	slot.sequence.store(sequence + 2u, std::memory_order_release);
	slot.occupied.store(Type != VideoBusNodeType::Empty, std::memory_order_release);
}

}

void videoBusPublish(int busId, const VideoParams& params) {
	commitNode<VideoBusNodeType::Generator>(busId, 0, params);
}

void videoBusPublishDeflectionYoke(int busId, int sourceBusId, const DeflectionYokeParams& params) {
	commitNode<VideoBusNodeType::DeflectionYoke>(busId, sourceBusId, params);
}

void videoBusPublishLineField(int busId, int sourceBusId, const LineFieldParams& params) {
	commitNode<VideoBusNodeType::LineField>(busId, sourceBusId, params);
}

void videoBusPublishExternalFrame(int busId, int externalFrameId) {
	commitNode<VideoBusNodeType::ExternalFrame>(busId, 0, externalFrameId);
}

void videoBusPublishScopeTrace(int busId, int scopeTraceSlotId, const ScopeTraceParams& params) {
	commitNode<VideoBusNodeType::ScopeTrace>(busId, scopeTraceSlotId, params);
}

void videoBusPublishColorLab(int busId, int sourceBusId, const ColorLabParams& params) {
	commitNode<VideoBusNodeType::ColorLab>(busId, sourceBusId, params);
}

void videoBusPublishKeyer(int busId, int sourceBusId, const KeyerParams& params) {
	commitNode<VideoBusNodeType::Keyer>(busId, sourceBusId, params);
}

void videoBusPublishBusMixer(int busId, int sourceBusId, const BusMixerParams& params) {
	commitNode<VideoBusNodeType::BusMixer>(busId, sourceBusId, params);
}

void videoBusPublishWaveShaper(int busId, int sourceBusId, const WaveShaperParams& params) {
	commitNode<VideoBusNodeType::WaveShaper>(busId, sourceBusId, params);
}

void videoBusPublishFreezeFrame(int busId, int sourceBusId, const FreezeFrameParams& params) {
	commitNode<VideoBusNodeType::FreezeFrame>(busId, sourceBusId, params);
}

void videoBusPublishScanProcessor(int busId, int sourceBusId, const ScanProcessorParams& params) {
	commitNode<VideoBusNodeType::ScanProcessor>(busId, sourceBusId, params);
}

void videoBusClear(int busId) {
	commitNode<VideoBusNodeType::Empty>(busId, 0, nullptr);
}

bool videoBusReadNode(int busId, VideoBusNode& node, bool* contended) {
	if (contended) {
		*contended = false;
	}
	if (!validBusId(busId)) {
		return false;
	}

	const BusSlot& slot = buses[static_cast<size_t>(busId - 1)];
	uint64_t local[kPayloadWords];
	for (int attempt = 0; attempt < kMaxReadAttempts; ++attempt) {
		const uint32_t before = slot.sequence.load(std::memory_order_acquire);
		if (before & 1u) {
			continue;
		}
		// A racing tag is still a complete atomic word. It can select only a
		// bounded layout. Interpret the bytes only after validating the sequence.
		const uint64_t tag = slot.header.load(std::memory_order_relaxed);
		Header header;
		std::memcpy(&header, &tag, sizeof(header));
		const Payload payload = payloadFor(header.type);
		for (size_t i = 0; i < payload.words(); ++i) {
			local[i] = slot.words[i].load(std::memory_order_relaxed);
		}
		std::atomic_thread_fence(std::memory_order_acquire);
		if (slot.sequence.load(std::memory_order_relaxed) == before) {
			node = VideoBusNode {};
			node.type = header.type;
			if (header.type == VideoBusNodeType::ScopeTrace) node.scopeTraceSlotId = header.source;
			else node.sourceBusId = header.source;
			if (payload.bytes) std::memcpy(reinterpret_cast<unsigned char*>(&node) + payload.offset, local, payload.bytes);
			return node.type != VideoBusNodeType::Empty;
		}
	}
	// The writer kept interrupting (for instance the audio thread was descheduled mid-write). The bus is
	// not known to be empty: say so, so the Display can keep its last picture instead of flashing NO VIDEO.
	if (contended) {
		*contended = true;
	}
	return false;
}

bool videoBusRead(int busId, VideoParams& params) {
	VideoBusNode node;
	if (!videoBusReadNode(busId, node) || node.type != VideoBusNodeType::Generator) {
		return false;
	}
	params = node.generator;
	return true;
}

bool videoBusIsActive(int busId) {
	if (!validBusId(busId)) {
		return false;
	}
	return buses[static_cast<size_t>(busId - 1)].occupied.load(std::memory_order_acquire);
}

int videoBusAllocate(int preferredId) {
	return busIds.claim(preferredId);
}

void videoBusRelease(int busId) {
	if (!validBusId(busId)) {
		return;
	}
	videoBusClear(busId);
	busIds.release(busId);
}

int videoBusIdFromVoltage(float voltage) {
	const float rounded = std::round(voltage);
	if (!(rounded >= 1.f && rounded <= static_cast<float>(kVideoBusCount))) {
		return 0;
	}
	return static_cast<int>(rounded);
}

VideoBusOwner::VideoBusOwner() : busId(videoBusAllocate(0)) {}

VideoBusOwner::~VideoBusOwner() {
	videoBusRelease(busId);
}

void VideoBusOwner::claimPreferred(int preferredId) {
	if (preferredId == busId || !validBusId(preferredId)) {
		return;
	}
	videoBusRelease(busId);
	busId = videoBusAllocate(preferredId);
}

void videoBusPublishColorizer(int busId, int sourceBusId, const ColorizerParams& params) {
	commitNode<VideoBusNodeType::Colorizer>(busId, sourceBusId, params);
}

void videoBusPublishRamps(int busId, const RampsParams& params) {
	commitNode<VideoBusNodeType::Ramps>(busId, 0, params);
}

void videoBusPublishFeedback(int busId, int sourceBusId, const FeedbackParams& params) {
	commitNode<VideoBusNodeType::Feedback>(busId, sourceBusId, params);
}

void videoBusPublishFocus(int busId, int sourceBusId, const FocusParams& params) {
	commitNode<VideoBusNodeType::Focus>(busId, sourceBusId, params);
}

void videoBusPublishFrameDelay(int busId, int sourceBusId, const FrameDelayParams& params) {
	commitNode<VideoBusNodeType::FrameDelay>(busId, sourceBusId, params);
}

void videoBusPublishRotator(int busId, int sourceBusId, const RotatorParams& params) {
	commitNode<VideoBusNodeType::Rotator>(busId, sourceBusId, params);
}

void videoBusPublishShapes(int busId, const ShapesParams& params) {
	commitNode<VideoBusNodeType::Shapes>(busId, 0, params);
}

void videoBusPublishVideoMixer(int busId, const VideoMixerParams& params) {
	commitNode<VideoBusNodeType::VideoMixer>(busId, 0, params);
}

void videoBusPublishRaster(int busId, const RasterParams& params) {
	commitNode<VideoBusNodeType::Raster>(busId, 0, params);
}
