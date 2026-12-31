// Headless Display checks against Rack's real Module/JSON code. No GUI or running Rack.
// A new Display is 720 lines; its choice survives a save and load; a patch saved before the choice existed
// (no key) uses the last menu choice; the pixel sizes follow the 4:3 rule.
#include "../src/Display.cpp"
#include <cstdio>
#include <unistd.h>
#include <filesystem>

Plugin* pluginInstance = nullptr;

int main() {
	int fails = 0, checks = 0;
	auto check = [&](bool v, const char* msg) { ++checks; if (!v) { ++fails; std::fprintf(stderr, "FAIL: %s\n", msg); } };

	rack::Context context;
	context.engine = new rack::engine::Engine;
	context.event = new rack::widget::EventState;
	rack::contextSet(&context);

	Plugin plugin;
	plugin.slug = "VideoResearchUnit";
	modelDisplay->plugin = &plugin;
	modelDisplay->slug = "Display";

	// A release from the opening double-click must leave the overlay up. A fresh click or a wake closes it.
	{
		Widget scene;
		auto* overlay = new FullscreenPicture;
		scene.addChild(overlay);
		Widget::ButtonEvent click{};
		click.button = GLFW_MOUSE_BUTTON_LEFT;
		click.action = GLFW_RELEASE;
		overlay->onButton(click);
		overlay->step();
		check(!overlay->requestedDelete, "opening release and regular frames keep the fullscreen picture");
		click.action = GLFW_PRESS;
		overlay->lastRecBadgeRect = Rect(Vec(0.f, 0.f), Vec(20.f, 20.f));
		overlay->queryHud = [] {
			FullscreenPicture::HudState hud;
			hud.badge = Display::RecBadge::Failed;
			return hud;
		};
		bool toggled = false;
		overlay->onToggleRec = [&] { toggled = true; };
		overlay->onButton(click);
		check(overlay->requestedDelete && !toggled, "a failed REC badge cannot start a take");
		auto* sleeping = new FullscreenPicture;
		scene.addChild(sleeping);
		sleeping->lastStep -= std::chrono::seconds(11);
		sleeping->step();
		check(sleeping->requestedDelete, "first frame after suspension exits fullscreen");
	}

	// A Display added now is 720 lines.
	Display fresh;
	check(fresh.pictureLines == 720, "a new Display is 720 lines");

	displayPreferredLines.store(540);
	Display inherited;
	check(inherited.pictureLines == 540, "a new Display inherits the last menu choice");
	// Each choice survives a save and load.
	for (int lines : {1080, 720, 540}) {
		Display a;
		a.pictureLines = lines;
		json_t* saved = a.dataToJson();
		json_t* key = json_object_get(saved, "pictureLines");
		check(json_is_integer(key) && json_integer_value(key) == lines, "the choice is written to the patch");
		Display b;
		b.pictureLines = lines == 540 ? 1080 : 540;
		b.dataFromJson(saved);
		check(b.pictureLines == lines, "the choice loads back");
		json_decref(saved);
	}

	// Opening explicit patch sizes above did not change the remembered choice.
	{
		json_t* old = json_object();
		json_object_set_new(old, "panelHp", json_integer(24));
		json_object_set_new(old, "selectedInput", json_integer(1));
		Display d;
		check(d.pictureLines == 540, "patch loads leave the remembered choice alone");
		d.dataFromJson(old);
		check(d.pictureLines == 540, "a patch without the key loads as the remembered size");
		json_decref(old);
	}

	// A hand-edited or damaged value is not trusted: it becomes 1080 too.
	for (json_int_t bad : {json_int_t(0), json_int_t(-5), json_int_t(1000), json_int_t(4320)}) {
		json_t* j = json_object();
		json_object_set_new(j, "pictureLines", json_integer(bad));
		Display d;
		d.dataFromJson(j);
		check(d.pictureLines == 540, "an unlisted value loads as the remembered size");
		json_decref(j);
	}
	{
		json_t* j = json_object();
		json_object_set_new(j, "pictureLines", json_string("720"));
		Display d;
		d.dataFromJson(j);
		check(d.pictureLines == 540, "a value of the wrong kind loads as the remembered size");
		json_decref(j);
	}

	// The sizes the menu shows and the picture uses (4:3).
	int w = 0, h = 0;
	displayChoiceSize(1080, w, h);
	check(w == 1440 && h == 1080, "the remembered size is 1440x1080");
	displayChoiceSize(720, w, h);
	check(w == 960 && h == 720, "720 lines is 960x720");
	displayChoiceSize(540, w, h);
	check(w == 720 && h == 540, "540 lines is 720x540");

	// A big screen is capped by the choice; a small one is not enlarged; the floor is 480.
	displayPictureSize(1700.f, 720, w, h);
	check(w == 960 && h == 720, "a tall screen is capped at 720 lines");
	displayPictureSize(600.f, 720, w, h);
	check(h == 600 && w == 800, "a screen under the cap keeps its own height");
	displayPictureSize(200.f, 540, w, h);
	check(h == 480 && w == 640, "the floor is 480 lines");
	displayPictureSize(1700.f, 1080, w, h);
	check(w == 1440 && h == 1080, "at 1080 the cap is the old one");

	{
		Display display;
		Module::ProcessArgs args{48000.f, 1.f / 48000.f, 0};
		VideoBusOwner bus;
		videoBusPublishExternalFrame(bus.id(), 1);
		auto& thru = display.outputs[Display::THRU_OUTPUT];
		thru.channels = 1;
		auto& a = display.inputs[Display::BUS_A_INPUT];
		auto& b = display.inputs[Display::BUS_B_INPUT];
		display.process(args);
		check(display.snapshotBusId() == 1 && thru.getVoltage() == 0.f, "open A previews bus 1 with zero volts on THRU");

		a.channels = 4;
		a.setVoltage(static_cast<float>(bus.id()), 0);
		a.setVoltage(9.f, 1);
		a.setVoltage(10.f, 2);
		a.setVoltage(11.f, 3);
		display.process(args);
		check(thru.getChannels() == 4 && thru.getVoltage(1) == 9.f && thru.getVoltage(2) == 10.f &&
			thru.getVoltage(3) == 11.f, "THRU preserves every channel");
		display.selectedInput.store(1);
		b.channels = 2;
		b.setVoltage(static_cast<float>(bus.id()), 0);
		b.setVoltage(7.f, 1);
		display.processBypass(args);
		check(thru.getChannels() == 2 && thru.getVoltage(1) == 7.f && thru.getVoltage(3) == 0.f,
			"bypassed THRU tracks selection and clears channels absent from it");
		b.channels = 0;
		display.processBypass(args);
		check(thru.getChannels() == 1 && thru.getVoltage() == 0.f && display.snapshotBusId() == 0,
			"open B has no video or THRU voltage in bypass");
		display.requestShot();
		check(display.pendingShots == 0 && display.shotStatusText.find("NO VIDEO") != std::string::npos,
			"SHOT fails immediately without a selected video signal");
		display.requestToggleRecording();
		check(!display.recordingOn && display.recFailureText.find("NO VIDEO") != std::string::npos,
			"REC fails immediately without a selected video signal");

		char folder[] = "/tmp/vru-display-test.XXXXXX";
		if (mkdtemp(folder)) {
			display.captureFolder = folder;
			display.selectedInput.store(0);
			for (int i = 0; i < 2; ++i) {
				display.params[Display::SHOT_PARAM].setValue(1.f);
				display.process(args);
				display.params[Display::SHOT_PARAM].setValue(0.f);
				display.process(args);
			}
			display.uiTick();
			const unsigned char picture[16] = {};
			display.onFrame(picture, 2, 2);
			check(display.shotStatusText == "Saving screenshot", "queued writes do not advertise success");
			display.shotWriter.waitIdle();
			display.uiTick();
			int files = 0;
			for (const auto& entry : std::filesystem::directory_iterator(folder)) {
				if (entry.path().extension() == ".png") ++files;
			}
			check(files == 2, "two presses before a UI tick save two PNGs");
			check(display.shotStatusText == "Screenshot saved" && display.shotFailAt == -1e9,
				"actual success clears a previous screenshot failure");
			std::filesystem::remove_all(folder);
		}
		else {
			check(false, "create temporary screenshot folder");
		}
	}

	std::printf("display_picture_size_test: %d checks, %d failures\n", checks, fails);
	return fails ? 1 : 0;
}
