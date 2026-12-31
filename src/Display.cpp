#include "plugin.hpp"
#include "shapes_gpu.hpp"
#include "audio_ring.hpp"
#include "display_capture.hpp"
#include "display_recorder.hpp"
#include "display_picture_size.hpp"
#include "display_select.hpp"
#include "display_upload.hpp"
#include "panel_style.hpp"
#include "video_bus.hpp"
#include "render_service.hpp"

#include <osdialog.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <functional>
#include <cstdlib>
#include <ctime>
#include <limits>
#include <memory>
#include <string>
#include <vector>

namespace {
// Layout in mm, for a 3U panel. The screen is a 4:3 landscape picture tube shape (like a Trinitron),
// centred between a thin header and a thin bottom strip that holds the A/B/C jacks, SEL button and THRU output.
//
// The header is ONE line, not the four-line band the other VRU panels have: on a monitor the picture matters
// more than the nameplate, so the picture keeps its full size (141.7 x 106.3 mm at the default width) and the
// naming shares the thin strip above it. DISPLAY is centred on the panel at kTitleMm. VIDEO RESEARCH UNIT
// (SERIES_MM, grey) starts at the bezel's left edge and VRU–16 (NUMBER_MM) ends at the bezel's right edge, both
// placed from the screen's real edges at the current width. All three share the title's baseline (kSeriesYMm and
// kNumberYMm are the centre y that does it). There is no series rule on this panel.
// A panel too narrow for the series line to end kSeriesGapMm clear of the title hides the series line; the
// catalogue number always shows. See applyPanelHp.
constexpr float kScreenMarginMm = 3.f;
constexpr float kScreenTopMm = 8.f;
constexpr float kScreenBottomMm = 114.3f;
constexpr float kScreenWidthMm = 141.7f; // 4:3 with the full band height (106.3 mm)
constexpr float kScreenCornerMm = 1.5f;  // small rounded corners on the picture
constexpr float kBezelMm = 1.f;          // thin dark bezel around the picture
constexpr float kTitleMm = 4.6f;         // centre y of DISPLAY (TITLE_MM)
constexpr float kSeriesYMm = 5.18f;      // centre y of VIDEO RESEARCH UNIT (SERIES_MM): its baseline on the title's baseline
constexpr float kNumberYMm = 5.02f;      // centre y of VRU–16 (NUMBER_MM): same baseline
// Text widths measured in Nunito-Bold at the sizes in panel_style.hpp. They decide whether the series line fits
// beside the title, so remeasure them if SERIES_MM, TITLE_MM or the texts change. (VRU–16 at NUMBER_MM is 10.33 mm
// wide and never meets the title, so it has no constant.)
constexpr float kSeriesWidthMm = 25.63f; // SERIES_TEXT at SERIES_MM (2.8)
constexpr float kTitleWidthMm = 16.7f;   // "DISPLAY" at TITLE_MM (4.9)
constexpr float kSeriesGapMm = 3.f;      // least clear space between the end of the series line and the start of the title
constexpr float kStripMm = 119.8f;      // jack row of the bottom strip; the THRU plate (jack + 7.6 mm) ends 1.1 mm above the panel bottom
constexpr float kStripLabelDropMm = 0.4f; // A/B/C letters and the SEL label sit this far below PLATE_LABEL_MM, clear of the jacks

// SHOT and REC keep their outer-side labels. From 24 HP they sit on the strip row, flanking the A/B/C, SEL,
// THRU and L/R run, with the SHOT label's outer edge at the bezel. Narrower panels use the row above. (Before the
// audio jacks, 20 HP also had them beside; nine items at 20 HP would be 9 mm apart, less than a jack is wide.)
constexpr int kCaptureBesideMinHp = 24;
// The L and R audio jacks sit on the strip row from this width. At 12 HP they use a third row, above SHOT and REC.
constexpr int kAudioOnStripMinHp = 16;
constexpr float kAudioAboveMm = 99.f;
constexpr float kShotLabelWidthMm = 8.37153f; // SHOT advance at LABEL_MM (Nunito-Bold, hhea line height, as letterWidths)
constexpr float kCaptureAboveDxMm = 7.f;      // button centre from the panel centre, on the row above the strip
constexpr float kCaptureAboveMm = 108.6f;     // y of the row above the strip (buttons end 4 mm above the plates)
constexpr float kCaptureLabelDxMm = rasterlab_panel::R_BUTTON + rasterlab_panel::LABEL_GAP_MM;  // label edge from the button centre

// Cue timing, in seconds.
constexpr double kPictureWaitSeconds = 1.0;   // a press waits this long for a picture to draw, then fails
constexpr double kShotFlashSeconds = 0.25;    // white blink on the SHOT light: the screenshot was saved
constexpr double kFailCueSeconds = 1.2;       // red pulses: a screenshot or recording failed
constexpr double kFailPulseSeconds = 0.4;     // one pulse is on for half of this
constexpr double kBadgeFailSeconds = 4.0;     // "REC FAILED" stays on the screen this long
constexpr double kRecPulseSeconds = 1.2;      // the REC light breathes at this period while recording
constexpr int kCloseWaitMs = 15000;           // longest wait for a recording to close when the module is deleted
constexpr double kTwoPi = 6.283185307179586;

double nowSeconds() {
	return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// Smallest whole HP at which a panel of `mm` width fits.
constexpr int hpToFit(float mm, int hp = 1) {
	return hp * rasterlab_panel::HP_MM >= mm ? hp : hpToFit(mm, hp + 1);
}

// The full-height width: the 4:3 screen at full band height, plus the side margins, rounded up to whole HP.
constexpr int kFullHeightHp = hpToFit(kScreenWidthMm + 2.f * kScreenMarginMm);

// Panel widths the user can choose, in HP. The last entry is the full-height width and the default.
// Wider panels would only add side bands, so they are not offered.
constexpr int kHpChoices[] = {12, 16, 20, 24, kFullHeightHp};
constexpr int kDefaultHp = kFullHeightHp;

// Screen aspect (width : height) of the picture.
constexpr float kScreenAspect = 4.f / 3.f;

// Render size of the Display frame: rows follow the on-screen height, with a floor (480) and a cap, the Display's
// "Picture size" choice (display_picture_size.hpp).

// The choice nearest to hp (ties go to the narrower width). Patches saved with a width that is no
// longer offered load at the nearest one.
int snapHp(int hp) {
	int best = kHpChoices[0];
	for (int choice : kHpChoices) {
		if (std::abs(choice - hp) < std::abs(best - hp)) {
			best = choice;
		}
	}
	return best;
}

// Sets a widget's size and centre from mm values.
void placeMm(Widget* w, Vec centreMm, Vec sizeMm) {
	w->box.size = mm2px(sizeMm);
	w->box.pos = mm2px(centreMm) - w->box.size * 0.5f;
}

// Medium light that is white, red, or a mix. Reads two adjacent light ids.
template <typename TBase = GrayModuleLightWidget>
struct TWhiteRedLight : TBase {
	TWhiteRedLight() {
		this->addBaseColor(SCHEME_WHITE);
		this->addBaseColor(SCHEME_RED);
	}
};
using WhiteRedLight = TWhiteRedLight<>;

// A light whose tooltip is a line of words, not Rack's standard name and brightness percentage. The SHOT and
// REC lights breathe and blink, so a percentage reads like a progress counter and says nothing true. The words
// come from tipText(), called on the UI thread every frame while the mouse is over the light.
template <typename TBase>
struct TextTipLight : TBase {
	std::function<std::string()> tipText;
	ui::Tooltip* tip = nullptr;

	void onEnter(const widget::Widget::EnterEvent& e) override {
		if (!settings::tooltips || !tipText || tip || !this->module) {
			return;
		}
		tip = new ui::Tooltip;
		tip->text = tipText();
		APP->scene->addChild(tip);
	}
	void onLeave(const widget::Widget::LeaveEvent& e) override {
		drop();
	}
	void step() override {
		TBase::step();
		if (tip) {
			tip->text = tipText();
		}
	}
	void drop() {
		if (tip) {
			tip->requestDelete();
			tip = nullptr;
		}
	}
	~TextTipLight() override {
		drop();
	}
};
}

struct Display : Module {
	enum ParamId {
		SHOT_PARAM,
		REC_PARAM,
		SEL_PARAM,
		PARAMS_LEN
	};
	enum InputId {
		BUS_A_INPUT,    // former VIDEO_BUS_INPUT, id 0 for saved patches
		BUS_B_INPUT,
		BUS_C_INPUT,
		AUDIO_L_INPUT,  // record only: the movie's left channel (appended, so saved cables keep their ids)
		AUDIO_R_INPUT,  // record only: the movie's right channel
		INPUTS_LEN
	};
	enum OutputId {
		THRU_OUTPUT,
		OUTPUTS_LEN
	};
	enum LightId {
		SIGNAL_LIGHT,    // retired; keep id 0 for saved patches
		SHOT_LIGHT,      // white; the red half is the next id (SHOT_LIGHT_RED)
		SHOT_LIGHT_RED,
		REC_LIGHT,
		SEL_A_LIGHT,
		SEL_A_LIGHT_RED,
		SEL_B_LIGHT,
		SEL_B_LIGHT_RED,
		SEL_C_LIGHT,
		SEL_C_LIGHT_RED,
		LIGHTS_LEN
	};

