// Delays encoder startup until two takes have stopped. Checks their complete
// soundtracks and opening pictures, then exercises producer lifetime under TSan.
#include "display_recorder.hpp"

#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <future>
#include <vector>

using namespace display_recorder;

namespace {

constexpr int rate = 48000;

void check(bool ok, const char* what) {
	if (!ok) {
		std::fprintf(stderr, "FAIL: %s\n", what);
		std::exit(1);
	}
}

struct Output {
	std::promise<void> allowOpen;
	std::vector<float> audio;
	std::vector<unsigned char> pictures;
	std::vector<double> videoTimes;
	double duration = 0;
};

class TestSink : public FrameSink {
public:
	explicit TestSink(Output& output) : output(output) {}
	bool hasAudio() const override { return true; }
	bool open(const std::string&, int, int, int) override {
		return output.allowOpen.get_future().wait_for(std::chrono::seconds(5)) == std::future_status::ready;
	}
	bool readyForFrame() override {
		// The video input is briefly busy even after open() returns.
		return ++readinessChecks > 1;
	}
	bool append(const unsigned char* rgba, int, double pts) override {
		check(readinessChecks > 1, "video input accepted the frame");
		output.pictures.push_back(rgba[0]);
		output.videoTimes.push_back(pts);
		return true;
	}
	bool appendAudio(const float* stereo, int frames, double pts) override {
		check(std::llround(pts * rate) == static_cast<long long>(output.audio.size() / 2), "continuous stereo timeline");
		output.audio.insert(output.audio.end(), stereo, stereo + frames * 2);
		return true;
	}
	bool finish(double seconds) override {
		output.duration = seconds;
		return true;
	}
	void cancel() override {}
	std::string lastError() const override { return "test encoder timed out"; }

private:
	Output& output;
	int readinessChecks = 0;
};

float sample(int take, int i) {
	return (take + 1) * .25f + (i % 64) / 1024.f;
}

void testOverlappingSessions() {
	AudioCaptureInput input;
	std::array<Output, 2> outputs;
	std::array<std::unique_ptr<Session>, 2> sessions;
	const int capacity = static_cast<int>(AudioRing::kDefaultCapacityFrames);
	const int lengths[] = {capacity + 32, 8192};

	for (int take = 0; take < 2; ++take) {
		const int samples = lengths[take];
		SessionOptions options;
		options.makeSink = [&output = outputs[take]] { return std::make_unique<TestSink>(output); };
		options.choosePath = [](std::string& p, std::string&) { p = "in-memory"; return true; };
		options.audio = input.start(rate);
		options.audioSampleRate = rate;
		unsigned char picture[16] = {static_cast<unsigned char>(20 + take)};
		sessions[take] = std::make_unique<Session>(options, picture, 2, 2);
		for (int i = 0; i < samples; ++i) {
			const float v = sample(take, i);
			input.push(rate, v, -v);
		}
		picture[0] += 100;
		sessions[take]->submit(picture, 2, 2);
		input.disconnect();
		sessions[take]->requestStop();
	}

	// Close the second movie before even letting the first encoder open.
	for (int take : {1, 0}) {
		const int samples = lengths[take];
		auto& output = outputs[take];
		output.allowOpen.set_value();
		check(sessions[take]->waitUntilDone(5000) && sessions[take]->state() == SessionState::Finished, "take finished");
		check(output.audio.size() == static_cast<std::size_t>(2 * samples), "soundtrack covers startup and restart");
		check(sessions[take]->stats().audioDropped == static_cast<unsigned>(take == 0 ? 32 : 0),
			"only the take that overflowed counts its lost samples");
		for (int i = 0; i < samples; ++i) {
			const float v = i < capacity ? sample(take, i) : 0.f;
			check(output.audio[2 * i] == v && output.audio[2 * i + 1] == -v, "stereo samples in order, silence only on overflow");
		}
		check(output.pictures.size() == 2 && output.pictures.front() == 20 + take && output.pictures.back() == 120 + take,
			"opening and closing pictures preserved");
		check(output.videoTimes.front() == 0.0 && output.videoTimes.back() > 0, "first picture starts with the sound");
		check(output.duration >= double(samples) / rate, "file covers the entire soundtrack");
	}
}

void testRateChangeAndClock() {
	AudioCaptureInput input;
	Output output;
	SessionOptions options;
	options.makeSink = [&] { return std::make_unique<TestSink>(output); };
	options.choosePath = [](std::string& p, std::string&) { p = "in-memory"; return true; };
	options.audio = input.start(rate);
	options.audioSampleRate = rate;
	unsigned char picture[16] = {};
	Session session(options, picture, 2, 2);
	check(session.elapsedSeconds() == 0.0, "audio clock begins at zero while the encoder opens");
	for (int i = 0; i < rate / 10; ++i) {
		input.push(rate, .25f, -.25f);
	}
	std::this_thread::sleep_for(std::chrono::milliseconds(30));
	check(session.elapsedSeconds() == .1, "audio clock stops advancing when Rack pauses");
	input.push(192000.f, .5f, -.5f);
	input.push(rate, .75f, -.75f);
	check(session.elapsedSeconds() == .1, "neither rate change nor later samples advance this take");
	output.allowOpen.set_value();
	check(session.waitUntilDone(5000) && session.state() == SessionState::Finished, "brief rate change ends the take");
	check(session.stats().stoppedForRateChange, "rate change is reported even after the old rate returns");
	check(output.audio.size() == rate / 5 && output.audio[output.audio.size() - 2] == .25f,
		"the encoder receives only the original audio, including its tail");
}

void testProducerLifetime() {
	AudioCaptureInput input;
	std::atomic<bool> done{false};
	std::thread producer([&] {
		while (!done.load()) {
			if (input.connected()) input.push(rate, .75f, -.75f);
		}
	});
	for (int take = 0; take < 100; ++take) {
		auto ring = input.start(rate);
		float out[2];
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
		while (ring->pop(out, 1) == 0) {
			check(std::chrono::steady_clock::now() < deadline, "audio callback wrote a sample");
			std::this_thread::yield();
		}
		check(out[0] == .75f && out[1] == -.75f, "stereo pair arrived intact");
		ring.reset(); // only the UI still owns this ring
		input.disconnect();
	}
	done.store(true);
	producer.join();
}

} // namespace

int main() {
	testOverlappingSessions();
	testProducerLifetime();
	testRateChangeAndClock();
	std::puts("display_recording_handoff_test: passed");
}
