#pragma once

#include <cstdint>
#include <memory>
#include <vector>

constexpr int kWaveformMaxSamples = 32768;
constexpr int kWaveformSlotCount = 64;

// One writer owns this object. Only construction and destruction can allocate or wait.
class WaveformBank {
public:
	WaveformBank();
	~WaveformBank();
	WaveformBank(const WaveformBank&) = delete;
	WaveformBank& operator=(const WaveformBank&) = delete;

	int slot() const { return slotId; }
	uint64_t owner() const { return ownerId; }
	uint64_t capture() const { return latest; }
	bool recording() const { return targetLength != 0; }

	void tryClaim();
	void start(int length, float sampleRate);
	void push(float sample);
	void abort();
	void clear();

private:
	struct Snapshot;
	friend bool readWaveform(int, uint64_t, uint64_t, std::vector<float>&, uint64_t*);
	static constexpr unsigned kBuffers = 4;
	const std::unique_ptr<Snapshot[]> buffers;
	const uint64_t ownerId;
	int slotId = 0;
	uint64_t latest = 0;
	uint64_t nextCapture = 0;
	unsigned writeIndex = kBuffers - 1;
	int writePos = 0;
	int targetLength = 0;
	float rate = 0.f;
};

// Renderer only. Copies the requested complete capture, or the newest complete capture of the
// same owner if the requested id has already been overwritten. Leaves destination untouched on failure.
bool readWaveform(int slot, uint64_t owner, uint64_t capture, std::vector<float>& destination,
	uint64_t* copiedCapture = nullptr);