	// What the badge on the screen shows.
	enum class RecBadge {
		None,
		Recording,
		Failed
	};

	std::atomic<int> selectedInput {0}; // audio thread and Input menu; saved in patch JSON
	dsp::BooleanTrigger selTrigger; // audio thread only
	std::atomic<int> selectedBus {1};
	// Panel width in HP. Set from the context menu and saved in patch JSON. UI thread only.
	int panelHp = kDefaultHp;

	// ---- SHOT and REC ---------------------------------------------------------------------------
	//
	// process() counts presses on the audio thread. uiTick() handles them on the UI thread, and
	// onFrame() takes pixels from the render service. In thread mode, an active recorder also gets
	// frames directly from the render service's thread. The screenshot and recorder workers handle
	// encoding and writing, so a press never waits for the disk or the encoder.
	//
	// No dialog ever opens from a button. The folder picker is in the right-click menu only.

	// Written by process(), read by the UI thread.
	std::atomic<unsigned> shotPresses {0};
	std::atomic<unsigned> recPresses {0};
	dsp::BooleanTrigger shotTrigger;  // audio thread only
	dsp::BooleanTrigger recTrigger;   // audio thread only

	// ---- Audio for REC ----
	//
	// The audio jacks feed the movie and nothing else. process() (audio thread) does three things with them,
	// none of which can block: it keeps `audioPatched` and `engineRate` current, and, only while a recording
	// with sound is running, pushes one stereo frame per call into that session's ring.
	std::atomic<unsigned> audioPatched {0};     // bit 0: L has a cable, bit 1: R has a cable
	std::atomic<float> engineRate {0.f};
	display_recorder::AudioCaptureInput audioInput;

	// UI thread only from here on.
	// The folder for screenshots and videos. "" means the default (~/Pictures/Video Research Unit); so does a
	// folder that no longer exists. Saved in the patch.
	std::string captureFolder;

	unsigned handledShotPresses = 0;
	unsigned handledRecPresses = 0;
	unsigned pendingShots = 0;     // waiting for the next finished picture
	double pendingShotAt = 0.0;
	bool pendingRecStart = false;  // REC pressed; waiting for the first picture
	double pendingRecAt = 0.0;
	bool recordingOn = false;      // between the first REC press and the second (not saved in the patch)

	display_capture::ShotWriter shotWriter;
	std::shared_ptr<display_recorder::Session> session;                  // the recording in progress
	std::vector<std::shared_ptr<display_recorder::Session>> finishing;   // stopped; their files are being closed
	int recWidth = 0;                                                    // locked render size while recording
	int recHeight = 0;

	// Cue state. Times are nowSeconds(); a start time of -1e9 means "never".
	double shotOkAt = -1e9;
	double shotFailAt = -1e9;
	double recFailAt = -1e9;
	float recGlow = 0.f;           // brightness of the REC light, 0 to 1, shared with the screen badge
	bool badgeFailed = false;
	std::string recFailureText;    // why the last recording failed; empty once a new one starts or none failed
	std::string shotStatusText = "Screenshot ready";  // the SHOT tooltip
	int pictureLines = displayPreferredLines.load();  // "Picture size": most rows of the picture; UI thread only, saved in the patch

	Display() {
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
		configButton(SHOT_PARAM, "Save screenshot");
		configButton(REC_PARAM, "Record video (press again to stop)");
		configButton(SEL_PARAM, "Select input (A, B, C)");
		configInput(BUS_A_INPUT, "Video bus A token");
		configInput(BUS_B_INPUT, "Video bus B token");
		configInput(BUS_C_INPUT, "Video bus C token");
		configInput(AUDIO_L_INPUT, "Audio left");
		configInput(AUDIO_R_INPUT, "Audio right, record only");
		configLight(SHOT_LIGHT, "Screenshot saved");
		configLight(SHOT_LIGHT_RED, "Screenshot failed");
		configLight(REC_LIGHT, "Recording");
		// A new Display starts with the folder the user picked last, in any patch.
		captureFolder = display_capture::lastPickedFolder();
	}

	// Closes any recording so its file is complete and playable. This runs when the module is deleted,
	// the patch is closed or Rack quits, always on the UI thread.
	~Display() override {
		audioInput.disconnect();
		if (session) {
			session->requestStop();
			finishing.push_back(std::move(session));
		}
		for (auto& recording : finishing) {
			recording->requestStop();
		}
		for (auto& recording : finishing) {
			if (recording->close(kCloseWaitMs)) {
				reportFinished(*recording);
			}
			else {
				WARN("Display: a recording did not finish in time: %s", recording->path().c_str());
			}
		}
		finishing.clear();
		// shotWriter's destructor writes any screenshots still queued and stops its thread.
	}

	void processInputs(const ProcessArgs& args) {
		int selection = selectedInput.load(std::memory_order_relaxed);
		if (selTrigger.process(params[SEL_PARAM].getValue() > 0.f)) {
			selection = displayNextInput(selection);
			selectedInput.store(selection, std::memory_order_relaxed);
		}
		Input& input = inputs[BUS_A_INPUT + selection];
		Output& thru = outputs[THRU_OUTPUT];
		const int channels = input.getChannels();
		thru.setChannels(channels);
		for (int channel = 0; channel < channels; ++channel) {
			thru.setVoltage(input.getVoltage(channel), channel);
		}
		const int busId = displayInputBusId(selection, channels > 0, channels > 0 ? input.getVoltage() : 0.f);
		const bool active = videoBusIsActive(busId);
		selectedBus.store(busId, std::memory_order_relaxed);
		for (int i = 0; i < 3; ++i) {
			lights[SEL_A_LIGHT + i * 2].setBrightnessSmooth(selection == i && active ? 1.f : 0.f, args.sampleTime);
			lights[SEL_A_LIGHT_RED + i * 2].setBrightnessSmooth(selection == i && !active ? 1.f : 0.f, args.sampleTime);
		}

		// Audio for REC. Nothing here locks, allocates or does I/O.
		const bool leftPatched = inputs[AUDIO_L_INPUT].isConnected();
		const bool rightPatched = inputs[AUDIO_R_INPUT].isConnected();
		const unsigned patched = (leftPatched ? 1u : 0u) | (rightPatched ? 2u : 0u);
		audioPatched.store(patched, std::memory_order_relaxed);
		engineRate.store(args.sampleRate, std::memory_order_relaxed);
		if (audioInput.connected()) {
			float left = 0.f;
			float right = 0.f;
			display_recorder::routeAudio(patched, display_recorder::voltsToSample(inputs[AUDIO_L_INPUT].getVoltageSum()),
				display_recorder::voltsToSample(inputs[AUDIO_R_INPUT].getVoltageSum()), left, right);
			audioInput.push(args.sampleRate, left, right);
		}
	}

	void process(const ProcessArgs& args) override {
		processInputs(args);
		// Presses are counted here, at audio rate, so even a very short click is seen. The UI thread acts on them.
		if (shotTrigger.process(params[SHOT_PARAM].getValue() > 0.f)) {
			shotPresses.fetch_add(1u, std::memory_order_relaxed);
		}
		if (recTrigger.process(params[REC_PARAM].getValue() > 0.f)) {
			recPresses.fetch_add(1u, std::memory_order_relaxed);
		}
	}

	void processBypass(const ProcessArgs& args) override {
		// Keep monitoring the current inputs for THRU and any take already in progress.
		processInputs(args);
	}

	int snapshotBusId() const {
		const int busId = selectedBus.load(std::memory_order_relaxed);
		return videoBusIsActive(busId) ? busId : 0;
	}

	json_t* dataToJson() override {
		json_t* rootJ = json_object();
		json_object_set_new(rootJ, "panelHp", json_integer(panelHp));
		json_object_set_new(rootJ, "selectedInput", json_integer(selectedInput.load(std::memory_order_relaxed)));
		// Written even when empty, so "default folder" is told apart from a patch that predates the setting.
		json_object_set_new(rootJ, "captureFolder", json_string(captureFolder.c_str()));
		json_object_set_new(rootJ, "pictureLines", json_integer(pictureLines));
		return rootJ;
	}

	void dataFromJson(json_t* rootJ) override {
		const json_int_t savedInput = json_integer_value(json_object_get(rootJ, "selectedInput"));
		const int input = savedInput >= std::numeric_limits<int>::min() && savedInput <= std::numeric_limits<int>::max()
			? static_cast<int>(savedInput) : -1;
		selectedInput.store(displayClampInput(input), std::memory_order_relaxed);
		if (json_t* hpJ = json_object_get(rootJ, "panelHp")) {
			panelHp = snapHp(static_cast<int>(json_integer_value(hpJ)));
		}
		// Explicit patch choices take precedence over the last menu choice.
		json_t* linesJ = json_object_get(rootJ, "pictureLines");
		pictureLines = displayClampLines(json_integer_value(linesJ), displayPreferredLines.load());
		if (json_t* folderJ = json_object_get(rootJ, "captureFolder")) {
			if (json_is_string(folderJ)) {
				captureFolder = json_string_value(folderJ);
			}
		}
	}

