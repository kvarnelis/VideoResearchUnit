RACK_DIR ?= ./Rack-SDK

# Rack-SDK/plugin.mk reads SLUG and VERSION from plugin.json.

# Platform choice comes from the compiler's target (the Rack SDK's arch.mk: ARCH_MAC, ARCH_LIN or
# ARCH_WIN), not from the host's uname, so a cross build from a Mac (for example mingw for Windows)
# gets the right sources. On a Mac the result is the same as before.
include $(RACK_DIR)/arch.mk

ifdef ARCH_WIN
# The plain OpenGL 1.1 calls in src/gl_video_texture.cpp resolve from opengl32 on Windows.
LDFLAGS += -lopengl32
# Keep the mingw runtime inside the plugin, so it loads on a machine without the mingw DLLs.
LDFLAGS += -static-libgcc -Wl,-Bstatic -lwinpthread -Wl,-Bdynamic
endif

FLAGS += -std=c++17
FLAGS += -Iinclude
SOURCES += $(wildcard src/*.cpp)

# Syphon is linked by default on Apple silicon Macs. Other hosts build without it.
# Set RASTERLAB_SYPHON=0 to build the null bridge.
ifdef ARCH_MAC
ifeq ($(shell uname -m),arm64)
RASTERLAB_SYPHON ?= 1
else
RASTERLAB_SYPHON ?= 0
endif
else
RASTERLAB_SYPHON ?= 0
endif

SYPHON_FRAMEWORK = Frameworks/RLSyphon.framework

ifeq ($(RASTERLAB_SYPHON),1)
FLAGS += -DRASTERLAB_WITH_SYPHON=1 -DVRU_CAMERA_NATIVE=1
FLAGS += -F$(CURDIR)/Frameworks
SOURCES += src/syphon_bridge_mac.mm src/camera_client_mac.mm
LDFLAGS += -mmacosx-version-min=12.0
LDFLAGS += -framework Cocoa -framework OpenGL
LDFLAGS += -F$(CURDIR)/Frameworks -framework RLSyphon
# plugin.dylib finds the framework next to itself, wherever the plugin folder is installed.
LDFLAGS += -Wl,-install_name,@rpath/plugin.dylib
LDFLAGS += -Wl,-rpath,@loader_path/Frameworks
# plugin.mk's dist step copies with rsync -r, which drops framework symlinks, so ship the
# versioned binary and its Info.plist. The loader path above resolves to exactly these files.
DISTRIBUTABLES += $(SYPHON_FRAMEWORK)/Versions/A/RLSyphon
DISTRIBUTABLES += $(SYPHON_FRAMEWORK)/Versions/A/Resources/Info.plist
DISTRIBUTABLES += $(SYPHON_FRAMEWORK)/Versions/A/_CodeSignature/CodeResources
# Headers and module map are sealed in the bundle, so they ship too, to keep the bundle valid.
DISTRIBUTABLES += $(wildcard $(SYPHON_FRAMEWORK)/Versions/A/Headers/*.h) $(SYPHON_FRAMEWORK)/Versions/A/Modules/module.modulemap
DISTRIBUTABLES += Frameworks/RLSyphon-LICENSE.txt
DISTRIBUTABLES += helpers/VRU\ Camera.app
endif

# Video Player decoder: AVFoundation on macOS (src/video_player_decoder_mac.mm). Other hosts use
# src/video_player_decoder_stub.cpp, which the wildcard above already picked up. The stub is empty
# on macOS, so it is dropped from the build there. The decoder needs macOS 12 for its asynchronous
# track loader, which the Syphon block above already sets for the default Apple silicon build.
ifdef ARCH_MAC
SOURCES := $(filter-out src/video_player_decoder_stub.cpp,$(SOURCES))
SOURCES += src/video_player_decoder_mac.mm
LDFLAGS += -framework Cocoa -framework AVFoundation -framework CoreMedia -framework CoreVideo -framework Foundation
endif

# Display recorder (the REC button): the same split. AVFoundation writes the movie on macOS
# (src/display_recorder_mac.mm, which links the frameworks added above). Other hosts use
# src/display_recorder_stub.cpp, which the wildcard above already picked up and which is empty on macOS.
ifdef ARCH_MAC
SOURCES := $(filter-out src/display_recorder_stub.cpp,$(SOURCES))
SOURCES += src/display_recorder_mac.mm src/display_wake_mac.mm
endif

DISTRIBUTABLES += $(wildcard res/*)
DISTRIBUTABLES += docs/VIDEO-BUS.md docs/vru_bus_v2_example.hpp include/vru_bus.h include/vru_bus_client.hpp include/LICENSE-MIT
DISTRIBUTABLES += presets/VideoOsc presets/DeflectionYoke presets/ScanProcessor presets/LineField presets/OneVoltCvOut presets/ScopeTrace presets/ColorLab presets/Keyer presets/BusMixer presets/WaveShaper presets/FreezeFrame presets/DualLfoChaos presets/Rotator presets/Shapes presets/VideoMixer presets/Focus presets/VectorOsc presets/VideoProbe presets/FrameDelay presets/Octoscillator

DISTRIBUTABLES += presets/CoordinateProcessor presets/VideoArithmetic presets/Ramps
DISTRIBUTABLES += presets/ColorComponents presets/MatrixMixer presets/ChromaKeyer presets/BandSeparator
DISTRIBUTABLES += presets/VideoFilter presets/TextureGenerator presets/VideoRouter
DISTRIBUTABLES += presets/VideoLogic presets/WaveformSampler

include $(RACK_DIR)/plugin.mk

ifeq ($(RASTERLAB_SYPHON),1)
CAMERA_APP = helpers/VRU Camera.app
CAMERA_BUILD = helpers/VRU\ Camera.app/Contents/MacOS/VRU\ Camera
CAMERA_NATIVE_FLAGS = -std=c++17 -O2 -mmacosx-version-min=12.0 -Wno-deprecated-declarations -Isrc
CAMERA_FRAMEWORKS = -framework Cocoa -framework OpenGL -F$(CURDIR)/Frameworks -framework RLSyphon

build/src/camera_client_mac.mm.o: CXXFLAGS += -mmacosx-version-min=12.0

$(CAMERA_BUILD): helpers/CameraMain.mm helpers/Camera-Info.plist src/camera_mode.hpp src/camera_wire_mac.hpp src/camera_client.hpp src/gl_video_texture.cpp src/gl_video_texture.hpp plugin.json $(SYPHON_FRAMEWORK)/Versions/A/RLSyphon
	mkdir -p "$(CAMERA_APP)/Contents/MacOS"
	sed 's/@VERSION@/$(VERSION)/g' helpers/Camera-Info.plist > "$(CAMERA_APP)/Contents/Info.plist"
	$(CXX) $(CAMERA_NATIVE_FLAGS) -fobjc-arc helpers/CameraMain.mm src/gl_video_texture.cpp $(CAMERA_FRAMEWORKS) -framework AVFoundation -framework CoreMedia -framework CoreVideo -framework VideoToolbox -Wl,-rpath,@executable_path/../../../../Frameworks -o "$(CAMERA_APP)/Contents/MacOS/VRU Camera"
	codesign --force --sign - "$(CAMERA_APP)"
	codesign --verify --strict "$(CAMERA_APP)"

all: $(CAMERA_BUILD)
.PHONY: clean-camera
clean-camera:
	rm -rf "$(CAMERA_APP)"
clean: clean-camera
endif

ifdef ARCH_MAC
.PHONY: check-camera-boundary
check-camera-boundary: $(TARGET)
	python3 scripts/check-camera-boundary.py --self-test $(TARGET) $(if $(filter 1,$(RASTERLAB_SYPHON)),$(SYPHON_FRAMEWORK)/Versions/A/RLSyphon)
all: check-camera-boundary
endif

ifdef ARCH_MAC
# AppleDouble sidecars in the tar archive break the framework signature when
# Rack extracts them as ordinary files alongside the sealed headers.
dist: export COPYFILE_DISABLE = 1
endif

# Offline checks for the video bus, renderer, Freeze Frame, Bus Mixer and slot allocators.
# Needs no Rack SDK. Proof PNGs go to build/bus_test_proofs (or pass a directory: make test TEST_PROOF_DIR=...).
CAPTURE_STORE_SOURCES = src/waveform_store.cpp src/signal_stateful.cpp
TEST_SOURCES = tests/bus_test.cpp src/video_bus.cpp src/video_graph_renderer.cpp src/signal_nodes.cpp src/signal_fields.cpp $(CAPTURE_STORE_SOURCES) src/video_engine.cpp src/freeze_frame_store.cpp src/frame_ring.cpp src/video_external_frame.cpp src/signal_ring.cpp src/crt_beam.cpp src/render_service.cpp
TEST_PROOF_DIR ?= build/bus_test_proofs

build/bus_test: $(TEST_SOURCES) $(wildcard src/*.hpp)
	mkdir -p build
	$(CXX) -std=c++17 -O2 -Wall -Wextra -Wno-unused-parameter -Isrc $(TEST_SOURCES) -pthread -o $@

# Public C interface (include/vru_bus.h). The in-process test compiles src/vru_bus_api.cpp with the
# renderer. The cross-dylib test builds a stand-alone VRU test library from the same sources, with
# hidden visibility except the one exported symbol, and loads it with dlopen from a program that
# includes only vru_bus.h. When a built plugin.dylib exists, the same program also loads it (with the SDK libRack.dylib on the library path), which is the check against the shipped binary.
API_CORE_SOURCES = src/vru_bus_api.cpp src/video_bus.cpp src/video_graph_renderer.cpp src/signal_nodes.cpp src/signal_fields.cpp $(CAPTURE_STORE_SOURCES) src/video_engine.cpp src/freeze_frame_store.cpp src/frame_ring.cpp src/video_external_frame.cpp src/signal_ring.cpp src/crt_beam.cpp src/render_service.cpp
ifeq ($(shell uname -s),Darwin)
API_TEST_DYLIB = build/libvru_bus_testplugin.dylib
else
API_TEST_DYLIB = build/libvru_bus_testplugin.so
endif

build/vru_bus_api_test: tests/vru_bus_api_test.cpp $(API_CORE_SOURCES) include/vru_bus.h $(wildcard src/*.hpp)
	mkdir -p build
	$(CXX) -std=c++17 -O2 -Wall -Wextra -Wno-unused-parameter -Isrc -Iinclude tests/vru_bus_api_test.cpp $(API_CORE_SOURCES) -pthread -o $@

$(API_TEST_DYLIB): $(API_CORE_SOURCES) include/vru_bus.h $(wildcard src/*.hpp)
	mkdir -p build
	$(CXX) -std=c++17 -O2 -fPIC -fvisibility=hidden -shared -Isrc -Iinclude $(API_CORE_SOURCES) -pthread -o $@

# Pins what readFrame returns (hashes of the pixels). The render service is part of the API sources.
build/vru_bus_api_golden_test: tests/vru_bus_api_golden_test.cpp tests/vru_bus_api_rig.hpp $(API_CORE_SOURCES) include/vru_bus.h $(wildcard src/*.hpp)
	mkdir -p build
	$(CXX) -std=c++17 -O2 -Wall -Wextra -Wno-unused-parameter -Isrc -Iinclude -Itests tests/vru_bus_api_golden_test.cpp $(API_CORE_SOURCES) -pthread -o $@

# The API through the render service: the tick rule, odd sizes, and one thread on the API while another drives
# the service. `make tsan` builds and runs it under ThreadSanitizer (this test only).
build/vru_bus_api_service_test: tests/vru_bus_api_service_test.cpp tests/vru_bus_api_rig.hpp $(API_CORE_SOURCES) include/vru_bus.h $(wildcard src/*.hpp)
	mkdir -p build
	$(CXX) -std=c++17 -O2 -Wall -Wextra -Wno-unused-parameter -Isrc -Iinclude -Itests tests/vru_bus_api_service_test.cpp $(API_CORE_SOURCES) -pthread -o $@

build/vru_bus_api_service_test_tsan: tests/vru_bus_api_service_test.cpp tests/vru_bus_api_rig.hpp $(API_CORE_SOURCES) include/vru_bus.h $(wildcard src/*.hpp)
	mkdir -p build
	$(CXX) -std=c++17 -O1 -g -fsanitize=thread -Wall -Wextra -Wno-unused-parameter -Isrc -Iinclude -Itests tests/vru_bus_api_service_test.cpp $(API_CORE_SOURCES) -pthread -o $@

# The buffer pool under load (the ownership rule in src/render_service.hpp). Plain build for `make test`, ThreadSanitizer for `make tsan`.
build/render_pool_stress_test: tests/render_pool_stress_test.cpp $(API_CORE_SOURCES) include/vru_bus.h $(wildcard src/*.hpp)
	mkdir -p build
	$(CXX) -std=c++17 -O2 -Wall -Wextra -Wno-unused-parameter -Isrc -Iinclude tests/render_pool_stress_test.cpp $(API_CORE_SOURCES) -pthread -o $@

build/render_pool_stress_test_tsan: tests/render_pool_stress_test.cpp $(API_CORE_SOURCES) include/vru_bus.h $(wildcard src/*.hpp)
	mkdir -p build
	$(CXX) -std=c++17 -O1 -g -fsanitize=thread -Wall -Wextra -Wno-unused-parameter -Isrc -Iinclude tests/render_pool_stress_test.cpp $(API_CORE_SOURCES) -pthread -o $@

RECORDER_HANDOFF_SOURCES = tests/display_recording_handoff_test.cpp src/display_recorder.cpp
RECORDER_HANDOFF_HEADERS = src/display_recorder.hpp src/audio_ring.hpp

build/display_recording_handoff_test: $(RECORDER_HANDOFF_SOURCES) $(RECORDER_HANDOFF_HEADERS)
	mkdir -p build
	$(CXX) -std=c++17 -O2 -Isrc $(RECORDER_HANDOFF_SOURCES) -pthread -o $@

build/display_recording_handoff_test_tsan: $(RECORDER_HANDOFF_SOURCES) $(RECORDER_HANDOFF_HEADERS)
	mkdir -p build
	$(CXX) -std=c++17 -O1 -g -fsanitize=thread -Isrc $(RECORDER_HANDOFF_SOURCES) -pthread -o $@

tsan: build/signal_test_tsan build/display_recording_handoff_test_tsan build/vru_bus_api_service_test_tsan build/render_pool_stress_test_tsan build/video_clock_test_tsan build/raster_scan_test_tsan build/frame_delay_test_tsan
	./build/display_recording_handoff_test_tsan
	./build/vru_bus_api_service_test_tsan
	./build/render_pool_stress_test_tsan
	./build/video_clock_test_tsan thread
	./build/raster_scan_test_tsan thread
	./build/frame_delay_test_tsan thread
	./build/signal_test_tsan taps
	$(TEST_SIGNAL_MODULE_TSAN_RUN)
	$(TEST_MIXER_TSAN_RUN)
	$(TEST_BEAM_TSAN_RUN)
	$(TEST_CAMERA_TSAN_RUN)

SIGNAL_TEST_SOURCES = tests/signal_test.cpp src/vru_bus_api.cpp $(filter-out tests/bus_test.cpp,$(TEST_SOURCES))
build/signal_test: $(SIGNAL_TEST_SOURCES) include/vru_bus.h $(wildcard src/*.hpp)
	mkdir -p build
	$(CXX) -std=c++17 -O3 -funsafe-math-optimizations -Isrc -Iinclude $(SIGNAL_TEST_SOURCES) -pthread -o $@

build/signal_test_tsan: $(SIGNAL_TEST_SOURCES) include/vru_bus.h $(wildcard src/*.hpp)
	mkdir -p build
	$(CXX) -std=c++17 -O1 -g -fsanitize=thread -Isrc -Iinclude $(SIGNAL_TEST_SOURCES) -pthread -o $@

test: build/signal_test
# Version 2 of the interface: layout, float read, tick, native size, bad arguments, both service modes.
build/vru_bus_api_precision_test: tests/vru_bus_api_precision_test.cpp $(API_CORE_SOURCES) include/vru_bus.h $(wildcard src/*.hpp)
	mkdir -p build
	$(CXX) -std=c++17 -O2 -Wall -Wextra -Wno-unused-parameter -Isrc -Iinclude tests/vru_bus_api_precision_test.cpp $(API_CORE_SOURCES) -pthread -o $@

build/vru_bus_api_v2_test: tests/vru_bus_api_v2_test.cpp $(API_CORE_SOURCES) include/vru_bus.h $(wildcard src/*.hpp)
	mkdir -p build
	$(CXX) -std=c++17 -O2 -Wall -Wextra -Wno-unused-parameter -Isrc -Iinclude tests/vru_bus_api_v2_test.cpp $(API_CORE_SOURCES) -pthread -o $@

# A version 1 client built against the frozen copy of the version 1 header (tests/data/vru_bus_v1.h, from git at
# eff1729). The test is compiled with -Itests/data and no -Iinclude; the plugin sources get the current header.
build/vru_bus_v1_header_test: tests/vru_bus_v1_header_test.cpp tests/data/vru_bus_v1.h $(API_CORE_SOURCES) include/vru_bus.h $(wildcard src/*.hpp)
	mkdir -p build
	$(CXX) -std=c++17 -O2 -Wall -Wextra -Itests/data -c tests/vru_bus_v1_header_test.cpp -o build/vru_bus_v1_header_test.o
	$(CXX) -std=c++17 -O2 -Wall -Wextra -Wno-unused-parameter -Isrc -Iinclude $(API_CORE_SOURCES) build/vru_bus_v1_header_test.o -pthread -o $@

build/vru_bus_dylib_test: tests/vru_bus_dylib_test.cpp include/vru_bus.h
	mkdir -p build
	$(CXX) -std=c++17 -O2 -Wall -Wextra -Iinclude tests/vru_bus_dylib_test.cpp -ldl -o $@

# Offline checks for Shapes (VRU-21): the distance picture, every control and mode, the culling
# against a brute-force reference, the presets, and the chain into the Keyer, Wave Shaper and
# Colorizer. Needs no Rack SDK. Proof PNGs go to the same directory as the bus test.
SHAPES_TEST_SOURCES = tests/shapes_test.cpp src/video_bus.cpp src/video_graph_renderer.cpp src/signal_nodes.cpp src/signal_fields.cpp $(CAPTURE_STORE_SOURCES) src/video_engine.cpp src/freeze_frame_store.cpp src/frame_ring.cpp src/video_external_frame.cpp src/signal_ring.cpp src/crt_beam.cpp

build/shapes_test: $(SHAPES_TEST_SOURCES) $(wildcard src/*.hpp)
	mkdir -p build
	$(CXX) -std=c++17 -O2 -Wall -Wextra -Wno-unused-parameter -Isrc $(SHAPES_TEST_SOURCES) -pthread -o $@

# Trial: Shapes drawn on the graphics card (GLSL 1.20, as in Rack's OpenGL 2 context) timed against the CPU renderer.
# macOS only, because it makes its own offscreen context with CGL. Not part of `make test`.
SHAPES_GPU_BENCH_SOURCES = tests/shapes_gpu_bench.cpp src/video_bus.cpp src/video_graph_renderer.cpp src/signal_nodes.cpp src/signal_fields.cpp $(CAPTURE_STORE_SOURCES) src/video_engine.cpp src/freeze_frame_store.cpp src/frame_ring.cpp src/video_external_frame.cpp src/signal_ring.cpp src/crt_beam.cpp

build/shapes_gpu_bench: $(SHAPES_GPU_BENCH_SOURCES) $(wildcard src/*.hpp)
	mkdir -p build
	$(CXX) -std=c++17 -O2 -Wall -Wextra -Wno-unused-parameter -Isrc $(SHAPES_GPU_BENCH_SOURCES) -pthread -framework OpenGL -o $@

# Offline checks for the video clock (VRU-28 Scan Sync's time base): the round trip, a tone locked to the field rate
# standing still for 600 fields at three sample rates, the same picture at every rate, and the field rule. No Rack SDK.
VIDEO_CLOCK_TEST_SOURCES = tests/video_clock_test.cpp src/video_bus.cpp src/video_graph_renderer.cpp src/signal_nodes.cpp src/signal_fields.cpp $(CAPTURE_STORE_SOURCES) src/video_engine.cpp src/freeze_frame_store.cpp src/frame_ring.cpp src/video_external_frame.cpp src/signal_ring.cpp src/crt_beam.cpp

build/video_clock_test: $(VIDEO_CLOCK_TEST_SOURCES) $(wildcard src/*.hpp)
	mkdir -p build
	$(CXX) -std=c++17 -O2 -Wall -Wextra -Wno-unused-parameter -Isrc $(VIDEO_CLOCK_TEST_SOURCES) -pthread -o $@

# The signal ring's frame-stamped writer and field reader (src/signal_ring.cpp) under ThreadSanitizer.
build/video_clock_test_tsan: $(VIDEO_CLOCK_TEST_SOURCES) $(wildcard src/*.hpp)
	mkdir -p build
	$(CXX) -std=c++17 -O1 -g -fsanitize=thread -Wall -Wextra -Wno-unused-parameter -Isrc $(VIDEO_CLOCK_TEST_SOURCES) -pthread -o $@

# Offline checks for the raster rule (Video Probe's SCAN, VRU-29 Raster): fixed points, bars, the round trip at three sample
# rates and three line counts out to field 600, inversion, placed points. No Rack SDK. `make tsan` runs the thread part.
RASTER_SCAN_TEST_SOURCES = tests/raster_scan_test.cpp src/video_bus.cpp src/video_graph_renderer.cpp src/signal_nodes.cpp src/signal_fields.cpp $(CAPTURE_STORE_SOURCES) src/video_engine.cpp src/freeze_frame_store.cpp src/frame_ring.cpp src/video_external_frame.cpp src/signal_ring.cpp src/crt_beam.cpp

build/raster_scan_test: $(RASTER_SCAN_TEST_SOURCES) $(wildcard src/*.hpp)
	mkdir -p build
	$(CXX) -std=c++17 -O2 -Wall -Wextra -Wno-unused-parameter -Isrc $(RASTER_SCAN_TEST_SOURCES) -pthread -o $@

build/raster_scan_test_tsan: $(RASTER_SCAN_TEST_SOURCES) $(wildcard src/*.hpp)
	mkdir -p build
	$(CXX) -std=c++17 -O1 -g -fsanitize=thread -Wall -Wextra -Wno-unused-parameter -Isrc $(RASTER_SCAN_TEST_SOURCES) -pthread -o $@

# Offline checks for Focus (VRU-24): each control against its tooltip, zero cost and zero change at rest, the
# bus node, and the contact sheet. Needs no Rack SDK. Run `build/focus_test <dir> bench` for timings.
FOCUS_TEST_SOURCES = tests/focus_test.cpp src/video_bus.cpp src/video_graph_renderer.cpp src/signal_nodes.cpp src/signal_fields.cpp $(CAPTURE_STORE_SOURCES) src/video_engine.cpp src/freeze_frame_store.cpp src/frame_ring.cpp src/video_external_frame.cpp src/signal_ring.cpp src/crt_beam.cpp

build/focus_test: $(FOCUS_TEST_SOURCES) $(wildcard src/*.hpp)
	mkdir -p build
	$(CXX) -std=c++17 -O2 -Wall -Wextra -Wno-unused-parameter -Isrc $(FOCUS_TEST_SOURCES) -pthread -o $@

# Offline checks for Frame Delay (VRU-27) and for the cycle rules around it: what a loop does with and without
# a delay, the one-store-per-tick rule, depth, reset, and the same picture for every size and reader.
FRAME_DELAY_TEST_SOURCES = tests/frame_delay_test.cpp src/video_bus.cpp src/video_graph_renderer.cpp src/signal_nodes.cpp src/signal_fields.cpp $(CAPTURE_STORE_SOURCES) src/video_engine.cpp src/freeze_frame_store.cpp src/frame_ring.cpp src/video_external_frame.cpp src/signal_ring.cpp src/crt_beam.cpp src/render_service.cpp

build/frame_delay_test: $(FRAME_DELAY_TEST_SOURCES) $(wildcard src/*.hpp)
	mkdir -p build
	$(CXX) -std=c++17 -O2 -Wall -Wextra -Wno-unused-parameter -Isrc $(FRAME_DELAY_TEST_SOURCES) -pthread -o $@

build/frame_delay_test_tsan: $(FRAME_DELAY_TEST_SOURCES) $(wildcard src/*.hpp)
	mkdir -p build
	$(CXX) -std=c++17 -O1 -g -fsanitize=thread -Wall -Wextra -Wno-unused-parameter -Isrc $(FRAME_DELAY_TEST_SOURCES) -pthread -o $@

# Offline checks for picture as modulation (Video Oscillator FM IN, Ramps, Keyer and Color Lab MOD IN): the pictures with
# nothing patched, the maths of each input, loops, shared taps and full precision. Needs no Rack SDK.
PICTURE_MOD_TEST_SOURCES = tests/picture_mod_test.cpp src/video_bus.cpp src/video_graph_renderer.cpp src/signal_nodes.cpp src/signal_fields.cpp $(CAPTURE_STORE_SOURCES) src/video_engine.cpp src/freeze_frame_store.cpp src/frame_ring.cpp src/video_external_frame.cpp src/signal_ring.cpp src/crt_beam.cpp src/render_service.cpp

build/picture_mod_test: $(PICTURE_MOD_TEST_SOURCES) $(wildcard src/*.hpp)
	mkdir -p build
	$(CXX) -std=c++17 -O2 -ffp-contract=off -Wall -Wextra -Wno-unused-parameter -Isrc $(PICTURE_MOD_TEST_SOURCES) -pthread -o $@

# Offline checks for Feedback (VRU-14): the grey trail that sticks, the pictures at every blend, edge and transform
# setting, and (with the fade option) a trail that reaches black. Needs no Rack SDK.
FEEDBACK_FADE_TEST_SOURCES = tests/feedback_fade_test.cpp src/video_bus.cpp src/video_graph_renderer.cpp src/signal_nodes.cpp src/signal_fields.cpp $(CAPTURE_STORE_SOURCES) src/video_engine.cpp src/freeze_frame_store.cpp src/frame_ring.cpp src/video_external_frame.cpp src/signal_ring.cpp src/crt_beam.cpp src/render_service.cpp

build/feedback_fade_test: $(FEEDBACK_FADE_TEST_SOURCES) $(wildcard src/*.hpp)
	mkdir -p build
	$(CXX) -std=c++17 -O2 -Wall -Wextra -Wno-unused-parameter -Isrc $(FEEDBACK_FADE_TEST_SOURCES) -pthread -o $@

# Offline checks for full precision between modules (the Precision section of docs/architecture.md): the frame type,
# (built with -ffp-contract=off, so the pinned setting-on hashes do not depend on fused multiply-adds)
# the 128 levels, the decaying loop, the 4x stretch, each node against the 8-bit path, chains, and pinned pictures.
PRECISION_TEST_SOURCES = tests/precision_test.cpp src/video_bus.cpp src/video_graph_renderer.cpp src/signal_nodes.cpp src/signal_fields.cpp $(CAPTURE_STORE_SOURCES) src/video_engine.cpp src/freeze_frame_store.cpp src/frame_ring.cpp src/video_external_frame.cpp src/signal_ring.cpp src/crt_beam.cpp src/render_service.cpp

build/precision_test: $(PRECISION_TEST_SOURCES) $(wildcard src/*.hpp)
	mkdir -p build
	$(CXX) -std=c++17 -O2 -ffp-contract=off -Wall -Wextra -Wno-unused-parameter -Isrc $(PRECISION_TEST_SOURCES) -pthread -o $@

# Bus Mixer and Wave Shaper look large byte pictures up in a table. This checks the table against the pixel loop for
# every pair of input bytes (every byte value), every blend mode and a set of mixes and settings.
POINTWISE_TABLE_TEST_SOURCES = tests/pointwise_table_test.cpp src/video_bus.cpp src/video_graph_renderer.cpp src/signal_nodes.cpp src/signal_fields.cpp $(CAPTURE_STORE_SOURCES) src/video_engine.cpp src/freeze_frame_store.cpp src/frame_ring.cpp src/video_external_frame.cpp src/signal_ring.cpp src/crt_beam.cpp src/render_service.cpp

build/pointwise_table_test: $(POINTWISE_TABLE_TEST_SOURCES) $(wildcard src/*.hpp)
	mkdir -p build
	$(CXX) -std=c++17 -O2 -Wall -Wextra -Wno-unused-parameter -Isrc $(POINTWISE_TABLE_TEST_SOURCES) -pthread -o $@

# A consumer that says mayDerive (Video Probe) gets a larger picture of the same bus averaged down instead of a second
# render, in thread mode (src/render_service.hpp, touch(); src/frame_downsample.hpp).
RENDER_DERIVE_TEST_SOURCES = tests/render_derive_test.cpp src/video_bus.cpp src/video_graph_renderer.cpp src/signal_nodes.cpp src/signal_fields.cpp $(CAPTURE_STORE_SOURCES) src/video_engine.cpp src/freeze_frame_store.cpp src/frame_ring.cpp src/video_external_frame.cpp src/signal_ring.cpp src/crt_beam.cpp src/render_service.cpp

build/render_derive_test: $(RENDER_DERIVE_TEST_SOURCES) $(wildcard src/*.hpp)
	mkdir -p build
	$(CXX) -std=c++17 -O2 -Wall -Wextra -Wno-unused-parameter -Isrc $(RENDER_DERIVE_TEST_SOURCES) -pthread -o $@

# Timing of a ten node chain with the setting off and on (median ms per picture).
PRECISION_BENCH_SOURCES = tests/precision_bench.cpp src/video_bus.cpp src/video_graph_renderer.cpp src/signal_nodes.cpp src/signal_fields.cpp $(CAPTURE_STORE_SOURCES) src/video_engine.cpp src/freeze_frame_store.cpp src/frame_ring.cpp src/video_external_frame.cpp src/signal_ring.cpp src/crt_beam.cpp

build/precision_bench: $(PRECISION_BENCH_SOURCES) $(wildcard src/*.hpp)
	mkdir -p build
	$(CXX) -std=c++17 -O2 -Wall -Wextra -Wno-unused-parameter -Isrc $(PRECISION_BENCH_SOURCES) -pthread -o $@

precision-bench: build/precision_bench
	./build/precision_bench

# Offline checks for the Video Player core: source sorting, yt-dlp lookup and arguments,
# transport state machine, status messages and saved settings. Needs no Rack SDK.
VIDEO_PLAYER_TEST_SOURCES = tests/video_player_test.cpp src/video_player_core.cpp

build/video_player_test: $(VIDEO_PLAYER_TEST_SOURCES) src/video_player_core.hpp
	mkdir -p build
	$(CXX) -std=c++17 -O2 -Wall -Wextra -Wno-unused-parameter -Isrc $(VIDEO_PLAYER_TEST_SOURCES) -o $@

# Offline checks for the Video Player engine: worker thread, playback clock, play/pause/stop, loop
# wrap, end-of-clip count, YouTube download through a fake yt-dlp script, and saved state. A fake
# decoder replaces AVFoundation. Needs no Rack SDK, no yt-dlp, no video file and no network. Takes
# about 20 seconds. Scratch files go to build/video_player_engine_test_tmp.
VIDEO_PLAYER_ENGINE_TEST_SOURCES = tests/video_player_engine_test.cpp src/video_player_core.cpp src/video_player_engine.cpp src/video_external_frame.cpp

build/video_player_engine_test: $(VIDEO_PLAYER_ENGINE_TEST_SOURCES) $(wildcard src/*.hpp)
	mkdir -p build
	$(CXX) -std=c++17 -O2 -Wall -Wextra -Wno-unused-parameter -Isrc $(VIDEO_PLAYER_ENGINE_TEST_SOURCES) -pthread -o $@

# Smoke test for the Display module's SHOT and REC buttons with the real encoders (macOS only). It saves a
# PNG through the screenshot worker and records a .mov through the recorder, then reads both back with
# ImageIO and AVAssetReader and checks size, colours, orientation and length. It needs the Rack SDK only
# for the stb_image_write.h in its dep/include folder. Files go to build/display_capture_smoke_tmp and HOME
# points there, so the real home folder is never touched. Takes about 3 seconds.
DISPLAY_SMOKE = build/display_capture_smoke
DISPLAY_SMOKE_SOURCES = tests/display_capture_smoke.mm src/display_capture.cpp src/display_png.cpp src/display_recorder.cpp src/display_recorder_mac.mm

ifeq ($(shell uname -s),Darwin)
$(DISPLAY_SMOKE): $(DISPLAY_SMOKE_SOURCES) $(wildcard src/*.hpp)
	mkdir -p build
	$(CXX) -std=c++17 -O2 -Wall -Wextra -Wno-unused-parameter -mmacosx-version-min=12.0 -Isrc -I$(RACK_DIR)/dep/include \
		$(DISPLAY_SMOKE_SOURCES) -pthread \
		-framework AVFoundation -framework CoreMedia -framework CoreVideo -framework CoreGraphics -framework ImageIO -framework Foundation \
		-o $@
# The Display module's "Picture size" choice (its JSON, defaults and sizes), against Rack's real Module code.
DISPLAY_SIZE_TEST = build/display_picture_size_test
DISPLAY_SIZE_TEST_SOURCES = src/video_bus.cpp src/video_graph_renderer.cpp src/signal_nodes.cpp src/signal_fields.cpp $(CAPTURE_STORE_SOURCES) src/video_engine.cpp src/freeze_frame_store.cpp src/frame_ring.cpp src/video_external_frame.cpp src/signal_ring.cpp src/crt_beam.cpp src/render_service.cpp src/display_capture.cpp src/display_png.cpp src/display_recorder.cpp src/display_recorder_mac.mm src/display_wake_mac.mm src/shapes_gpu.cpp
$(DISPLAY_SIZE_TEST): tests/display_picture_size_test.cpp src/Display.cpp $(DISPLAY_SIZE_TEST_SOURCES) $(wildcard src/*.hpp)
	mkdir -p build
	$(CXX) -std=c++17 -O2 -mmacosx-version-min=12.0 -I$(RACK_DIR)/include -I$(RACK_DIR)/dep/include -Isrc tests/display_picture_size_test.cpp $(DISPLAY_SIZE_TEST_SOURCES) \
		-framework Cocoa -framework AVFoundation -framework CoreMedia -framework CoreVideo -framework CoreGraphics -framework ImageIO -framework Foundation \
		-framework OpenGL -L$(RACK_DIR) -lRack -o $@
TEST_DISPLAY_DEP = $(DISPLAY_SMOKE) $(DISPLAY_SIZE_TEST)
TEST_DISPLAY_RUN = ./$(DISPLAY_SMOKE) && DYLD_LIBRARY_PATH="$(abspath $(RACK_DIR))" ./$(DISPLAY_SIZE_TEST)
else
TEST_DISPLAY_DEP =
TEST_DISPLAY_RUN = @echo "Display capture smoke test skipped: needs macOS."
endif

# Render timing (median ms per frame): the DeflectionYoke (X-only and X+Y deflection), Scan Processor (lines x size)
# and the Scope Trace stroke.
BENCH_SOURCES = tests/deflection_yoke_bench.cpp src/video_bus.cpp src/video_graph_renderer.cpp src/signal_nodes.cpp src/signal_fields.cpp $(CAPTURE_STORE_SOURCES) src/video_engine.cpp src/freeze_frame_store.cpp src/frame_ring.cpp src/video_external_frame.cpp src/signal_ring.cpp src/crt_beam.cpp

build/deflection_yoke_bench: $(BENCH_SOURCES) $(wildcard src/*.hpp)
	mkdir -p build
	$(CXX) -std=c++17 -O2 -Wall -Wextra -Wno-unused-parameter -Isrc $(BENCH_SOURCES) -pthread -o $@

# Scan Processor render timing, one row per scanline count (same build rules, its own binary).
SCAN_PROCESSOR_BENCH_SOURCES = tests/scan_processor_bench.cpp src/video_bus.cpp src/video_graph_renderer.cpp src/signal_nodes.cpp src/signal_fields.cpp $(CAPTURE_STORE_SOURCES) src/video_engine.cpp src/freeze_frame_store.cpp src/frame_ring.cpp src/video_external_frame.cpp src/signal_ring.cpp src/crt_beam.cpp

build/scan_processor_bench: $(SCAN_PROCESSOR_BENCH_SOURCES) $(wildcard src/*.hpp)
	mkdir -p build
	$(CXX) -std=c++17 -O2 -Wall -Wextra -Wno-unused-parameter -Isrc $(SCAN_PROCESSOR_BENCH_SOURCES) -pthread -o $@

# Scope Trace stroke timing: depositScopeTrace at BEAM 0 and BEAM 1 over the longest TIME window, per mode and size.
SCOPE_BENCH_SOURCES = tests/scope_trace_bench.cpp src/video_bus.cpp src/video_graph_renderer.cpp src/signal_nodes.cpp src/signal_fields.cpp $(CAPTURE_STORE_SOURCES) src/video_engine.cpp src/freeze_frame_store.cpp src/frame_ring.cpp src/video_external_frame.cpp src/signal_ring.cpp src/crt_beam.cpp

build/scope_trace_bench: $(SCOPE_BENCH_SOURCES) $(wildcard src/*.hpp)
	mkdir -p build
	$(CXX) -std=c++17 -O2 -Wall -Wextra -Wno-unused-parameter -Isrc $(SCOPE_BENCH_SOURCES) -pthread -o $@

# Shared taps timing: a diamond graph N levels deep, each level reading the level below twice. Exponential
# re-rendering shows as time doubling per level.
SHARED_TAPS_BENCH_SOURCES = tests/shared_taps_bench.cpp src/video_bus.cpp src/video_graph_renderer.cpp src/signal_nodes.cpp src/signal_fields.cpp $(CAPTURE_STORE_SOURCES) src/video_engine.cpp src/freeze_frame_store.cpp src/frame_ring.cpp src/video_external_frame.cpp src/signal_ring.cpp src/crt_beam.cpp

build/shared_taps_bench: $(SHARED_TAPS_BENCH_SOURCES) $(wildcard src/*.hpp)
	mkdir -p build
	$(CXX) -std=c++17 -O2 -Wall -Wextra -Wno-unused-parameter -Isrc $(SHARED_TAPS_BENCH_SOURCES) -pthread -o $@

bench: build/deflection_yoke_bench build/scan_processor_bench build/scope_trace_bench build/shared_taps_bench
	./build/deflection_yoke_bench
	./build/scan_processor_bench
	./build/scope_trace_bench
	./build/shared_taps_bench

# The vendored Syphon framework needs macOS 12. plugin.mk's compile.mk sets 10.9 for compiles,
# so the minimum is set here, after it, and applies to the whole plugin.
ifeq ($(RASTERLAB_SYPHON),1)
FLAGS += -mmacosx-version-min=12.0
# The bridge reads frames with the legacy GL calls that Apple marks deprecated; silence those.
FLAGS += -DGL_SILENCE_DEPRECATION
endif

# Round-trip test for the Syphon bridge: publishes a known frame through the output
# bridge and reads it back through the input bridge, in one process.
SYPHON_TEST = build/tests/syphon_roundtrip

ifeq ($(RASTERLAB_SYPHON),1)
SYPHON_TEST_SOURCES = tests/syphon_roundtrip.mm tests/syphon_out_module_test.cpp src/syphon_bridge_mac.mm src/gl_video_texture.cpp \
	$(filter-out tests/bus_test.cpp,$(TEST_SOURCES))
$(SYPHON_TEST): $(SYPHON_TEST_SOURCES) src/SyphonOut.cpp $(wildcard src/*.hpp)
	@mkdir -p build/tests
	$(CXX) -std=c++17 -O2 -DRASTERLAB_WITH_SYPHON=1 -DGL_SILENCE_DEPRECATION -mmacosx-version-min=12.0 \
		-Isrc -I$(RACK_DIR)/include -I$(RACK_DIR)/dep/include -F$(CURDIR)/Frameworks \
		$(SYPHON_TEST_SOURCES) -L$(RACK_DIR) -lRack -pthread \
		-framework Cocoa -framework OpenGL -framework RLSyphon \
		-Wl,-rpath,$(CURDIR)/Frameworks \
		-o $@
endif

# vru-render-patch: renders what each Display in a .vcv patch would show, with no Rack running. It links the
# REAL module sources (every module .cpp except Display, Video Player, Syphon In and Syphon Out, which need
# decoders or the Syphon bridge) against the SDK's libRack, runs their process() and draws each Display's
# input with the Display's own renderer. Not part of the plugin. See AGENTS.md, "Seeing a patch without Rack".
ifeq ($(shell uname -s),Darwin)
RENDER_MODULE_SOURCES = $(filter-out src/Display.cpp src/VideoPlayer.cpp src/SyphonIn.cpp src/SyphonOut.cpp,$(wildcard src/[A-Z]*.cpp))
RENDER_CORE_SOURCES = src/camera_client_stub.cpp src/video_bus.cpp src/video_graph_renderer.cpp src/signal_nodes.cpp src/signal_fields.cpp $(CAPTURE_STORE_SOURCES) src/video_engine.cpp src/freeze_frame_store.cpp src/frame_ring.cpp src/video_external_frame.cpp src/signal_ring.cpp src/crt_beam.cpp src/render_service.cpp src/display_png.cpp src/shapes_gpu.cpp
RENDER_OBJECTS = $(patsubst src/%.cpp,build/render-obj/%.o,$(RENDER_MODULE_SOURCES) $(RENDER_CORE_SOURCES)) build/render-obj/vru_render_patch.o
RENDER_OPT ?= -O2
RENDER_CXXFLAGS = -std=c++17 $(RENDER_OPT) -I$(RACK_DIR)/include -I$(RACK_DIR)/dep/include -Isrc

# Keep the optimized benchmark objects separate from the strict test build, even
# when both targets are requested together.
build/bench-obj/%.o: RENDER_OPT = -O3 -funsafe-math-optimizations
build/render-obj/%.o: src/%.cpp $(wildcard src/*.hpp)
	@mkdir -p $(@D)
	$(CXX) $(RENDER_CXXFLAGS) -c $< -o $@

build/bench-obj/%.o: src/%.cpp $(wildcard src/*.hpp)
	@mkdir -p $(@D)
	$(CXX) $(RENDER_CXXFLAGS) -c $< -o $@

build/render-obj/vru_render_patch.o build/bench-obj/vru_render_patch.o: tools/vru_render_patch.cpp $(wildcard src/*.hpp)
	@mkdir -p $(@D)
	$(CXX) $(RENDER_CXXFLAGS) -c $< -o $@

build/vru-render-patch: $(RENDER_OBJECTS)
build/vru-render-bench: $(RENDER_OBJECTS:build/render-obj/%=build/bench-obj/%)
build/vru-render-patch build/vru-render-bench:
	$(CXX) $^ -L$(RACK_DIR) -lRack -pthread -framework OpenGL -o $@

render-patch: build/vru-render-patch
.PHONY: render-bench
render-bench: build/vru-render-bench

# The release compiler can place a bar boundary one pixel away from the strict build.
# Pin the Apple silicon release result using the same objects as the benchmark.
ifeq ($(ARCH_NAME),mac-arm64)
build/card_render_test: tests/card_render_test.cpp build/bench-obj/video_engine.o build/bench-obj/signal_ring.o
	$(CXX) -std=c++17 -O3 -funsafe-math-optimizations -Isrc $^ -pthread -o $@
test: build/card_render_test
TEST_CARD_RUN = ./build/card_render_test
endif

TEST_RENDER_DEP = build/vru-render-patch
TEST_RENDER_RUN = DYLD_LIBRARY_PATH="$(abspath $(RACK_DIR))" python3 tests/render_patch_test.py ./build/vru-render-patch
.PHONY: render-patch
else
TEST_RENDER_DEP =
TEST_RENDER_RUN = @echo "vru-render-patch test skipped: needs macOS."
endif

# make test runs the bus tests, the Video Player core and engine tests, then the Syphon round-trip
# when the bridge is linked, then the Display capture smoke test on macOS.
ifeq ($(RASTERLAB_SYPHON),1)
TEST_SYPHON_DEP = $(SYPHON_TEST)
TEST_SYPHON_RUN = DYLD_LIBRARY_PATH="$(abspath $(RACK_DIR))" $(SYPHON_TEST)
else
TEST_SYPHON_DEP =
TEST_SYPHON_RUN = @echo "Syphon round-trip skipped: needs RASTERLAB_SYPHON=1 on macOS."
endif

# Offline checks for Vector Osc (VRU-25): the circle, one voice against eight, ranges, repeatability and Z.
build/vector_osc_test: tests/vector_osc_test.cpp src/vector_osc_math.hpp src/vector_osc_letters.hpp
	mkdir -p build
	$(CXX) -std=c++17 -O2 -Wall -Wextra -Isrc tests/vector_osc_test.cpp -o $@

# Offline checks for Video Probe (VRU-26): the sampler maths, the meters, GATE and the lock-free hand-off.
build/video_probe_test: tests/video_probe_test.cpp src/video_probe_math.hpp
	mkdir -p build
	$(CXX) -std=c++17 -O2 -Wall -Wextra -Isrc tests/video_probe_test.cpp -pthread -o $@

build/octoscillator_test: tests/octoscillator_test.cpp src/octoscillator_math.hpp src/lorenz.hpp
	mkdir -p build
	$(CXX) -std=c++17 -O2 -Wall -Wextra -Isrc tests/octoscillator_test.cpp -o $@

# Headless integration with Rack's real Module/Port/JSON implementation (macOS SDK).
ifeq ($(shell uname -s),Darwin)
# Run after packaging, against an unpacked build. Leave dist and the Rack user folder alone.
RACK_RESOURCES ?= /Applications/VCV Rack 2 Pro.app/Contents/Resources
.PHONY: test-package
test-package: build/beam_panel_test build/vru_bus_dylib_test
	@test -f "$(VRU_DIR)/plugin.dylib" || { echo "Set VRU_DIR to an unpacked VideoResearchUnit directory."; exit 1; }
	mkdir -p build/panel-test-user
	DYLD_LIBRARY_PATH="$(abspath $(RACK_DIR))" ./build/beam_panel_test "$(VRU_DIR)" "$(RACK_RESOURCES)"
	DYLD_LIBRARY_PATH="$(abspath $(RACK_DIR))" ./build/vru_bus_dylib_test "$(VRU_DIR)/plugin.dylib"
	python3 scripts/check-camera-boundary.py --self-test "$(VRU_DIR)/plugin.dylib" $(if $(filter 1,$(RASTERLAB_SYPHON)),"$(VRU_DIR)/Frameworks/RLSyphon.framework/Versions/A/RLSyphon")
ifeq ($(RASTERLAB_SYPHON),1)
	codesign --verify --strict --verbose=2 "$(VRU_DIR)/Frameworks/RLSyphon.framework/Versions/A"
	codesign --verify --strict --verbose=2 "$(VRU_DIR)/helpers/VRU Camera.app"
	test "$$(/usr/libexec/PlistBuddy -c 'Print CFBundleShortVersionString' "$(VRU_DIR)/helpers/VRU Camera.app/Contents/Info.plist")" = "$(VERSION)"
	test "$$(/usr/libexec/PlistBuddy -c 'Print CFBundleVersion' "$(VRU_DIR)/helpers/VRU Camera.app/Contents/Info.plist")" = "$(VERSION)"
	/usr/libexec/PlistBuddy -c 'Print NSMicrophoneUsageDescription' "$(VRU_DIR)/helpers/VRU Camera.app/Contents/Info.plist" > /dev/null
	otool -L "$(VRU_DIR)/helpers/VRU Camera.app/Contents/MacOS/VRU Camera" | grep -F '@rpath/RLSyphon.framework/Versions/A/RLSyphon'
	otool -l "$(VRU_DIR)/helpers/VRU Camera.app/Contents/MacOS/VRU Camera" | grep -F '@executable_path/../../../../Frameworks'
	DYLD_LIBRARY_PATH="$(abspath $(RACK_DIR))" python3 tests/camera_helper_test.py build/camera_helper_test "$(VRU_DIR)/helpers/VRU Camera.app"
endif

build/beam_panel_test: tests/beam_panel_test.cpp src/three_way_switch.hpp src/panel_style.hpp
	mkdir -p build
	$(CXX) -std=c++17 -O2 -I$(RACK_DIR)/include -I$(RACK_DIR)/dep/include $< -L$(RACK_DIR) -lRack -o $@

build/octoscillator_module_test: tests/octoscillator_module_test.cpp src/Octoscillator.cpp src/octoscillator_math.hpp src/lorenz.hpp src/panel_style.hpp src/three_way_switch.hpp
	mkdir -p build
	$(CXX) -std=c++17 -O2 -I$(RACK_DIR)/include -I$(RACK_DIR)/dep/include -Isrc $< -L$(RACK_DIR) -lRack -o $@
TEST_OCT_MODULE_DEP = build/octoscillator_module_test
TEST_OCT_MODULE_RUN = DYLD_LIBRARY_PATH="$(abspath $(RACK_DIR))" ./build/octoscillator_module_test

build/dual_lfo_chaos_module_test: tests/dual_lfo_chaos_module_test.cpp src/DualLfoChaos.cpp src/lorenz.hpp src/hz_param.hpp src/expo_hz.hpp src/panel_style.hpp
	mkdir -p build
	$(CXX) -std=c++17 -O2 -I$(RACK_DIR)/include -I$(RACK_DIR)/dep/include -Isrc $< -L$(RACK_DIR) -lRack -o $@
test: build/dual_lfo_chaos_module_test
TEST_DUAL_LFO_MODULE_RUN = DYLD_LIBRARY_PATH="$(abspath $(RACK_DIR))" ./build/dual_lfo_chaos_module_test

build/one_volt_cv_out_module_test: tests/one_volt_cv_out_module_test.cpp src/OneVoltCvOut.cpp src/plugin.hpp src/panel_style.hpp
	mkdir -p build
	$(CXX) -std=c++17 -O3 -funsafe-math-optimizations -I$(RACK_DIR)/include -I$(RACK_DIR)/dep/include -Isrc $< -L$(RACK_DIR) -lRack -o $@
test: build/one_volt_cv_out_module_test
TEST_ONE_VOLT_CV_OUT_RUN = DYLD_LIBRARY_PATH="$(abspath $(RACK_DIR))" ./build/one_volt_cv_out_module_test

build/video_mixer_module_test build/video_mixer_module_test_tsan: tests/video_mixer_module_test.cpp src/VideoMixer.cpp src/BusMixer.cpp src/FrameDelay.cpp src/Focus.cpp src/video_bus.cpp src/frame_ring.cpp $(wildcard src/*.hpp)
	mkdir -p build
	$(CXX) -std=c++17 $(MIXER_TEST_FLAGS) -I$(RACK_DIR)/include -I$(RACK_DIR)/dep/include -Isrc $< src/video_bus.cpp src/frame_ring.cpp -L$(RACK_DIR) -lRack -pthread -o $@
build/video_mixer_module_test: MIXER_TEST_FLAGS = -O2
build/video_mixer_module_test_tsan: MIXER_TEST_FLAGS = -O1 -g -fsanitize=thread
test: build/video_mixer_module_test
tsan: build/video_mixer_module_test_tsan
TEST_MIXER_MODULE_RUN = DYLD_LIBRARY_PATH="$(abspath $(RACK_DIR))" ./build/video_mixer_module_test
TEST_MIXER_TSAN_RUN = DYLD_LIBRARY_PATH="$(abspath $(RACK_DIR))" ./build/video_mixer_module_test_tsan

SCOPE_MODULE_SOURCES = src/video_bus.cpp src/video_graph_renderer.cpp src/signal_nodes.cpp src/signal_fields.cpp $(CAPTURE_STORE_SOURCES) src/video_engine.cpp src/freeze_frame_store.cpp src/frame_ring.cpp src/video_external_frame.cpp src/signal_ring.cpp src/crt_beam.cpp
build/signal_module_test build/signal_module_test_tsan: tests/signal_module_test.cpp src/CoordinateProcessor.cpp src/VideoArithmetic.cpp src/ColorComponents.cpp src/MatrixMixer.cpp src/BandSeparator.cpp src/ChromaKeyer.cpp src/TextureGenerator.cpp src/VideoRouter.cpp src/VideoFilter.cpp src/VideoLogic.cpp src/WaveformSampler.cpp src/FrameDelay.cpp src/BusMixer.cpp $(SCOPE_MODULE_SOURCES) $(wildcard src/*.hpp)
	mkdir -p build
	$(CXX) -std=c++17 $(SIGNAL_MODULE_FLAGS) -I$(RACK_DIR)/include -I$(RACK_DIR)/dep/include -Isrc $< $(SCOPE_MODULE_SOURCES) -L$(RACK_DIR) -lRack -pthread -o $@
build/signal_module_test: SIGNAL_MODULE_FLAGS = -O2
build/signal_module_test_tsan: SIGNAL_MODULE_FLAGS = -O1 -g -fsanitize=thread
tsan: build/signal_module_test_tsan
TEST_SIGNAL_MODULE_TSAN_RUN = DYLD_LIBRARY_PATH="$(abspath $(RACK_DIR))" ./build/signal_module_test_tsan texture
test: build/signal_module_test
TEST_SIGNAL_MODULE_RUN = DYLD_LIBRARY_PATH="$(abspath $(RACK_DIR))" ./build/signal_module_test

build/video_probe_module_test: tests/video_probe_module_test.cpp src/VideoProbe.cpp src/render_service.cpp $(SCOPE_MODULE_SOURCES) $(wildcard src/*.hpp)
	@mkdir -p build
	$(CXX) -std=c++17 -O2 -I$(RACK_DIR)/include -I$(RACK_DIR)/dep/include -Isrc $< src/render_service.cpp $(SCOPE_MODULE_SOURCES) -L$(RACK_DIR) -lRack -pthread -o $@
test: build/video_probe_module_test
TEST_PROBE_MODULE_RUN = DYLD_LIBRARY_PATH="$(abspath $(RACK_DIR))" ./build/video_probe_module_test
build/shapes_module_test: tests/shapes_module_test.cpp src/Shapes.cpp $(SCOPE_MODULE_SOURCES) $(wildcard src/*.hpp)
	@mkdir -p build
	$(CXX) -std=c++17 -O2 -I$(RACK_DIR)/include -I$(RACK_DIR)/dep/include -Isrc $< $(SCOPE_MODULE_SOURCES) -L$(RACK_DIR) -lRack -o $@
test: build/shapes_module_test
TEST_SHAPES_MODULE_RUN = DYLD_LIBRARY_PATH="$(abspath $(RACK_DIR))" ./build/shapes_module_test
# Headless fixtures use the stub, except the LaunchServices fixture which
# hard-codes --test-pattern when starting its separate helper processes.
CAMERA_TEST_INCLUDES = -I$(RACK_DIR)/include -I$(RACK_DIR)/dep/include -Isrc
build/camera_module_test build/camera_module_test_tsan: tests/camera_module_test.cpp src/Camera.cpp src/camera_client_stub.cpp $(SCOPE_MODULE_SOURCES) $(wildcard src/*.hpp)
	@mkdir -p build
	$(CXX) -std=c++17 $(CAMERA_TEST_FLAGS) $(CAMERA_TEST_INCLUDES) $< src/camera_client_stub.cpp $(SCOPE_MODULE_SOURCES) -L$(RACK_DIR) -lRack -pthread -o $@
build/camera_module_test: CAMERA_TEST_FLAGS = -O3 -funsafe-math-optimizations
build/camera_module_test_tsan: CAMERA_TEST_FLAGS = -O1 -g -fsanitize=thread
test: build/camera_module_test
tsan: build/camera_module_test_tsan
TEST_CAMERA_MODULE_RUN = DYLD_LIBRARY_PATH="$(abspath $(RACK_DIR))" ./build/camera_module_test
TEST_CAMERA_TSAN_RUN = DYLD_LIBRARY_PATH="$(abspath $(RACK_DIR))" ./build/camera_module_test_tsan thread

ifeq ($(RASTERLAB_SYPHON),1)
build/camera_helper_test: tests/camera_helper_test.cpp tests/camera_helper_fixture.hpp src/Camera.cpp src/camera_client_mac.mm src/syphon_bridge_mac.mm $(SCOPE_MODULE_SOURCES) $(wildcard src/*.hpp)
	@mkdir -p build
	$(CXX) $(CAMERA_NATIVE_FLAGS) $(CAMERA_TEST_INCLUDES) -DRASTERLAB_WITH_SYPHON=1 -DVRU_CAMERA_TEST=1 $< src/camera_client_mac.mm src/syphon_bridge_mac.mm $(SCOPE_MODULE_SOURCES) -L$(RACK_DIR) -lRack -pthread $(CAMERA_FRAMEWORKS) -Wl,-rpath,$(CURDIR)/Frameworks -o $@
test: build/camera_helper_test $(CAMERA_BUILD)
TEST_CAMERA_HELPER_RUN = DYLD_LIBRARY_PATH="$(abspath $(RACK_DIR))" python3 tests/camera_helper_test.py build/camera_helper_test "$(CAMERA_APP)"
test-package: build/camera_helper_test
endif

SYPHON_IN_MODULE_SOURCES = src/syphon_bridge.cpp src/render_service.cpp $(SCOPE_MODULE_SOURCES)
build/syphon_in_module_test: tests/syphon_in_module_test.cpp src/SyphonIn.cpp $(SYPHON_IN_MODULE_SOURCES) $(wildcard src/*.hpp)
	mkdir -p build
	$(CXX) -std=c++17 -O2 -I$(RACK_DIR)/include -I$(RACK_DIR)/dep/include -Isrc $< $(SYPHON_IN_MODULE_SOURCES) -L$(RACK_DIR) -lRack -o $@
test: build/syphon_in_module_test
TEST_SYPHON_IN_MODULE_RUN = DYLD_LIBRARY_PATH="$(abspath $(RACK_DIR))" ./build/syphon_in_module_test
build/bus_mixer_module_test: tests/bus_mixer_module_test.cpp src/BusMixer.cpp src/DeflectionYoke.cpp src/FrameDelay.cpp src/Ramps.cpp src/render_service.cpp $(SCOPE_MODULE_SOURCES) $(wildcard src/*.hpp)
	mkdir -p build
	$(CXX) -std=c++17 -O2 -I$(RACK_DIR)/include -I$(RACK_DIR)/dep/include -Isrc tests/bus_mixer_module_test.cpp src/render_service.cpp $(SCOPE_MODULE_SOURCES) -L$(RACK_DIR) -lRack -o $@
test: build/bus_mixer_module_test
TEST_BUS_MIXER_MODULE_RUN = DYLD_LIBRARY_PATH="$(abspath $(RACK_DIR))" ./build/bus_mixer_module_test
test: build/line_field_module_test
TEST_LINE_FIELD_MODULE_RUN = DYLD_LIBRARY_PATH="$(abspath $(RACK_DIR))" ./build/line_field_module_test
build/line_field_module_test: tests/line_field_module_test.cpp src/LineField.cpp src/FrameDelay.cpp src/BusMixer.cpp $(SCOPE_MODULE_SOURCES) $(wildcard src/*.hpp)
	mkdir -p build
	$(CXX) -std=c++17 -O2 -I$(RACK_DIR)/include -I$(RACK_DIR)/dep/include -Isrc tests/line_field_module_test.cpp $(SCOPE_MODULE_SOURCES) -L$(RACK_DIR) -lRack -o $@
test: build/color_lab_module_test
TEST_COLOR_LAB_MODULE_RUN = DYLD_LIBRARY_PATH="$(abspath $(RACK_DIR))" ./build/color_lab_module_test
build/color_lab_module_test: tests/color_lab_module_test.cpp src/ColorLab.cpp src/FrameDelay.cpp src/BusMixer.cpp $(SCOPE_MODULE_SOURCES) $(wildcard src/*.hpp)
	mkdir -p build
	$(CXX) -std=c++17 -O2 -I$(RACK_DIR)/include -I$(RACK_DIR)/dep/include -Isrc $< $(SCOPE_MODULE_SOURCES) -L$(RACK_DIR) -lRack -o $@
test: build/wave_shaper_module_test
TEST_WAVE_SHAPER_MODULE_RUN = DYLD_LIBRARY_PATH="$(abspath $(RACK_DIR))" ./build/wave_shaper_module_test
build/wave_shaper_module_test: tests/wave_shaper_module_test.cpp src/WaveShaper.cpp src/FrameDelay.cpp src/BusMixer.cpp $(SCOPE_MODULE_SOURCES) $(wildcard src/*.hpp)
	mkdir -p build
	$(CXX) -std=c++17 -O2 -I$(RACK_DIR)/include -I$(RACK_DIR)/dep/include -Isrc $< $(SCOPE_MODULE_SOURCES) -L$(RACK_DIR) -lRack -o $@
test: build/freeze_frame_module_test
TEST_FREEZE_FRAME_MODULE_RUN = DYLD_LIBRARY_PATH="$(abspath $(RACK_DIR))" ./build/freeze_frame_module_test
build/freeze_frame_module_test: tests/freeze_frame_module_test.cpp src/FreezeFrame.cpp src/FrameDelay.cpp src/BusMixer.cpp $(SCOPE_MODULE_SOURCES) $(wildcard src/*.hpp)
	mkdir -p build
	$(CXX) -std=c++17 -O2 -I$(RACK_DIR)/include -I$(RACK_DIR)/dep/include -Isrc $< $(SCOPE_MODULE_SOURCES) -L$(RACK_DIR) -lRack -o $@
test: build/rotator_module_test
TEST_ROTATOR_MODULE_RUN = DYLD_LIBRARY_PATH="$(abspath $(RACK_DIR))" ./build/rotator_module_test
build/rotator_module_test: tests/rotator_module_test.cpp src/Rotator.cpp src/FrameDelay.cpp src/BusMixer.cpp $(SCOPE_MODULE_SOURCES) $(wildcard src/*.hpp)
	mkdir -p build
	$(CXX) -std=c++17 -O2 -I$(RACK_DIR)/include -I$(RACK_DIR)/dep/include -Isrc $< $(SCOPE_MODULE_SOURCES) -L$(RACK_DIR) -lRack -o $@
test: build/focus_module_test
TEST_FOCUS_MODULE_RUN = DYLD_LIBRARY_PATH="$(abspath $(RACK_DIR))" ./build/focus_module_test
build/focus_module_test: tests/focus_module_test.cpp src/Focus.cpp src/FrameDelay.cpp src/BusMixer.cpp $(SCOPE_MODULE_SOURCES) $(wildcard src/*.hpp)
	mkdir -p build
	$(CXX) -std=c++17 -O3 -funsafe-math-optimizations -I$(RACK_DIR)/include -I$(RACK_DIR)/dep/include -Isrc $< $(SCOPE_MODULE_SOURCES) -L$(RACK_DIR) -lRack -o $@
test: build/keyer_module_test
TEST_KEYER_MODULE_RUN = DYLD_LIBRARY_PATH="$(abspath $(RACK_DIR))" ./build/keyer_module_test
build/keyer_module_test: tests/keyer_module_test.cpp src/Keyer.cpp src/FrameDelay.cpp src/BusMixer.cpp $(SCOPE_MODULE_SOURCES) $(wildcard src/*.hpp)
	mkdir -p build
	$(CXX) -std=c++17 -O2 -I$(RACK_DIR)/include -I$(RACK_DIR)/dep/include -Isrc $< $(SCOPE_MODULE_SOURCES) -L$(RACK_DIR) -lRack -o $@
test: build/colorizer_module_test
TEST_COLORIZER_MODULE_RUN = DYLD_LIBRARY_PATH="$(abspath $(RACK_DIR))" ./build/colorizer_module_test
build/colorizer_module_test: tests/colorizer_module_test.cpp src/Colorizer.cpp src/FrameDelay.cpp src/BusMixer.cpp $(SCOPE_MODULE_SOURCES) $(wildcard src/*.hpp)
	mkdir -p build
	$(CXX) -std=c++17 -O2 -I$(RACK_DIR)/include -I$(RACK_DIR)/dep/include -Isrc $< $(SCOPE_MODULE_SOURCES) -L$(RACK_DIR) -lRack -o $@
build/scope_trace_module_test: tests/scope_trace_module_test.cpp src/ScopeTrace.cpp $(SCOPE_MODULE_SOURCES) $(wildcard src/*.hpp)
	mkdir -p build
	$(CXX) -std=c++17 -O2 -I$(RACK_DIR)/include -I$(RACK_DIR)/dep/include -Isrc tests/scope_trace_module_test.cpp $(SCOPE_MODULE_SOURCES) -L$(RACK_DIR) -lRack -o $@
build/feedback_module_test: tests/feedback_module_test.cpp src/Feedback.cpp src/BusMixer.cpp src/FrameDelay.cpp $(SCOPE_MODULE_SOURCES) $(wildcard src/*.hpp)
	mkdir -p build
	$(CXX) -std=c++17 -O2 -I$(RACK_DIR)/include -I$(RACK_DIR)/dep/include -Isrc tests/feedback_module_test.cpp $(SCOPE_MODULE_SOURCES) -L$(RACK_DIR) -lRack -o $@
test: build/raster_module_test
TEST_RASTER_MODULE_RUN = DYLD_LIBRARY_PATH="$(abspath $(RACK_DIR))" ./build/raster_module_test
build/raster_module_test: tests/raster_module_test.cpp src/Raster.cpp src/VideoProbe.cpp src/render_service.cpp $(SCOPE_MODULE_SOURCES) $(wildcard src/*.hpp)
	mkdir -p build
	$(CXX) -std=c++17 -O3 -funsafe-math-optimizations -I$(RACK_DIR)/include -I$(RACK_DIR)/dep/include -Isrc $< src/render_service.cpp $(SCOPE_MODULE_SOURCES) -L$(RACK_DIR) -lRack -o $@
build/scan_sync_module_test: tests/scan_sync_module_test.cpp src/ScanSync.cpp src/DeflectionYoke.cpp $(SCOPE_MODULE_SOURCES) $(wildcard src/*.hpp)
	mkdir -p build
	$(CXX) -std=c++17 -O2 -I$(RACK_DIR)/include -I$(RACK_DIR)/dep/include -Isrc tests/scan_sync_module_test.cpp $(SCOPE_MODULE_SOURCES) -L$(RACK_DIR) -lRack -o $@
BEAM_TESTS = build/deflection_drive_test build/scan_processor_module_test
BEAM_TSAN_TESTS = $(addsuffix _tsan,$(BEAM_TESTS))
$(BEAM_TESTS): BEAM_TEST_FLAGS = -O2
$(BEAM_TSAN_TESTS): BEAM_TEST_FLAGS = -O1 -g -fsanitize=thread
build/deflection_drive_test build/deflection_drive_test_tsan: tests/deflection_drive_test.cpp src/DeflectionYoke.cpp
build/scan_processor_module_test build/scan_processor_module_test_tsan: tests/scan_processor_module_test.cpp src/ScanProcessor.cpp src/ScanSync.cpp src/FrameDelay.cpp src/BusMixer.cpp
$(BEAM_TESTS) $(BEAM_TSAN_TESTS): $(SCOPE_MODULE_SOURCES) $(wildcard src/*.hpp)
	mkdir -p build
	$(CXX) -std=c++17 $(BEAM_TEST_FLAGS) -I$(RACK_DIR)/include -I$(RACK_DIR)/dep/include -Isrc $(filter tests/%.cpp,$^) $(SCOPE_MODULE_SOURCES) -L$(RACK_DIR) -lRack -pthread -o $@
tsan: $(BEAM_TSAN_TESTS)
TEST_BEAM_TSAN_RUN = export DYLD_LIBRARY_PATH="$(abspath $(RACK_DIR))" && ./build/deflection_drive_test_tsan && ./build/scan_processor_module_test_tsan
TEST_SYNC_MODULE_DEP = build/scan_sync_module_test $(BEAM_TESTS)
TEST_SYNC_MODULE_RUN = export DYLD_LIBRARY_PATH="$(abspath $(RACK_DIR))" && ./build/scan_sync_module_test && ./build/deflection_drive_test && ./build/scan_processor_module_test
build/vector_osc_module_test: tests/vector_osc_module_test.cpp src/VectorOsc.cpp src/vector_osc_math.hpp src/vector_osc_letters.hpp src/vector_osc_layout.hpp
	mkdir -p build
	$(CXX) -std=c++17 -O2 -I$(RACK_DIR)/include -I$(RACK_DIR)/dep/include -Isrc $< -L$(RACK_DIR) -lRack -o $@
TEST_VECTOR_OSC_MODULE_DEP = build/vector_osc_module_test
TEST_VECTOR_OSC_MODULE_RUN = DYLD_LIBRARY_PATH="$(abspath $(RACK_DIR))" ./build/vector_osc_module_test
build/video_osc_module_test: tests/video_osc_module_test.cpp src/VideoOsc.cpp src/video_osc_audio.hpp src/render_service.cpp $(SCOPE_MODULE_SOURCES) $(wildcard src/*.hpp)
	mkdir -p build
	$(CXX) -std=c++17 -O2 -I$(RACK_DIR)/include -I$(RACK_DIR)/dep/include -Isrc tests/video_osc_module_test.cpp src/render_service.cpp $(SCOPE_MODULE_SOURCES) -L$(RACK_DIR) -lRack -o $@
TEST_VIDEOOSC_MODULE_DEP = build/video_osc_module_test
TEST_VIDEOOSC_MODULE_RUN = DYLD_LIBRARY_PATH="$(abspath $(RACK_DIR))" ./build/video_osc_module_test
build/ramps_module_test: tests/ramps_module_test.cpp src/Ramps.cpp src/render_service.cpp $(SCOPE_MODULE_SOURCES) $(wildcard src/*.hpp)
	@mkdir -p build
	$(CXX) -std=c++17 -O2 -I$(RACK_DIR)/include -I$(RACK_DIR)/dep/include -Isrc tests/ramps_module_test.cpp src/render_service.cpp $(SCOPE_MODULE_SOURCES) -L$(RACK_DIR) -lRack -o $@
TEST_RAMPS_MODULE_DEP = build/ramps_module_test
TEST_RAMPS_MODULE_RUN = DYLD_LIBRARY_PATH="$(abspath $(RACK_DIR))" ./build/ramps_module_test
TEST_FEEDBACK_MODULE_DEP = build/feedback_module_test
TEST_FEEDBACK_MODULE_RUN = DYLD_LIBRARY_PATH="$(abspath $(RACK_DIR))" ./build/feedback_module_test
TEST_SCOPE_MODULE_DEP = build/scope_trace_module_test
TEST_SCOPE_MODULE_RUN = DYLD_LIBRARY_PATH="$(abspath $(RACK_DIR))" ./build/scope_trace_module_test

# The client header and the example client (docs/vru_bus_v2_example.hpp) against the real table and an old stand-in.
build/vru_bus_client_test: tests/vru_bus_client_test.cpp docs/vru_bus_v2_example.hpp include/vru_bus_client.hpp include/vru_bus.h $(API_CORE_SOURCES) $(wildcard src/*.hpp)
	mkdir -p build
	$(CXX) -std=c++17 -O2 -I$(RACK_DIR)/include -I$(RACK_DIR)/dep/include -Isrc -Iinclude -Idocs tests/vru_bus_client_test.cpp $(API_CORE_SOURCES) -pthread -L$(RACK_DIR) -lRack -o $@
TEST_V2_CLIENT_DEP = build/vru_bus_client_test
TEST_V2_CLIENT_RUN = DYLD_LIBRARY_PATH="$(abspath $(RACK_DIR))" ./build/vru_bus_client_test
else
TEST_V2_CLIENT_DEP =
TEST_V2_CLIENT_RUN = @echo "vru_bus_client_test skipped: needs the macOS Rack SDK."
endif

test: build/display_recording_handoff_test $(TEST_SYNC_MODULE_DEP) $(TEST_VIDEOOSC_MODULE_DEP) $(TEST_VECTOR_OSC_MODULE_DEP) $(TEST_RAMPS_MODULE_DEP) $(TEST_OCT_MODULE_DEP) $(TEST_SCOPE_MODULE_DEP) $(TEST_FEEDBACK_MODULE_DEP) build/octoscillator_test build/vector_osc_test build/video_probe_test build/raster_scan_test build/bus_test build/shapes_test build/video_clock_test build/focus_test build/frame_delay_test build/picture_mod_test build/feedback_fade_test build/precision_test build/pointwise_table_test build/render_derive_test build/demo_patch_render_test build/video_player_test build/video_player_engine_test build/vru_bus_api_test build/vru_bus_api_golden_test build/vru_bus_api_service_test build/render_pool_stress_test build/vru_bus_api_v2_test build/vru_bus_api_precision_test build/vru_bus_v1_header_test $(TEST_V2_CLIENT_DEP) build/vru_bus_dylib_test $(API_TEST_DYLIB) $(TEST_SYPHON_DEP) $(TEST_DISPLAY_DEP) $(TEST_RENDER_DEP)
	./build/signal_test
	$(TEST_SIGNAL_MODULE_RUN)
	./build/display_recording_handoff_test
	./build/octoscillator_test
	./build/vector_osc_test
	$(TEST_VECTOR_OSC_MODULE_RUN)
	./build/video_probe_test
	$(TEST_PROBE_MODULE_RUN)
	./build/raster_scan_test
	$(TEST_RASTER_MODULE_RUN)
	$(TEST_VIDEOOSC_MODULE_RUN)
	$(TEST_RAMPS_MODULE_RUN)
	$(TEST_SHAPES_MODULE_RUN)
	$(TEST_CAMERA_MODULE_RUN)
	$(TEST_CAMERA_HELPER_RUN)
	$(TEST_BUS_MIXER_MODULE_RUN)
	$(TEST_LINE_FIELD_MODULE_RUN)
	$(TEST_COLOR_LAB_MODULE_RUN)
	$(TEST_WAVE_SHAPER_MODULE_RUN)
	$(TEST_ONE_VOLT_CV_OUT_RUN)
	$(TEST_FREEZE_FRAME_MODULE_RUN)
	$(TEST_ROTATOR_MODULE_RUN)
	$(TEST_FOCUS_MODULE_RUN)
	$(TEST_KEYER_MODULE_RUN)
	$(TEST_COLORIZER_MODULE_RUN)
	python3 tests/space_vru_panels_test.py
	python3 scripts/check-video-osc-panel.py
	python3 scripts/check-panel.py --header src/deflection_yoke_layout.hpp --width kYokePanelWidth --macro YOKE_LAYOUT --title "DEFLECTION YOKE"
	python3 scripts/check-panel.py --header src/scan_processor_layout.hpp --width kScanProcessorPanelWidth --macro SCAN_PROCESSOR_LAYOUT --title "SCAN PROCESSOR" --preview kScanReadout
	python3 scripts/check-panel.py --header src/scan_sync_layout.hpp --width kScanSyncPanelWidth --macro SCAN_SYNC_LAYOUT --title "SCAN SYNC"
	python3 scripts/check-panel.py --header src/coordinate_processor_layout.hpp --width kCoordinatePanelWidth --macro COORDINATE_LAYOUT --title "COORDINATE PROCESSOR"
	python3 scripts/check-panel.py --header src/video_arithmetic_layout.hpp --width kArithmeticPanelWidth --macro VIDEO_ARITHMETIC_LAYOUT --title "VIDEO ARITHMETIC"
	python3 scripts/check-panel.py --header src/color_components_layout.hpp --width kColorComponentsPanelWidth --macro COLOR_COMPONENTS_LAYOUT --title "COLOR COMPONENTS"
	python3 scripts/check-panel.py --header src/matrix_mixer_layout.hpp --width kMatrixMixerPanelWidth --macro MATRIX_MIXER_LAYOUT --title "MATRIX MIXER"
	python3 scripts/check-panel.py --header src/chroma_keyer_layout.hpp --width kChromaKeyerPanelWidth --macro CHROMA_KEYER_LAYOUT --title "CHROMA KEYER"
	python3 scripts/check-panel.py --header src/band_separator_layout.hpp --width kBandSeparatorPanelWidth --macro BAND_SEPARATOR_LAYOUT --title "BAND SEPARATOR"
	python3 scripts/check-panel.py --header src/texture_generator_layout.hpp --width kTextureGeneratorPanelWidth --macro TEXTURE_GENERATOR_LAYOUT --title "TEXTURE GENERATOR"
	python3 scripts/check-panel.py --header src/video_logic_layout.hpp --width kVideoLogicPanelWidth --macro VIDEO_LOGIC_LAYOUT --title "VIDEO LOGIC"
	python3 scripts/check-panel.py --header src/waveform_sampler_layout.hpp --width kWaveformSamplerPanelWidth --macro WAVEFORM_SAMPLER_LAYOUT --title "WAVEFORM SAMPLER"
	python3 scripts/check-panel.py --header src/video_router_layout.hpp --width kVideoRouterPanelWidth --macro VIDEO_ROUTER_LAYOUT --title "VIDEO ROUTER"
	python3 scripts/check-panel.py --header src/video_filter_layout.hpp --width kVideoFilterPanelWidth --macro VIDEO_FILTER_LAYOUT --title "VIDEO FILTER"
	python3 scripts/check-panel.py --header src/raster_layout.hpp --width kRasterPanelWidth --macro RASTER_LAYOUT --title RASTER
	python3 scripts/check-panel.py --header src/shapes_layout.hpp --width kShapesPanelWidth --macro SHAPES_LAYOUT --title SHAPES
	python3 scripts/check-panel.py --header src/ramps_layout.hpp --width kRampsPanelWidth --macro RAMPS_LAYOUT --title RAMPS --preview kRampsPreview
	python3 scripts/check-panel.py --header src/rotator_layout.hpp --width kRotatorPanelWidth --macro ROTATOR_LAYOUT --title ROTATOR
	python3 scripts/check-panel.py --header src/vector_osc_layout.hpp --width kVectorOscPanelWidth --macro VECTOR_OSC_LAYOUT --title "VECTOR OSC"
	python3 scripts/check-panel.py --header src/video_probe_layout.hpp --width kVideoProbePanelWidth --macro VIDEO_PROBE_LAYOUT --title "VIDEO PROBE" --preview kVideoProbePreview
	python3 scripts/check-panel.py --header src/camera_layout.hpp --width kCameraPanelWidth --macro CAMERA_LAYOUT --title CAMERA --preview kCameraReadout
	python3 scripts/check-camera-readout.py
	python3 scripts/check-camera-boundary.py --self-test
	$(TEST_OCT_MODULE_RUN)
	$(TEST_DUAL_LFO_MODULE_RUN)
	$(TEST_SYNC_MODULE_RUN)
	$(TEST_SCOPE_MODULE_RUN)
	$(TEST_FEEDBACK_MODULE_RUN)
	$(TEST_MIXER_MODULE_RUN)
	./build/bus_test $(TEST_PROOF_DIR)
	./build/shapes_test $(TEST_PROOF_DIR)
	./build/video_clock_test
	./build/focus_test $(TEST_PROOF_DIR)
	./build/frame_delay_test
	./build/picture_mod_test
	./build/feedback_fade_test
	./build/precision_test
	./build/pointwise_table_test
	./build/render_derive_test
	./build/demo_patch_render_test
	./build/video_player_test
	./build/video_player_engine_test
	./build/vru_bus_api_test
	./build/vru_bus_api_golden_test
	./build/vru_bus_api_service_test
	./build/render_pool_stress_test
	./build/vru_bus_api_v2_test
	./build/vru_bus_api_precision_test
	./build/vru_bus_v1_header_test
	$(TEST_V2_CLIENT_RUN)
	./build/vru_bus_dylib_test $(API_TEST_DYLIB)
	@if [ -f plugin.dylib ]; then DYLD_LIBRARY_PATH="$(abspath $(RACK_DIR))" ./build/vru_bus_dylib_test ./plugin.dylib; fi
	$(TEST_SYPHON_IN_MODULE_RUN)
	$(TEST_SYPHON_RUN)
	$(TEST_DISPLAY_RUN)
	$(TEST_CARD_RUN)
	$(TEST_RENDER_RUN)

# Picture check for the numbered demo patches: every LFO-modulated destination at the ends of its swing must
# leave a lit, centred picture. No Rack needed. See scripts/check-demo-ranges.py for the numeric table.
DEMO_RENDER_TEST_SOURCES = tests/demo_patch_render_test.cpp src/video_bus.cpp src/video_graph_renderer.cpp src/signal_nodes.cpp src/signal_fields.cpp $(CAPTURE_STORE_SOURCES) src/video_engine.cpp src/freeze_frame_store.cpp src/frame_ring.cpp src/video_external_frame.cpp src/signal_ring.cpp src/crt_beam.cpp

build/demo_patch_render_test: $(DEMO_RENDER_TEST_SOURCES) $(wildcard src/*.hpp)
	mkdir -p build
	$(CXX) -std=c++17 -O2 -Wall -Wextra -Wno-unused-parameter -Isrc $(DEMO_RENDER_TEST_SOURCES) -pthread -o $@

# Demo patches and the demo clip are NOT part of the plugin package. This zip is a separate
# download for the GitHub release: the numbered demo patches, plus the Muybridge clip and its credits.
# The clip itself is not in the source repository: it ships in the release download only. To run this target
# yourself, put muybridge-horse-in-motion.mp4 (see release-extras/CREDITS.md for the source) in release-extras/.
RELEASE_EXTRAS_ZIP = dist/VideoResearchUnit-demos-$(VERSION).zip
release-extras:
	mkdir -p dist
	rm -f $(RELEASE_EXTRAS_ZIP)
	rm -rf build/release-extras && mkdir -p "build/release-extras/VideoResearchUnit demos/clip"
	cp patches/[0-9]*\ -\ *.vcv "patches/70s V slow tide.vcv" "build/release-extras/VideoResearchUnit demos/"
	cp release-extras/muybridge-horse-in-motion.mp4 release-extras/CREDITS.md "build/release-extras/VideoResearchUnit demos/clip/"
	cp release-extras/README-demo-clip.txt "build/release-extras/VideoResearchUnit demos/README.txt"
	cd build/release-extras && zip -q -X -r ../../$(RELEASE_EXTRAS_ZIP) "VideoResearchUnit demos"

.PHONY: test bench release-extras tsan