	// ---- UI thread ------------------------------------------------------------------------------

	// Once per UI frame, whether or not the module is on screen.
	void uiTick() {
		const double now = nowSeconds();

		// Button presses counted by process(). Several in one frame (a stalled UI) are handled in order.
		const unsigned shots = shotPresses.load(std::memory_order_relaxed);
		if (shots != handledShotPresses) {
			queueShots(shots - handledShotPresses, now);
			handledShotPresses = shots;
		}
		const unsigned recs = recPresses.load(std::memory_order_relaxed);
		while (handledRecPresses != recs) {
			handledRecPresses++;
			toggleRecording(now);
		}

		// A press that never got a picture: the screen is not being drawn (scrolled away), or the signal is gone.
		if (snapshotBusId() == 0) {
			onNoSignal();
		}
		if (pendingShots && now - pendingShotAt > kPictureWaitSeconds) {
			pendingShots = 0;
			shotFailed(now, "no picture to save (is the Display on screen?)");
		}
		if (pendingRecStart && now - pendingRecAt > kPictureWaitSeconds) {
			pendingRecStart = false;
			recordingOn = false;
			recFailed(now, "no picture to record (is the Display on screen?)");
		}

		// Results from the worker threads.
		display_capture::ShotResult shot;
		while (shotWriter.pollResult(shot)) {
			if (shot.ok) {
				INFO("Display: screenshot saved to %s", shot.path.c_str());
				shotOkAt = now;
				shotFailAt = -1e9;
				shotStatusText = "Screenshot saved";
			}
			else {
				shotFailed(now, shot.error);
			}
		}
		reapRecordings(now);

		updateLights(now);
	}

	// Called from the screen's draw() with the picture just drawn (RGBA, top row first). The pixels are
	// only valid during the call, so this copies what it needs.
	void onFrame(const unsigned char* rgba, int width, int height) {
		const double now = nowSeconds();
		while (pendingShots) {
			--pendingShots;
			takeShot(now, rgba, width, height);
		}
		if (pendingRecStart) {
			pendingRecStart = false;
			startRecording(rgba, width, height);
		}
		else if (session) {
			session->submit(rgba, width, height);
		}
	}

	// Called from draw() when the screen shows no picture (no signal). A press waiting for a picture fails at once.
	void onNoSignal() {
		const double now = nowSeconds();
		if (pendingShots) {
			pendingShots = 0;
			shotFailed(now, "no picture to save (NO VIDEO)");
		}
		if (pendingRecStart) {
			pendingRecStart = false;
			recordingOn = false;
			recFailed(now, "no picture to record (NO VIDEO)");
		}
	}

	RecBadge recBadge() const {
		if (recordingOn) {
			return RecBadge::Recording;
		}
		return badgeFailed ? RecBadge::Failed : RecBadge::None;
	}

	void takeShot(double now, const unsigned char* rgba, int width, int height) {
		if (!shotWriter.canAccept()) {
			shotFailed(now, "earlier screenshots are still being saved");
			return;
		}
		display_capture::ShotJob job;
		// This copy is all the UI thread does for a screenshot. Encoding and writing happen on the ShotWriter's thread.
		job.rgba.assign(rgba, rgba + static_cast<size_t>(width) * static_cast<size_t>(height) * 4u);
		job.width = width;
		job.height = height;
		job.folder = captureFolder;
		job.stem = display_capture::timestampStem(std::time(nullptr));
		if (!shotWriter.submit(std::move(job))) {
			shotFailed(now, "earlier screenshots are still being saved");
			return;
		}
		shotStatusText = "Saving screenshot";
	}

	void toggleRecording(double now) {
		if (recordingOn) {
			stopRecording();
			return;
		}
		if (snapshotBusId() == 0) {
			recFailed(now, "no picture to record (NO VIDEO)");
			return;
		}
		if (!display_recorder::platformSupportsRecording()) {
			recFailed(now, "video recording needs macOS");
			return;
		}
		recFailAt = -1e9;
		recFailureText.clear();
		recordingOn = true;
		pendingRecStart = true;
		pendingRecAt = now;
	}

	void queueShots(unsigned count, double now) {
		if (snapshotBusId() == 0) {
			shotFailed(now, "no picture to save (NO VIDEO)");
			return;
		}
		const unsigned capacity = display_capture::ShotWriter::kMaxQueued - pendingShots;
		pendingShots += std::min(count, capacity);
		pendingShotAt = now;
		if (count > capacity) {
			shotFailed(now, "too many screenshots requested");
		}
	}

	void requestShot() {
		queueShots(1, nowSeconds());
	}

	void requestToggleRecording() {
		toggleRecording(nowSeconds());
	}

	bool hasLockedRecSize(int& w, int& h) const {
		if (recordingOn && recWidth > 0 && recHeight > 0) {
			w = recWidth;
			h = recHeight;
			return true;
		}
		return false;
	}

	double recElapsedSeconds() const {
		return (recordingOn && session) ? session->elapsedSeconds() : 0.0;
	}

	void startRecording(const unsigned char* rgba, int width, int height) {
		// The worker picks the file name and opens the encoder; it must not touch this module, so it gets copies.
		display_recorder::SessionOptions options;
		options.fps = display_recorder::Session::kFps;
		options.makeSink = []() { return display_recorder::createFrameSink(); };
		const std::string folder = captureFolder;
		const std::string stem = display_capture::timestampStem(std::time(nullptr));
		options.choosePath = [folder, stem](std::string& path, std::string& error) {
			return display_capture::chooseNewFilePath(folder, stem, "mov", path, error);
		};
		options.pathDone = [](const std::string& path) { display_capture::releasePath(path); };
		// Sound is recorded only if a cable is in L or R right now. The movie's rate is the engine's rate now.
		const float rate = engineRate.load(std::memory_order_relaxed);
		const bool withAudio = audioPatched.load(std::memory_order_relaxed) != 0u && rate >= 8000.f && rate <= 768000.f;
		if (withAudio) {
			options.audio = audioInput.start(rate);
			options.audioSampleRate = static_cast<int>(rate + 0.5f);
		}
		session = std::make_shared<display_recorder::Session>(std::move(options), rgba, width, height);
		recWidth = width;
		recHeight = height;
	}

	// Second REC press. Returns at once: the worker writes the last frame and closes the file, and
	// reapRecordings() notices when it is done.
	void stopRecording() {
		recordingOn = false;
		pendingRecStart = false;
		recWidth = 0;
		recHeight = 0;
		audioInput.disconnect();
		if (session) {
			session->requestStop();
			finishing.push_back(std::move(session));
		}
	}

	static void reportFinished(display_recorder::Session& recording) {
		const display_recorder::SessionStats stats = recording.stats();
		if (recording.state() == display_recorder::SessionState::Finished) {
			INFO("Display: recording saved to %s (%u frames, %u dropped, %u repeated)", recording.path().c_str(),
				static_cast<unsigned>(stats.written), static_cast<unsigned>(stats.dropped), static_cast<unsigned>(stats.repeated));
			if (stats.hasAudio) {
				INFO("Display: audio %llu frames, %llu lost, peak %.1f dBFS", static_cast<unsigned long long>(stats.audioFrames),
					static_cast<unsigned long long>(stats.audioDropped), stats.audioPeak > 0.f ? 20.0 * std::log10(stats.audioPeak) : -200.0);
				if (stats.audioPeak <= 0.f) {
					WARN("Display: the audio inputs carried no signal during this recording (every sample was zero), so the sound track is silent");
				}
			}
			if (stats.stoppedForRateChange) {
				WARN("Display: the recording was ended because the engine sample rate changed");
			}
		}
		else {
			WARN("Display: recording failed: %s", recording.error().c_str());
		}
	}

	void reapRecordings(double now) {
		// The recording in progress failed by itself (folder not writable, disk full, encoder error).
		if (session && session->state() == display_recorder::SessionState::Failed) {
			const std::string why = session->error();
			audioInput.disconnect();
			session.reset();
			recordingOn = false;
			recWidth = 0;
			recHeight = 0;
			recFailed(now, why);
		}
		// The recorder ended itself: the engine sample rate changed while sound was being recorded. The file
		// is complete up to that point. Pressing REC again starts a new movie at the new rate.
		if (session && session->state() == display_recorder::SessionState::Finished) {
			recordingOn = false;
			recWidth = 0;
			recHeight = 0;
			audioInput.disconnect();
			finishing.push_back(std::move(session));
		}
		for (size_t i = 0; i < finishing.size();) {
			const display_recorder::SessionState state = finishing[i]->state();
			if (state == display_recorder::SessionState::Finished) {
				reportFinished(*finishing[i]);
				finishing.erase(finishing.begin() + static_cast<std::ptrdiff_t>(i));
			}
			else if (state == display_recorder::SessionState::Failed) {
				const std::string why = finishing[i]->error();
				finishing.erase(finishing.begin() + static_cast<std::ptrdiff_t>(i));
				recFailed(now, why);
			}
			else {
				i++;
			}
		}
	}

	void shotFailed(double now, const std::string& why) {
		WARN("Display: screenshot failed: %s", why.c_str());
		shotFailAt = now;
		shotOkAt = -1e9;
		shotStatusText = "Screenshot failed: " + why;
	}

	void recFailed(double now, const std::string& why) {
		WARN("Display: recording failed: %s", why.c_str());
		recFailAt = now;
		recFailureText = why.empty() ? std::string("unknown error") : why;
	}

	// SHOT light: a white blink when a screenshot was saved, red pulses when one failed.
	// REC light: lit the whole time a recording runs (it breathes between 45 % and 100 %, never off),
	// and a fast red flicker when a recording failed. The lights belong to the UI thread: process() never writes them.
	void updateLights(double now) {
		float white = 0.f;
		float red = 0.f;
		const double sinceShotFail = now - shotFailAt;
		if (sinceShotFail < kFailCueSeconds) {
			red = std::fmod(sinceShotFail, kFailPulseSeconds) < kFailPulseSeconds * 0.5 ? 1.f : 0.f;
		}
		else if (now - shotOkAt < kShotFlashSeconds) {
			white = 1.f;
		}
		lights[SHOT_LIGHT].setBrightness(white);
		lights[SHOT_LIGHT_RED].setBrightness(red);

		float rec = 0.f;
		const double sinceRecFail = now - recFailAt;
		if (recordingOn) {
			rec = 0.45f + 0.55f * (0.5f + 0.5f * static_cast<float>(std::sin(now * kTwoPi / kRecPulseSeconds)));
		}
		else if (sinceRecFail < kFailCueSeconds) {
			rec = std::fmod(sinceRecFail, kFailPulseSeconds) < kFailPulseSeconds * 0.5 ? 1.f : 0.f;
		}
		lights[REC_LIGHT].setBrightness(rec);
		recGlow = rec;
		badgeFailed = !recordingOn && sinceRecFail < kBadgeFailSeconds;
	}

	// ---- Folder (right-click menu) --------------------------------------------------------------

	// The folder a capture would go to now: the chosen one if it exists, else the default.
	std::string effectiveFolder() const {
		return display_capture::resolveCaptureFolder(captureFolder);
	}

	// Menu action. Opens the system folder picker, so it must only run from a menu click.
	void chooseCaptureFolder() {
		std::string start = effectiveFolder();
		if (!display_capture::directoryExists(start)) {
			start = display_capture::homeDirectory();
		}
		char* picked = osdialog_file(OSDIALOG_OPEN_DIR, start.empty() ? nullptr : start.c_str(), nullptr, nullptr);
		if (!picked) {
			return;
		}
		const std::string path = picked;
		std::free(picked);
		if (path.empty()) {
			return;
		}
		captureFolder = path;
		display_capture::setLastPickedFolder(path);
		INFO("Display: capture folder is now %s", path.c_str());
	}

	void useDefaultFolder() {
		captureFolder.clear();
		display_capture::setLastPickedFolder("");
	}

	void showCaptureFolder() {
		system::openDirectory(effectiveFolder());
	}
};

// Flat panel face. It covers the SVG panel so the width can change at run time.
struct DisplayFaceWidget : Widget {
	void draw(const DrawArgs& args) override {
		nvgBeginPath(args.vg);
		nvgRect(args.vg, 0.f, 0.f, box.size.x, box.size.y);
		nvgFillColor(args.vg, nvgRGB(0xe8, 0xe8, 0xe6));
		nvgFill(args.vg);
	}
};

// Dark bezel behind the picture. Its box is the picture plus kBezelMm on each side.
struct DisplayBezelWidget : Widget {
	void draw(const DrawArgs& args) override {
		nvgBeginPath(args.vg);
		nvgRoundedRect(args.vg, 0.f, 0.f, box.size.x, box.size.y, mm2px(kScreenCornerMm + kBezelMm));
		nvgFillColor(args.vg, nvgRGB(14, 14, 16));
		nvgFill(args.vg);
	}
};

#ifdef __APPLE__
void* displayWatchWake(GLFWwindow* window, std::function<void()> leaveFullscreen);
void displayUnwatchWake(void* handle);
// display_wake_mac.mm reports what it does at sleep and wake here.
void displayWakeLog(const char* text) { INFO("%s", text); }
#endif

struct FullscreenPicture : OpaqueWidget {
#ifdef __APPLE__
	void* wakeWatch = nullptr;
#endif
	struct HudState {
		Display::RecBadge badge = Display::RecBadge::None;
		bool recording = false;
		float recGlow = 0.f;
		double recElapsed = 0.0;
		bool shotFlashing = false;
		bool shotFailed = false;
	};
	std::function<void(const DrawArgs&)> paint;
	std::function<HudState()> queryHud;
	std::function<void()> onShot;
	std::function<void()> onToggleRec;
	bool restoreWindow = false;
	std::function<void()> closed;

	// Wall time includes time spent asleep on macOS.
	std::chrono::system_clock::time_point lastStep = std::chrono::system_clock::now();
	Vec lastMouse {-1.f, -1.f};
	bool hasMouse = false;
	Rect lastRecBadgeRect {};

	Rect hudBarRect() const {
		const float barW = 288.f;
		const float barH = 34.f;
		return Rect(Vec((box.size.x - barW) * 0.5f, box.size.y - barH - 18.f), Vec(barW, barH));
	}
	Rect shotBtnRect() const {
		const Rect bar = hudBarRect();
		return Rect(Vec(bar.pos.x + 8.f, bar.pos.y + 5.f), Vec(74.f, bar.size.y - 10.f));
	}
	Rect recBtnRect() const {
		const Rect bar = hudBarRect();
		return Rect(Vec(bar.pos.x + 88.f, bar.pos.y + 5.f), Vec(118.f, bar.size.y - 10.f));
	}
	Rect exitBtnRect() const {
		const Rect bar = hudBarRect();
		return Rect(Vec(bar.pos.x + 212.f, bar.pos.y + 5.f), Vec(68.f, bar.size.y - 10.f));
	}
	// Only show the bottom bar when the cursor is intentionally moved near the bottom edge.
	bool hudVisible() const {
		return hasMouse && box.size.y > 0.f && lastMouse.y >= box.size.y - 68.f;
	}

	static std::string formatElapsed(double seconds) {
		const int total = std::max(0, static_cast<int>(seconds));
		const int mins = total / 60;
		const int secs = total % 60;
		char buf[24];
		std::snprintf(buf, sizeof(buf), "%d:%02d", mins, secs);
		return std::string(buf);
	}

	void step() override {
		const auto now = std::chrono::system_clock::now();
		if (now - lastStep >= std::chrono::seconds(10)) {
			requestDelete();
			return;
		}
		lastStep = now;
		box.size = parent->box.size;
		OpaqueWidget::step();
	}

	void draw(const DrawArgs& args) override {
		nvgBeginPath(args.vg);
		nvgRect(args.vg, 0, 0, box.size.x, box.size.y);
		nvgFillColor(args.vg, nvgRGB(0, 0, 0));
		nvgFill(args.vg);
		if (paint) paint(args);

		const HudState hud = queryHud ? queryHud() : HudState {};
		lastRecBadgeRect = Rect {};
		// Simple top-left REC indicator (red dot + REC) whenever recording is active or failed.
		// Drawn with NanoVG over the finished picture, so never inside recorded frames or screenshots.
		float badgeBottom = 16.f;
		if (hud.badge != Display::RecBadge::None) {
			const bool failed = hud.badge == Display::RecBadge::Failed;
			const std::string text = failed ? "REC FAILED" : ("REC  " + formatElapsed(hud.recElapsed));
			const float margin = 16.f;
			const float height = 24.f;
			const float padding = 9.f;
			const float dotRadius = 4.5f;
			const float gap = 6.f;
			rasterlab_panel::useLabelFont(args.vg);
			nvgFontSize(args.vg, 13.f);
			nvgTextAlign(args.vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
			const float textWidth = nvgTextBounds(args.vg, 0.f, 0.f, text.c_str(), nullptr, nullptr);
			const float width = padding + dotRadius * 2.f + gap + textWidth + padding;
			if (!failed) {
				lastRecBadgeRect = Rect(Vec(margin, margin), Vec(width, height));
			}
			badgeBottom = margin + height + 8.f;
			nvgBeginPath(args.vg);
			nvgRoundedRect(args.vg, margin, margin, width, height, height * 0.5f);
			nvgFillColor(args.vg, nvgRGBA(0, 0, 0, 185));
			nvgFill(args.vg);
			const float glow = failed ? 1.f : std::clamp(hud.recGlow, 0.45f, 1.f);
			nvgBeginPath(args.vg);
			nvgCircle(args.vg, margin + padding + dotRadius, margin + height * 0.5f, dotRadius);
			nvgFillColor(args.vg, nvgRGBA(237, 44, 36, static_cast<unsigned char>(255.f * glow)));
			nvgFill(args.vg);
			nvgFillColor(args.vg, nvgRGB(245, 245, 245));
			nvgText(args.vg, margin + padding + dotRadius * 2.f + gap, margin + height * 0.5f, text.c_str(), nullptr);
		}
		if (hud.shotFlashing || hud.shotFailed) {
			const char* text = hud.shotFailed ? "SHOT FAILED" : "SHOT SAVED";
			const float margin = 16.f;
			const float height = 22.f;
			const float padding = 9.f;
			rasterlab_panel::useLabelFont(args.vg);
			nvgFontSize(args.vg, 12.f);
			nvgTextAlign(args.vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
			const float textWidth = nvgTextBounds(args.vg, 0.f, 0.f, text, nullptr, nullptr);
			const float width = padding * 2.f + textWidth;
			nvgBeginPath(args.vg);
			nvgRoundedRect(args.vg, margin, badgeBottom, width, height, height * 0.5f);
			nvgFillColor(args.vg, nvgRGBA(0, 0, 0, 185));
			nvgFill(args.vg);
			nvgFillColor(args.vg, hud.shotFailed ? nvgRGB(237, 88, 80) : nvgRGB(245, 245, 245));
			nvgText(args.vg, margin + padding, badgeBottom + height * 0.5f, text, nullptr);
		}

		if (hudVisible()) {
			const Rect bar = hudBarRect();
			const Rect shotR = shotBtnRect();
			const Rect recR = recBtnRect();
			const Rect exitR = exitBtnRect();
			rasterlab_panel::useLabelFont(args.vg);
			nvgBeginPath(args.vg);
			nvgRoundedRect(args.vg, bar.pos.x, bar.pos.y, bar.size.x, bar.size.y, 7.f);
			nvgFillColor(args.vg, nvgRGBA(12, 12, 14, 210));
			nvgFill(args.vg);
			nvgStrokeColor(args.vg, nvgRGBA(255, 255, 255, 36));
			nvgStrokeWidth(args.vg, 1.f);
			nvgStroke(args.vg);

			auto drawPill = [&](const Rect& r, const char* label, bool hot, bool redDot, float dotGlow) {
				nvgBeginPath(args.vg);
				nvgRoundedRect(args.vg, r.pos.x, r.pos.y, r.size.x, r.size.y, 4.f);
				nvgFillColor(args.vg, hot ? nvgRGBA(255, 255, 255, 42) : nvgRGBA(255, 255, 255, 18));
				nvgFill(args.vg);
				nvgFontSize(args.vg, 12.f);
				nvgTextAlign(args.vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
				float tx = r.pos.x + r.size.x * 0.5f;
				const float ty = r.pos.y + r.size.y * 0.5f;
				if (redDot) {
					nvgBeginPath(args.vg);
					nvgCircle(args.vg, r.pos.x + 12.f, ty, 4.f);
					nvgFillColor(args.vg, nvgRGBA(237, 44, 36, static_cast<unsigned char>(255.f * std::clamp(dotGlow, 0.45f, 1.f))));
					nvgFill(args.vg);
					tx += 6.f;
				}
				nvgFillColor(args.vg, nvgRGB(245, 245, 245));
				nvgText(args.vg, tx, ty, label, nullptr);
			};

			drawPill(shotR, "SHOT (S)", shotR.contains(lastMouse), false, 0.f);
			const std::string recLabel = hud.recording ? ("STOP " + formatElapsed(hud.recElapsed)) : std::string("REC (R)");
			drawPill(recR, recLabel.c_str(), recR.contains(lastMouse), hud.recording, hud.recGlow);
			drawPill(exitR, "EXIT", exitR.contains(lastMouse), false, 0.f);
		}
	}

	void onHover(const HoverEvent& e) override {
		lastMouse = e.pos;
		hasMouse = true;
		OpaqueWidget::onHover(e);
	}

	void onButton(const ButtonEvent& e) override {
		lastMouse = e.pos;
		hasMouse = true;
		OpaqueWidget::onButton(e);
		if (e.button == GLFW_MOUSE_BUTTON_LEFT && e.action == GLFW_PRESS) {
			if (queryHud && queryHud().recording && lastRecBadgeRect.size.x > 0.f && lastRecBadgeRect.contains(e.pos)) {
				if (onToggleRec) onToggleRec();
				e.consume(this);
				return;
			}
			if (hudVisible()) {
				if (shotBtnRect().contains(e.pos)) {
					if (onShot) onShot();
					e.consume(this);
					return;
				}
				if (recBtnRect().contains(e.pos)) {
					if (onToggleRec) onToggleRec();
					e.consume(this);
					return;
				}
				if (exitBtnRect().contains(e.pos)) {
					e.consume(this);
					requestDelete();
					return;
				}
			}
			requestDelete();
		}
	}

	void onHoverKey(const HoverKeyEvent& e) override {
		if (e.action == GLFW_PRESS) {
			if (e.key == GLFW_KEY_ESCAPE) {
				e.consume(this);
				requestDelete();
				return;
			}
			// isKeyCommand checks the layout-mapped keyName (works on Dvorak, QWERTY, AZERTY, etc.).
			if (e.isKeyCommand(GLFW_KEY_R)) {
				if (onToggleRec) onToggleRec();
				e.consume(this);
				return;
			}
			if (e.isKeyCommand(GLFW_KEY_S)) {
				if (onShot) onShot();
				e.consume(this);
				return;
			}
		}
		OpaqueWidget::onHoverKey(e);
	}

	void onRemove(const RemoveEvent& e) override {
		#ifdef __APPLE__
		displayUnwatchWake(wakeWatch);
		wakeWatch = nullptr;
#endif
		if (closed) closed();
		if (restoreWindow && APP && APP->window) APP->window->setFullScreen(false);
		OpaqueWidget::onRemove(e);
	}
};

struct DisplayFrameWidget : TransparentWidget {
	Display* module = nullptr;
	int nvgImage = 0;
	int imageWidth = 0;
	int imageHeight = 0;
	std::vector<unsigned char> opaqueUpload;

	std::shared_ptr<int> lifetime = std::make_shared<int>(0);
	bool presenting = false;
	std::weak_ptr<display_recorder::Session> sinkSession;

	void onButton(const ButtonEvent& e) override {
		if (module && e.button == GLFW_MOUSE_BUTTON_LEFT) e.consume(this);
	}

	void onDoubleClick(const DoubleClickEvent& e) override {
		if (!module || presenting) return;
		e.consume(this);
		auto* overlay = new FullscreenPicture;
		overlay->box.size = APP->scene->box.size;
		overlay->restoreWindow = !APP->window->isFullScreen();
		presenting = true;
		std::weak_ptr<int> alive = lifetime;
		overlay->paint = [this, alive, overlay](const DrawArgs& args) {
			if (alive.expired()) {
				overlay->requestDelete();
				return;
			}
			const float scale = std::min(overlay->box.size.x / box.size.x, overlay->box.size.y / box.size.y);
			nvgSave(args.vg);
			nvgTranslate(args.vg, (overlay->box.size.x - box.size.x * scale) / 2.f,
				(overlay->box.size.y - box.size.y * scale) / 2.f);
			nvgScale(args.vg, scale, scale);
			drawPicture(args, true);
			nvgRestore(args.vg);
		};
		overlay->queryHud = [this, alive]() {
			FullscreenPicture::HudState s;
			if (!alive.expired() && module) {
				const double now = nowSeconds();
				s.badge = module->recBadge();
				s.recording = module->recordingOn;
				s.recGlow = module->recGlow;
				s.recElapsed = module->recElapsedSeconds();
				s.shotFlashing = now - module->shotOkAt < 1.2;
				s.shotFailed = now - module->shotFailAt < 2.5;
			}
			return s;
		};
		overlay->onShot = [this, alive]() {
			if (!alive.expired() && module) module->requestShot();
		};
		overlay->onToggleRec = [this, alive]() {
			if (!alive.expired() && module) module->requestToggleRecording();
		};
		overlay->closed = [this, alive]() { if (!alive.expired()) presenting = false; };
		APP->scene->addChild(overlay);
		if (overlay->restoreWindow) APP->window->setFullScreen(true);
#ifdef __APPLE__
		auto* window = APP->window;
		overlay->wakeWatch = displayWatchWake(window->win, [overlay, window]() {
			if (overlay->restoreWindow) {
				overlay->restoreWindow = false;
				window->setFullScreen(false);
			}
			overlay->requestDelete();
		});
#endif
	}

	DisplayFrameWidget() = default;
	~DisplayFrameWidget() override {
		renderService().forget(this);
	}

	void syncRecordingSink() {
		if (!module) {
			return;
		}
		std::shared_ptr<display_recorder::Session> active = module->recordingOn ? module->session : nullptr;
		std::shared_ptr<display_recorder::Session> prev = sinkSession.lock();
		if (active == prev) {
			return;
		}
		sinkSession = active;
		if (active) {
			std::weak_ptr<display_recorder::Session> weak = active;
			renderService().setFrameSink(this, [weak](const unsigned char* rgba, int w, int h) {
				if (auto s = weak.lock()) {
					s->submit(rgba, w, h);
				}
			});
		}
		else {
			renderService().setFrameSink(this, nullptr);
		}
	}

	// Runs every UI frame from the module widget's step(), drawn or not. Registers the bus with the render service,
	// which draws it when no draw() does, and passes each new picture to SHOT and REC. So SHOT and REC work with the
	// Display scrolled out of view. With the plugin setting "Keep video running when hidden" off, nothing happens
	// here and draw() feeds SHOT and REC as before.
	void serviceStep() {
		if (!module) {
			return;
		}
		syncRecordingSink();
		int width = 0;
		int height = 0;
		renderSize(width, height);
		const RenderService::Taken taken = renderService().touch(this, module->snapshotBusId(), width, height);
		if (!taken.fresh) {
			return;
		}
		if (taken.signal && taken.pixels->size() == static_cast<size_t>(width) * static_cast<size_t>(height) * 4u) {
			module->onFrame(taken.pixels->data(), width, height);
			syncRecordingSink();
		}
		else if (!taken.signal) {
			module->onNoSignal();
			syncRecordingSink();
		}
	}

	// Device pixels per Rack pixel: zoom times the window's pixel ratio (the larger of the two, so a
	// HiDPI display is not counted twice).
	float devicePixelScale() {
		const float ratio = APP && APP->window ? std::max(APP->window->pixelRatio, APP->window->windowRatio) : 1.f;
		return getAbsoluteZoom() * ratio;
	}

	// The picture is 4:3. Rows follow the on-screen height, clamped to [480, the Display's picture size choice],
	// and width is four thirds of the rows, capped at 2048. While a recording is active, lock the size so zooming
	// or entering fullscreen does not reallocate the renderer or force bilinear scaling in the recorder.
	void renderSize(int& width, int& height) {
		if (module && module->hasLockedRecSize(width, height)) {
			return;
		}
		displayPictureSize(box.size.y * devicePixelScale(), module ? module->pictureLines : displayPreferredLines.load(), width, height);
	}

	// Rounded picture outline, used for the background, the image and the edge stroke.
	void picturePath(const DrawArgs& args, bool fullscreen) {
		nvgBeginPath(args.vg);
		if (fullscreen) nvgRect(args.vg, 0.f, 0.f, box.size.x, box.size.y);
		else nvgRoundedRect(args.vg, 0.f, 0.f, box.size.x, box.size.y, mm2px(kScreenCornerMm));
	}

	void draw(const DrawArgs& args) override {
		if (presenting) return;
		drawPicture(args, false);
		drawRecBadge(args);
	}

	void drawPicture(const DrawArgs& args, bool fullscreen) {
		picturePath(args, fullscreen);
		nvgFillColor(args.vg, nvgRGB(4, 6, 9));
		nvgFill(args.vg);

		if (!module) {
			if (!fullscreen) drawLabel(args, "NO VIDEO");
			if (!fullscreen) drawFrame(args);
			return;
		}

		int width = 0;
		int height = 0;
		renderSize(width, height);
		const RenderService::Result picture = renderService().frame(this, module->snapshotBusId(), width, height);
		const std::vector<unsigned char>& rgba = *picture.pixels;
		// With "Keep video running when hidden" on, or with "Render video on its own thread" on, serviceStep() already
		// passed this picture to SHOT and REC.
		const bool drawFeeds = !renderService().feedsFromStep();
		if (picture.pending) {
			// Render thread, first request for this bus and size: its picture is not finished yet. Draw the last
			// picture if there is one at this size, otherwise the dark screen, and no label: this is not NO VIDEO.
			if (nvgImage && width == imageWidth && height == imageHeight) {
				NVGpaint paint = nvgImagePattern(args.vg, 0.f, 0.f, box.size.x, box.size.y, 0.f, nvgImage, 1.f);
				picturePath(args, fullscreen);
				nvgFillPaint(args.vg, paint);
				nvgFill(args.vg);
			}
			if (!fullscreen) drawFrame(args);
			return;
		}
		if (!picture.signal) {
			if (drawFeeds) {
				module->onNoSignal();
			}
			drawLabel(args, picture.cycle ? "CYCLE" : "NO VIDEO");
			if (!fullscreen) drawFrame(args);
			return;
		}

		if (!rgba.empty() && rgba.size() == static_cast<size_t>(width) * static_cast<size_t>(height) * 4u) {
			// The SHOT and REC buttons take their pictures here, from the renderer's buffer. Anything NanoVG
			// draws afterwards (labels, the REC badge, the frame stroke) is not in them. The picture comes from the
			// render service, which draws a bus once per UI frame however many consumers ask for it.
			if (drawFeeds) {
				module->onFrame(rgba.data(), width, height);
			}
			if (!nvgImage || width != imageWidth || height != imageHeight) {
				if (nvgImage) {
					nvgDeleteImage(args.vg, nvgImage);
				}
				nvgImage = nvgCreateImageRGBA(args.vg, width, height, 0, display_upload::opaquePixels(rgba, opaqueUpload));
				imageWidth = width;
				imageHeight = height;
			}
			else if (picture.fresh) {
				// Thread mode: a picture this widget has already uploaded is not uploaded again.
				nvgUpdateImage(args.vg, nvgImage, display_upload::opaquePixels(rgba, opaqueUpload));
			}
		}

		if (nvgImage) {
			NVGpaint paint = nvgImagePattern(args.vg, 0.f, 0.f, box.size.x, box.size.y, 0.f, nvgImage, 1.f);
			picturePath(args, fullscreen);
			nvgFillPaint(args.vg, paint);
			nvgFill(args.vg);
		}

		// The bus graph loops back on itself (or is too deep). The last good frame is shown.
		if (picture.cycle) {
			drawLabel(args, "CYCLE");
		}
		if (!fullscreen) drawFrame(args);
	}

	void onRemove(const RemoveEvent& e) override {
		if (nvgImage && APP && APP->window) {
			nvgDeleteImage(APP->window->vg, nvgImage);
			nvgImage = 0;
		}
		TransparentWidget::onRemove(e);
	}

	void drawLabel(const DrawArgs& args, const char* label) {
		rasterlab_panel::useLabelFont(args.vg);
		nvgFontSize(args.vg, 13.f);
		nvgTextAlign(args.vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
		nvgFillColor(args.vg, nvgRGB(196, 196, 196));
		nvgText(args.vg, box.size.x * 0.5f, box.size.y * 0.5f, label, nullptr);
	}

	void drawFrame(const DrawArgs& args) {
		nvgBeginPath(args.vg);
		nvgRoundedRect(args.vg, 0.5f, 0.5f, box.size.x - 1.f, box.size.y - 1.f, mm2px(kScreenCornerMm));
		nvgStrokeColor(args.vg, nvgRGBA(255, 255, 255, 40));
		nvgStrokeWidth(args.vg, 1.f);
		nvgStroke(args.vg);
	}

	// A small badge in the top left corner of the picture: a red dot and "REC" while recording, and
	// "REC FAILED" for a few seconds after a recording failed. It is drawn here with NanoVG, over the
	// finished picture, so it is never part of a recorded frame or a screenshot.
	void drawRecBadge(const DrawArgs& args) {
		if (!module) {
			return;
		}
		const Display::RecBadge badge = module->recBadge();
		if (badge == Display::RecBadge::None) {
			return;
		}
		const bool failed = badge == Display::RecBadge::Failed;
		const char* text = failed ? "REC FAILED" : "REC";

		const float margin = 7.f;
		const float height = 17.f;
		const float padding = 6.f;
		const float dotRadius = 4.f;
		const float gap = 5.f;
		rasterlab_panel::useLabelFont(args.vg);
		nvgFontSize(args.vg, 11.f);
		nvgTextAlign(args.vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
		const float textWidth = nvgTextBounds(args.vg, 0.f, 0.f, text, nullptr, nullptr);
		const float width = padding + dotRadius * 2.f + gap + textWidth + padding;
		if (width + margin * 2.f > box.size.x) {
			return;
		}

		nvgBeginPath(args.vg);
		nvgRoundedRect(args.vg, margin, margin, width, height, height * 0.5f);
		nvgFillColor(args.vg, nvgRGBA(0, 0, 0, 170));
		nvgFill(args.vg);

		const float glow = failed ? 1.f : std::clamp(module->recGlow, 0.f, 1.f);
		nvgBeginPath(args.vg);
		nvgCircle(args.vg, margin + padding + dotRadius, margin + height * 0.5f, dotRadius);
		nvgFillColor(args.vg, nvgRGBA(237, 44, 36, static_cast<unsigned char>(255.f * glow)));
		nvgFill(args.vg);

		nvgFillColor(args.vg, nvgRGB(240, 240, 240));
		nvgText(args.vg, margin + padding + dotRadius * 2.f + gap, margin + height * 0.5f, text, nullptr);
	}
};

namespace {
// Moves a widget so its centre sits at centreMm (for widgets whose size is known).
void centreAt(Widget* w, Vec centreMm) {
	w->box.pos = mm2px(centreMm) - w->box.size * 0.5f;
}

// Moves a label made by createPanelTextAt so its right edge (rightAligned) or left edge is at anchorMm.x
// and its vertical centre is at anchorMm.y.
void anchorTextAt(rasterlab_panel::PanelText* label, Vec anchorMm, bool rightAligned) {
	const Vec anchor = mm2px(anchorMm);
	label->box.pos = Vec(rightAligned ? anchor.x - label->box.size.x : anchor.x, anchor.y - label->box.size.y * 0.5f);
}
}

struct DisplayWidget : ModuleWidget {
	Display* displayModule = nullptr;
	int hp = kDefaultHp;

	DisplayFaceWidget* face = nullptr;
	rasterlab_panel::PanelText* seriesText = nullptr;
	rasterlab_panel::PanelText* numberText = nullptr;
	rasterlab_panel::PanelText* title = nullptr;
	Widget* bezel = nullptr;
	DisplayFrameWidget* screen = nullptr;
	rasterlab_panel::PanelText* inputLabels[3] {};
	Widget* busInputs[3] {};
	Widget* inputLights[3] {};
	ParamWidget* selButton = nullptr;
	rasterlab_panel::PanelText* selLabel = nullptr;
	rasterlab_panel::OutputPlate* thruPlate = nullptr;
	PJ301MPort* thruOut = nullptr;
	ParamWidget* shotButton = nullptr;
	TextTipLight<MediumLight<WhiteRedLight>>* shotLight = nullptr;
	rasterlab_panel::PanelText* shotLabel = nullptr;
	PortWidget* audioPorts[2] = {nullptr, nullptr};
	rasterlab_panel::PanelText* audioLabels[2] = {nullptr, nullptr};
	ParamWidget* recButton = nullptr;
	TextTipLight<MediumLight<RedLight>>* recLight = nullptr;
	rasterlab_panel::PanelText* recLabel = nullptr;

	DisplayWidget(Display* module) {
		using namespace rasterlab_panel;
		displayModule = module;
		setModule(module);
		// The SVG only sets the initial size and the browser preview. The face draws the panel.
		setPanel(createPanel(asset::plugin(pluginInstance, "res/Display.svg")));

		face = new DisplayFaceWidget();
		addChild(face);

		// The one-line header (see the layout comment at the top of this file), built here as separate parts
		// instead of by addPanelHeader because the panel changes width: applyPanelHp places all three from the
		// screen's real edges. The series line is left-aligned and the number right-aligned, so each one
		// hangs from its own bezel edge whatever its width.
		seriesText = createPanelTextAt(Vec(0.f, kSeriesYMm), SERIES_TEXT, SERIES_MM, NVG_ALIGN_LEFT, nvgRGB(90, 90, 88));
		addChild(seriesText);
		numberText = createPanelTextAt(Vec(0.f, kNumberYMm), catalogueNumber("16"), NUMBER_MM, NVG_ALIGN_RIGHT);
		addChild(numberText);
		title = createPanelText(Vec(0.f, kTitleMm), "DISPLAY", TITLE_MM);
		addChild(title);

		bezel = new DisplayBezelWidget();
		addChild(bezel);

		screen = new DisplayFrameWidget();
		screen->module = module;
		addChild(screen);

		for (int i = 0; i < 3; ++i) {
			inputLabels[i] = createPanelTextAt(Vec(0.f, 0.f), std::string(1, 'A' + i), LABEL_MM, NVG_ALIGN_LEFT);
			addChild(inputLabels[i]);
			auto* port = createInputCentered<PJ301MPort>(Vec(0.f, 0.f), module, Display::BUS_A_INPUT + i);
			addInput(port);
			busInputs[i] = port;
			inputLights[i] = createLightCentered<SmallLight<GreenRedLight>>(Vec(0.f, 0.f), module, Display::SEL_A_LIGHT + i * 2);
			addChild(inputLights[i]);
		}
		// Audio for the movie: plain L and R jacks, labelled like A/B/C. Positions are set in applyPanelHp.
		for (int i = 0; i < 2; ++i) {
			audioLabels[i] = createPanelText(Vec(0.f, 0.f), i == 0 ? "L" : "R", LABEL_MM);
			addChild(audioLabels[i]);
			audioPorts[i] = createInputCentered<PJ301MPort>(Vec(0.f, 0.f), module, Display::AUDIO_L_INPUT + i);
			addInput(audioPorts[i]);
		}
		selButton = createParamCentered<LEDButton>(Vec(0.f, 0.f), module, Display::SEL_PARAM);
		addParam(selButton);
		selLabel = createPanelText(Vec(0.f, 0.f), "SEL", LABEL_MM);
		addChild(selLabel);

		// THRU: black plate with the jack on it, as on the other modules. The plate goes first so the jack draws on top.
		thruPlate = createOutputPlate(Vec(0.f, 0.f), "THRU");
		addChild(thruPlate);
		thruOut = createOutputCentered<PJ301MPort>(Vec(0.f, 0.f), module, Display::THRU_OUTPUT);
		addOutput(thruOut);

		// SHOT and REC: a button with its light over it (lights ignore the mouse, so the click reaches the
		// button), and the name on the outer side. The label's side is set in applyPanelHp.
		shotButton = createParamCentered<LEDButton>(Vec(0.f, 0.f), module, Display::SHOT_PARAM);
		addParam(shotButton);
		shotLight = createLightCentered<TextTipLight<MediumLight<WhiteRedLight>>>(Vec(0.f, 0.f), module, Display::SHOT_LIGHT);
		shotLight->tipText = [light = shotLight]() {
			const Display* d = dynamic_cast<const Display*>(light->module);
			return d ? d->shotStatusText : std::string("Screenshot");
		};
		addChild(shotLight);
		shotLabel = createPanelTextAt(Vec(0.f, 0.f), "SHOT", LABEL_MM, NVG_ALIGN_RIGHT);
		addChild(shotLabel);

		recButton = createParamCentered<LEDButton>(Vec(0.f, 0.f), module, Display::REC_PARAM);
		addParam(recButton);
		recLight = createLightCentered<TextTipLight<MediumLight<RedLight>>>(Vec(0.f, 0.f), module, Display::REC_LIGHT);
		recLight->tipText = [light = recLight]() {
			const Display* d = dynamic_cast<const Display*>(light->module);
			if (!d) {
				return std::string("Recording");
			}
			return display_capture::recTooltipText(d->recordingOn, d->recElapsedSeconds(), d->recFailureText);
		};
		addChild(recLight);
		recLabel = createPanelTextAt(Vec(0.f, 0.f), "REC", LABEL_MM, NVG_ALIGN_LEFT);
		addChild(recLabel);

		applyPanelHp(module ? module->panelHp : kDefaultHp);
	}

	// Sets the panel width and positions every part for it. Called on load, on menu change and
	// whenever the module's saved width differs from the widget's.
	void applyPanelHp(int newHp) {
		using namespace rasterlab_panel;
		hp = snapHp(newHp);
		if (displayModule) {
			displayModule->panelHp = hp;
		}

		const float W = hp * HP_MM;
		const float cx = W * 0.5f;
		// Rack's addModule throws, and Rack aborts, unless a module is exactly RACK_GRID_HEIGHT (380 px)
		// tall. mm2px(128.5 mm) is 379.43 px, so size the box in grid units, never from millimetres.
		box.size = Vec(hp * RACK_GRID_WIDTH, RACK_GRID_HEIGHT);
		face->box.pos = Vec(0.f, 0.f);
		face->box.size = box.size;

		// The picture is 4:3. It is as wide as the panel allows (up to kScreenWidthMm), and it sits
		// centred vertically in the band between the header and the bottom strip. On a narrow panel
		// that leaves equal space above and below.
		const float screenW = std::min(kScreenWidthMm, W - 2.f * kScreenMarginMm);
		const float screenH = screenW / kScreenAspect;
		const Vec screenCentre(cx, (kScreenTopMm + kScreenBottomMm) * 0.5f);
		placeMm(screen, screenCentre, Vec(screenW, screenH));
		const float bezelHalf = screenW * 0.5f + kBezelMm;
		placeMm(bezel, screenCentre, Vec(2.f * bezelHalf, screenH + 2.f * kBezelMm));

		// Header, one line. DISPLAY is centred; the series line hangs from the bezel's left edge and the
		// number from its right edge, both placed from the picture's real edges at this width. The series
		// line is hidden when its right end would come within kSeriesGapMm of the title's left end (15 HP and
		// narrower, with the measured widths); the number is 10.33 mm wide and never gets near the title.
		centreAt(title, Vec(cx, kTitleMm));
		anchorTextAt(seriesText, Vec(cx - bezelHalf, kSeriesYMm), false);
		anchorTextAt(numberText, Vec(cx + bezelHalf, kNumberYMm), true);
		seriesText->visible = (cx - bezelHalf) + kSeriesWidthMm + kSeriesGapMm <= cx - kTitleWidthMm * 0.5f;

		// The strip row holds, left to right: [SHOT] A B C SEL THRU [L R] [REC], at one pitch, centred on the panel.
		//  - 24 HP and wider: all nine on the strip row. The SHOT label's outer edge meets the bezel.
		//  - 16 and 20 HP: A B C SEL THRU L R on the strip row, the THRU plate's and R jack's outer edges at the
		//    bezel; SHOT and REC sit on the row above.
		//  - 12 HP: only A B C SEL THRU fit the strip row; SHOT and REC sit on the row above, and L and R on a
		//    third row above that (the picture is small enough there to leave the room).
		const bool beside = hp >= kCaptureBesideMinHp;
		const bool audioOnStrip = hp >= kAudioOnStripMinHp;
		const int slots = beside ? 4 : (audioOnStrip ? 3 : 2);  // pitches from the centre to the outermost jack
		const float pitch = beside ? (bezelHalf - kCaptureLabelDxMm - kShotLabelWidthMm) / static_cast<float>(slots)
			: (bezelHalf - PLATE_W_MM * 0.5f) / static_cast<float>(slots);
		// Labels share one centreline; each letter/light pair is centred under its jack.
		// Nunito-Bold advances at LABEL_MM (hhea line height), measured from Rack's font.
		constexpr float letterWidths[] = {2.16974f, 2.05445f, 2.01602f};
		const float labelY = kStripMm + PLATE_LABEL_MM + kStripLabelDropMm;
		// Slot of A: the run A B C SEL THRU is centred on the row, or shifted left to make room for L R.
		const int firstSlot = beside ? -3 : (audioOnStrip ? -3 : -2);
		for (int i = 0; i < 3; ++i) {
			const float x = cx + (firstSlot + i) * pitch;
			const float pairWidth = letterWidths[i] + 1.f + 2.f;
			centreAt(busInputs[i], Vec(x, kStripMm));
			anchorTextAt(inputLabels[i], Vec(x - pairWidth * 0.5f, labelY), false);
			centreAt(inputLights[i], Vec(x + pairWidth * 0.5f - 1.f, labelY));
		}
		const float selX = cx + (firstSlot + 3) * pitch;
		centreAt(selButton, Vec(selX, kStripMm));
		centreAt(selLabel, Vec(selX, labelY));
		const float thruX = cx + (firstSlot + 4) * pitch;
		thruPlate->box.pos = mm2px(Vec(thruX - PLATE_W_MM * 0.5f, kStripMm + PLATE_TOP_MM));
		centreAt(thruOut, Vec(thruX, kStripMm));

		// SHOT left, REC right. Wide panels put them on the strip row, four pitches out from the centre; the
		// narrower panels have no room there, so the pair sits on its own row above the strip.
		const float captureY = beside ? kStripMm : kCaptureAboveMm;
		const float captureDx = beside ? static_cast<float>(slots) * pitch : kCaptureAboveDxMm;
		const Vec shotCentre(cx - captureDx, captureY);
		const Vec recCentre(cx + captureDx, captureY);
		centreAt(shotButton, shotCentre);
		centreAt(shotLight, shotCentre);
		centreAt(recButton, recCentre);
		centreAt(recLight, recCentre);
		anchorTextAt(shotLabel, Vec(shotCentre.x - kCaptureLabelDxMm, captureY), true);
		anchorTextAt(recLabel, Vec(recCentre.x + kCaptureLabelDxMm, captureY), false);

		// L and R, the movie's audio. On the strip they follow THRU at the same pitch, with the letter centred
		// under the jack like SEL. At 12 HP they sit on a third row above SHOT and REC, letters on the outer sides.
		if (audioOnStrip) {
			for (int i = 0; i < 2; ++i) {
				const float x = cx + (firstSlot + 5 + i) * pitch;
				centreAt(audioPorts[i], Vec(x, kStripMm));
				centreAt(audioLabels[i], Vec(x, labelY));
			}
		}
		else {
			const float dx = kCaptureAboveDxMm;
			constexpr float jackRadiusMm = 4.1f;
			centreAt(audioPorts[0], Vec(cx - dx, kAudioAboveMm));
			centreAt(audioPorts[1], Vec(cx + dx, kAudioAboveMm));
			anchorTextAt(audioLabels[0], Vec(cx - dx - jackRadiusMm - LABEL_GAP_MM, kAudioAboveMm), true);
			anchorTextAt(audioLabels[1], Vec(cx + dx + jackRadiusMm + LABEL_GAP_MM, kAudioAboveMm), false);
		}
	}

	void step() override {
		ModuleWidget::step();
		shapes_gpu::uiStep();
		if (displayModule) {
			// Runs for every Display every UI frame, drawn or not: button presses, worker results, lights.
			displayModule->uiTick();
			if (screen) {
				screen->serviceStep();
			}
			if (displayModule->panelHp != hp) {
				applyPanelHp(displayModule->panelHp);
			}
		}
	}

	void appendContextMenu(ui::Menu* menu) override {
		menu->addChild(new ui::MenuSeparator);
		if (displayModule) {
			Display* m = displayModule;
			// The folder picker lives here and nowhere else. The SHOT and REC buttons never open a dialog.
			menu->addChild(createMenuLabel("Screenshot and video folder"));
			menu->addChild(createMenuItem("Choose folder...", display_capture::shortenForMenu(m->effectiveFolder()),
				[m]() { m->chooseCaptureFolder(); }));
			menu->addChild(createMenuItem("Show folder", "",
				[m]() { m->showCaptureFolder(); },
				!display_capture::directoryExists(m->effectiveFolder())));
			menu->addChild(createMenuItem("Use default folder", display_capture::shortenForMenu(display_capture::defaultCaptureFolder()),
				[m]() { m->useDefaultFolder(); },
				m->captureFolder.empty()));
			if (!display_recorder::platformSupportsRecording()) {
				menu->addChild(createMenuLabel("Video recording needs macOS"));
			}
			menu->addChild(new ui::MenuSeparator);
		}
		if (displayModule) {
			Display* m = displayModule;
			menu->addChild(createSubmenuItem("Input", std::string(1, 'A' + m->selectedInput.load(std::memory_order_relaxed)), [m](ui::Menu* sub) {
				for (int i = 0; i < 3; ++i) {
					sub->addChild(createCheckMenuItem(std::string(1, 'A' + i), "",
						[m, i]() { return m->selectedInput.load(std::memory_order_relaxed) == i; },
						[m, i]() { m->selectedInput.store(i, std::memory_order_relaxed); }));
				}
			}));
		}
		// A plugin-wide setting, saved with Rack's settings (plugin.cpp), not with the patch. On: the picture, its
		// trails, Video Probe's CV and SHOT and REC keep running when no Display is drawn (scrolled away).
		menu->addChild(createCheckMenuItem("Keep video running when hidden", "",
			[]() { return renderService().hiddenRendering(); },
			[]() { renderService().setHiddenRendering(!renderService().hiddenRendering()); }));
		// Also plugin-wide, also saved with Rack's settings. On: the pictures are drawn on a thread of their own at a
		// steady 60 a second, so a slow graph does not stall Rack's interface and a slow interface does not stall the
		// video. Off (the default): they are drawn on Rack's interface thread.
		menu->addChild(createCheckMenuItem("Render video on its own thread", "",
			[]() { return renderService().threadMode(); },
			[]() { renderService().setThreadMode(!renderService().threadMode()); }));
		// Also plugin-wide and saved with Rack's settings. On: the converted modules pass each other float pictures and
		// the picture is rounded to 8 bits only where it leaves the graph, so gains, gradients and loops keep their
		// fine steps. Off (the default): every picture between modules is 8-bit, as before.
		menu->addChild(createCheckMenuItem("Full precision between modules", "",
			[]() { return renderService().fullPrecision(); },
			[]() { renderService().setFullPrecision(!renderService().fullPrecision()); }));
		// Plugin-wide and saved with Rack's settings. On: Shapes pictures are drawn by the graphics card and read back
		// (src/shapes_gpu.cpp). If the card or driver cannot do it, the menu says so and the CPU code draws them.
		menu->addChild(createCheckMenuItem("Draw Shapes on the graphics card", shapes_gpu::status()[0] ? "not available" : "",
			[]() { return shapes_gpu::enabled(); },
			[]() { shapes_gpu::setEnabled(!shapes_gpu::enabled()); }));
		if (displayModule) {
			Display* m = displayModule;
			menu->addChild(createSubmenuItem("Picture size", std::to_string(m->pictureLines) + " lines", [m](ui::Menu* sub) {
				for (int lines : kDisplayLinesChoices) {
					int cw = 0;
					int ch = 0;
					displayChoiceSize(lines, cw, ch);
					// Changing the size while a recording runs would mix sizes in one movie, so it waits for the stop.
					sub->addChild(createCheckMenuItem(std::to_string(lines) + " lines", std::to_string(cw) + "×" + std::to_string(ch),
						[m, lines]() { return m->pictureLines == lines; },
						[m, lines]() { m->pictureLines = lines; displayPreferredLines.store(lines); },
						m->recordingOn));
				}
			}));
		}
		menu->addChild(createSubmenuItem("Panel width", std::to_string(hp) + " HP", [this](ui::Menu* sub) {
			for (int choice : kHpChoices) {
				sub->addChild(createCheckMenuItem(std::to_string(choice) + " HP", "",
					[this, choice]() { return hp == choice; },
					[this, choice]() {
						const bool grows = choice > hp;
						applyPanelHp(choice);
						if (grows && APP && APP->scene && APP->scene->rack) {
							APP->scene->rack->setModulePosNearest(this, box.pos);
						}
					}));
			}
		}));
	}
};

Model* modelDisplay = createModel<Display, DisplayWidget>("Display");
