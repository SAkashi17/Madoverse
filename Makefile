PYTHON ?= python3
CXX ?= g++
ROOT := $(abspath .)
LOCAL := $(ROOT)/local
PKG_CONFIG_PATH := $(LOCAL)/lib/pkgconfig:$(LOCAL)/usr/lib/x86_64-linux-gnu/pkgconfig:$(PKG_CONFIG_PATH)
export PKG_CONFIG_PATH
export LD_LIBRARY_PATH := $(LOCAL)/lib:$(LOCAL)/usr/lib/x86_64-linux-gnu:$(LD_LIBRARY_PATH)
ifneq ($(wildcard $(LOCAL)/env.sh),)
export CPATH := $(LOCAL)/sysroot/usr/include:$(LOCAL)/sysroot/usr/include/x86_64-linux-gnu:$(CPATH)
export LIBRARY_PATH := $(LOCAL)/sysroot/usr/lib/x86_64-linux-gnu:$(LOCAL)/sysroot/usr/lib:$(LIBRARY_PATH)
export LD_LIBRARY_PATH := $(LOCAL)/sysroot/usr/lib/x86_64-linux-gnu:$(LOCAL)/sysroot/usr/lib:$(LD_LIBRARY_PATH)
endif
CXXFLAGS ?= -O2 -g
CXXFLAGS += -std=c++17 -Wall -Wextra -Wpedantic -pthread
CPPFLAGS += -Iinclude -DPORTAL_RESOURCE_ROOT='"$(ROOT)"'
NATIVE_FLAGS = $(shell pkg-config --cflags opencv4 egl gl 2>/dev/null)
NATIVE_LIBS = $(shell pkg-config --libs opencv4 egl gl 2>/dev/null)
FFMPEG_FLAGS = $(shell pkg-config --cflags libavformat libavcodec libavutil libswscale libswresample 2>/dev/null)
FFMPEG_LIBS = $(shell pkg-config --libs libavformat libavcodec libavutil libswscale libswresample 2>/dev/null)

MINIAUDIO_LIBS = build/miniaudio.o -ldl -lm
LOCAL_RPATH = -Wl,-rpath,$(LOCAL)/sysroot/usr/lib/x86_64-linux-gnu -Wl,-rpath,$(LOCAL)/sysroot/usr/lib
TRACKING_SRC = src/tracking/tracking.cpp src/tracking/replay.cpp src/tracking/pose.cpp src/tracking/camera.cpp src/tracking/landmark_flow.cpp
TRACKING_HEADERS = include/portal/tracking.hpp include/portal/landmark_flow.hpp src/tracking/latest_slot.hpp src/tracking/detector_input.hpp
STREAM_SRC = src/stream/publisher.cpp src/stream/http.cpp
APP_SRC = src/main.cpp src/geometry/geometry.cpp src/geometry/config.cpp $(TRACKING_SRC) src/render/renderer.cpp $(STREAM_SRC)

.PHONY: all help test core-test native-test stream-test render-test integration doctor smoke-gl reference-build verify clean check-native madoverse-test

all: build/portal build/portal-calibrate build/portal-capture build/madoverse-window build/madoverse-calibrate build/madoverse-import build/madoverse-eye-tune

help:
	@echo 'all              Build the C++17 EGL applications'
	@echo 'madoverse-test   Madoverse geometry tests and the madoverse-window entry point (software EGL, no camera)'
	@echo 'test             Run camera/GPU-independent configuration and geometry checks'
	@echo 'native-test      Run configuration, synthetic tracking and HTTP tests'
	@echo 'integration      Render and deliver 1/2/3/4 surfaces with software EGL'
	@echo 'doctor           Check C++17, OpenCV 4.6, EGL and GL development tools'
	@echo 'smoke-gl         Render a pixel with software EGL + GLSL 3.3 + RGBA32F FBO'
	@echo 'reference-build  Build both archived C++ prototypes'
	@echo 'capture-test     Check calibration image acquisition without opening a camera'
	@echo 'camera-prepare-test  Check explicit approximate setup using synthetic intrinsics'
	@echo 'verify           Run all environment checks'

build:
	mkdir -p build

check-native:
	@test "$$(pkg-config --modversion opencv4)" = 4.6.0 || { echo 'OpenCV 4.6.0 development files required; see docs/native-dependencies.md' >&2; exit 1; }
	@pkg-config --exists egl gl

build/portal: $(APP_SRC) $(wildcard include/portal/*.hpp) src/stream/timing.hpp $(TRACKING_HEADERS) | build check-native
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(NATIVE_FLAGS) $(APP_SRC) -o $@ $(LOCAL_RPATH) $(NATIVE_LIBS)

# cgltf 1.15, vendored (third_party/cgltf): one C translation unit.
build/cgltf.o: src/madoverse/cgltf_impl.c third_party/cgltf/cgltf.h | build
	$(CC) -O2 -std=c99 -w -Ithird_party/cgltf -c src/madoverse/cgltf_impl.c -o $@

# miniaudio 0.11.21, vendored (third_party/miniaudio): one C translation unit.
build/miniaudio.o: src/madoverse/miniaudio_impl.c third_party/miniaudio/miniaudio.h | build
	$(CC) -O2 -std=c99 -D_GNU_SOURCE -w -Ithird_party/miniaudio -c src/madoverse/miniaudio_impl.c -o $@

MADOVERSE_SCENE_SRC = src/madoverse/json.cpp src/madoverse/pack.cpp src/madoverse/motion.cpp src/madoverse/sound.cpp src/madoverse/scene.cpp src/madoverse/scene_gl.cpp src/madoverse/viewpoint.cpp
MADOVERSE_GEOMETRY_SRC = src/madoverse/geometry.cpp src/madoverse/screens.cpp src/madoverse/diagnostics.cpp src/geometry/geometry.cpp src/geometry/config.cpp
MADOVERSE_HEADERS = $(wildcard include/madoverse/*.hpp) include/portal/geometry.hpp
MADOVERSE_WINDOW_SRC = src/madoverse/window_main.cpp src/madoverse/gl_probe.cpp src/madoverse/window_app.cpp src/madoverse/raster.cpp \
	src/madoverse/frameset.cpp src/madoverse/http.cpp src/madoverse/runtime.cpp src/madoverse/tracking.cpp \
	src/madoverse/media_time.cpp src/madoverse/video.cpp src/madoverse/playback.cpp src/madoverse/audio.cpp src/madoverse/audio_output.cpp \
	$(MADOVERSE_SCENE_SRC) src/madoverse/preview.cpp src/madoverse/studio_relay.cpp $(MADOVERSE_GEOMETRY_SRC) $(TRACKING_SRC)
build/madoverse-window: $(MADOVERSE_WINDOW_SRC) $(MADOVERSE_HEADERS) $(TRACKING_HEADERS) src/madoverse/scene_gl.hpp build/miniaudio.o build/cgltf.o | build check-native
	$(CXX) $(CPPFLAGS) -Ithird_party/miniaudio -Ithird_party/cgltf $(CXXFLAGS) $(NATIVE_FLAGS) $(FFMPEG_FLAGS) $(MADOVERSE_WINDOW_SRC) -o $@ $(LOCAL_RPATH) $(NATIVE_LIBS) $(FFMPEG_LIBS) $(MINIAUDIO_LIBS) build/cgltf.o

build/madoverse-geometry-test: tests/madoverse_geometry_test.cpp $(MADOVERSE_GEOMETRY_SRC) $(MADOVERSE_HEADERS) | build check-native
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(NATIVE_FLAGS) tests/madoverse_geometry_test.cpp $(MADOVERSE_GEOMETRY_SRC) -o $@ $(LOCAL_RPATH) $(NATIVE_LIBS)

MADOVERSE_TRACKING_SRC = src/madoverse/tracking.cpp src/madoverse/stereo.cpp src/madoverse/viewpoint.cpp $(MADOVERSE_GEOMETRY_SRC) $(TRACKING_SRC) src/calibration.cpp
build/madoverse-calibrate: src/madoverse/calibrate_main.cpp $(MADOVERSE_TRACKING_SRC) $(MADOVERSE_HEADERS) $(TRACKING_HEADERS) include/portal/calibration.hpp | build check-native
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(NATIVE_FLAGS) -DPORTAL_CALIBRATION_NO_MAIN src/madoverse/calibrate_main.cpp $(MADOVERSE_TRACKING_SRC) -o $@ $(LOCAL_RPATH) $(NATIVE_LIBS)

build/madoverse-eye-tune: src/madoverse/eye_tune_main.cpp $(MADOVERSE_TRACKING_SRC) $(MADOVERSE_HEADERS) $(TRACKING_HEADERS) include/portal/calibration.hpp | build check-native
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(NATIVE_FLAGS) -DPORTAL_CALIBRATION_NO_MAIN src/madoverse/eye_tune_main.cpp $(MADOVERSE_TRACKING_SRC) -o $@ $(LOCAL_RPATH) $(NATIVE_LIBS)

build/madoverse-tracking-test: tests/madoverse_tracking_test.cpp $(MADOVERSE_TRACKING_SRC) $(MADOVERSE_HEADERS) $(TRACKING_HEADERS) include/portal/calibration.hpp | build check-native
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(NATIVE_FLAGS) -DPORTAL_CALIBRATION_NO_MAIN tests/madoverse_tracking_test.cpp $(MADOVERSE_TRACKING_SRC) -o $@ $(LOCAL_RPATH) $(NATIVE_LIBS)

MADOVERSE_FRAMESET_SRC = src/madoverse/frameset.cpp
build/madoverse-frameset-test: tests/madoverse_frameset_test.cpp $(MADOVERSE_FRAMESET_SRC) $(MADOVERSE_HEADERS) | build check-native
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(NATIVE_FLAGS) tests/madoverse_frameset_test.cpp $(MADOVERSE_FRAMESET_SRC) src/madoverse/tracking.cpp $(MADOVERSE_GEOMETRY_SRC) $(TRACKING_SRC) -o $@ $(LOCAL_RPATH) $(NATIVE_LIBS)

MADOVERSE_RENDER_SRC = src/madoverse/raster.cpp src/madoverse/runtime.cpp src/madoverse/tracking.cpp $(MADOVERSE_GEOMETRY_SRC) $(TRACKING_SRC)
MADOVERSE_RENDER_ALL = tests/madoverse_render_test.cpp tests/media_fixture.cpp $(MADOVERSE_RENDER_SRC) $(MADOVERSE_SCENE_SRC) src/madoverse/video.cpp src/madoverse/media_time.cpp
build/madoverse-render-test: $(MADOVERSE_RENDER_ALL) tests/media_fixture.hpp src/madoverse/scene_gl.hpp $(MADOVERSE_HEADERS) build/cgltf.o | build check-native
	$(CXX) $(CPPFLAGS) -Ithird_party/cgltf $(CXXFLAGS) $(NATIVE_FLAGS) $(FFMPEG_FLAGS) $(MADOVERSE_RENDER_ALL) build/cgltf.o -o $@ $(LOCAL_RPATH) $(NATIVE_LIBS) $(FFMPEG_LIBS)

MADOVERSE_AUDIO_SRC = src/madoverse/audio.cpp src/madoverse/audio_output.cpp
MADOVERSE_MEDIA_SRC = src/madoverse/media_time.cpp src/madoverse/video.cpp src/madoverse/playback.cpp $(MADOVERSE_AUDIO_SRC) src/madoverse/http.cpp
# Playback mixes sound.json (M10), which reads motion.json for the wind: the pack sources come along.
MADOVERSE_PLAYBACK_SRC = $(sort $(MADOVERSE_MEDIA_SRC) $(MADOVERSE_PACK_SRC))
build/madoverse-media-test: tests/madoverse_media_test.cpp tests/media_fixture.cpp tests/media_fixture.hpp $(MADOVERSE_PLAYBACK_SRC) $(MADOVERSE_HEADERS) build/miniaudio.o build/cgltf.o | build check-native
	$(CXX) $(CPPFLAGS) -Ithird_party/miniaudio -Ithird_party/cgltf $(CXXFLAGS) $(NATIVE_FLAGS) $(FFMPEG_FLAGS) tests/madoverse_media_test.cpp tests/media_fixture.cpp $(MADOVERSE_PLAYBACK_SRC) build/cgltf.o -o $@ $(LOCAL_RPATH) $(NATIVE_LIBS) $(FFMPEG_LIBS) $(MINIAUDIO_LIBS)
# Sound from several sources and the element rules (M10, T57 rules, T58).
build/madoverse-sound-test: tests/madoverse_sound_test.cpp src/madoverse/scene_elements.cpp src/madoverse/segmentation.cpp src/madoverse/sound_library.cpp $(MADOVERSE_PLAYBACK_SRC) $(MADOVERSE_HEADERS) build/miniaudio.o build/cgltf.o | build check-native
	$(CXX) $(CPPFLAGS) -Ithird_party/miniaudio -Ithird_party/cgltf $(CXXFLAGS) $(NATIVE_FLAGS) $(FFMPEG_FLAGS) tests/madoverse_sound_test.cpp src/madoverse/scene_elements.cpp src/madoverse/segmentation.cpp src/madoverse/sound_library.cpp $(MADOVERSE_PLAYBACK_SRC) build/cgltf.o -o $@ $(LOCAL_RPATH) $(NATIVE_LIBS) $(FFMPEG_LIBS) $(MINIAUDIO_LIBS)
build/madoverse-audio-test: tests/madoverse_audio_test.cpp tests/media_fixture.cpp tests/media_fixture.hpp $(MADOVERSE_AUDIO_SRC) src/madoverse/media_time.cpp $(MADOVERSE_HEADERS) build/miniaudio.o | build
	$(CXX) $(CPPFLAGS) -Ithird_party/miniaudio $(CXXFLAGS) $(FFMPEG_FLAGS) tests/madoverse_audio_test.cpp tests/media_fixture.cpp $(MADOVERSE_AUDIO_SRC) src/madoverse/media_time.cpp -o $@ $(FFMPEG_LIBS) $(MINIAUDIO_LIBS)

build/madoverse-make-media: tests/make_media_main.cpp tests/media_fixture.cpp tests/media_fixture.hpp | build
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(FFMPEG_FLAGS) tests/make_media_main.cpp tests/media_fixture.cpp -o $@ $(FFMPEG_LIBS)

MADOVERSE_PACK_SRC = src/madoverse/json.cpp src/madoverse/pack.cpp src/madoverse/motion.cpp src/madoverse/sound.cpp src/madoverse/video.cpp src/madoverse/media_time.cpp $(MADOVERSE_GEOMETRY_SRC)
build/madoverse-make-window-lab: src/madoverse/window_lab_main.cpp src/madoverse/sound_library.cpp src/madoverse/http.cpp $(MADOVERSE_PACK_SRC) $(MADOVERSE_HEADERS) build/cgltf.o | build check-native
	$(CXX) $(CPPFLAGS) -Ithird_party/cgltf $(CXXFLAGS) $(NATIVE_FLAGS) $(FFMPEG_FLAGS) src/madoverse/window_lab_main.cpp src/madoverse/sound_library.cpp src/madoverse/http.cpp $(MADOVERSE_PACK_SRC) build/cgltf.o -o $@ $(LOCAL_RPATH) $(NATIVE_LIBS) $(FFMPEG_LIBS)

# The synthesized starter sound library (M10, SPEC 5.9): madoverse-make-sounds DIR.
# The peeking-mode prototype (SPEC 20.2): a procedural miniature island town behind surface A.
build/madoverse-make-miniature: src/madoverse/miniature_main.cpp src/madoverse/http.cpp $(MADOVERSE_PACK_SRC) $(MADOVERSE_HEADERS) build/cgltf.o | build check-native
	$(CXX) $(CPPFLAGS) -Ithird_party/cgltf $(CXXFLAGS) $(NATIVE_FLAGS) $(FFMPEG_FLAGS) src/madoverse/miniature_main.cpp src/madoverse/http.cpp $(MADOVERSE_PACK_SRC) build/cgltf.o -o $@ $(LOCAL_RPATH) $(NATIVE_LIBS) $(FFMPEG_LIBS)

build/madoverse-make-sounds: src/madoverse/sound_library_main.cpp src/madoverse/sound_library.cpp src/madoverse/http.cpp $(MADOVERSE_PACK_SRC) $(MADOVERSE_HEADERS) build/cgltf.o | build check-native
	$(CXX) $(CPPFLAGS) -Ithird_party/cgltf $(CXXFLAGS) $(NATIVE_FLAGS) $(FFMPEG_FLAGS) src/madoverse/sound_library_main.cpp src/madoverse/sound_library.cpp src/madoverse/http.cpp $(MADOVERSE_PACK_SRC) build/cgltf.o -o $@ $(LOCAL_RPATH) $(NATIVE_LIBS) $(FFMPEG_LIBS)

build/madoverse-pack-test: tests/madoverse_pack_test.cpp tests/media_fixture.cpp tests/media_fixture.hpp $(MADOVERSE_PACK_SRC) src/madoverse/scene.cpp $(MADOVERSE_HEADERS) build/cgltf.o | build check-native
	$(CXX) $(CPPFLAGS) -Ithird_party/cgltf $(CXXFLAGS) $(NATIVE_FLAGS) $(FFMPEG_FLAGS) tests/madoverse_pack_test.cpp tests/media_fixture.cpp $(MADOVERSE_PACK_SRC) src/madoverse/scene.cpp build/cgltf.o -o $@ $(LOCAL_RPATH) $(NATIVE_LIBS) $(FFMPEG_LIBS)

MADOVERSE_IMPORT_SRC = src/madoverse/import_media.cpp src/madoverse/normalize.cpp src/madoverse/reconstruct.cpp src/madoverse/segmentation.cpp src/madoverse/scene_elements.cpp src/madoverse/sound_library.cpp src/madoverse/coverage.cpp \
	src/madoverse/audio.cpp src/madoverse/http.cpp $(MADOVERSE_PACK_SRC)
build/madoverse-import: src/madoverse/import_main.cpp $(MADOVERSE_IMPORT_SRC) $(MADOVERSE_HEADERS) build/cgltf.o | build check-native
	$(CXX) $(CPPFLAGS) -Ithird_party/cgltf $(CXXFLAGS) $(NATIVE_FLAGS) $(FFMPEG_FLAGS) src/madoverse/import_main.cpp $(MADOVERSE_IMPORT_SRC) build/cgltf.o -o $@ $(LOCAL_RPATH) $(NATIVE_LIBS) $(FFMPEG_LIBS)

build/madoverse-import-test: tests/madoverse_import_test.cpp tests/import_fixture.cpp tests/import_fixture.hpp $(MADOVERSE_IMPORT_SRC) $(MADOVERSE_HEADERS) build/cgltf.o | build check-native
	$(CXX) $(CPPFLAGS) -Ithird_party/cgltf $(CXXFLAGS) $(NATIVE_FLAGS) $(FFMPEG_FLAGS) tests/madoverse_import_test.cpp tests/import_fixture.cpp $(MADOVERSE_IMPORT_SRC) build/cgltf.o -o $@ $(LOCAL_RPATH) $(NATIVE_LIBS) $(FFMPEG_LIBS)

build/madoverse-make-import-media: tests/make_import_media_main.cpp tests/import_fixture.cpp tests/import_fixture.hpp | build check-native
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(NATIVE_FLAGS) $(FFMPEG_FLAGS) tests/make_import_media_main.cpp tests/import_fixture.cpp -o $@ $(LOCAL_RPATH) $(NATIVE_LIBS) $(FFMPEG_LIBS)

MADOVERSE_SCENE_TEST_ALL = tests/madoverse_scene_test.cpp tests/media_fixture.cpp $(MADOVERSE_RENDER_SRC) $(MADOVERSE_SCENE_SRC) src/madoverse/video.cpp src/madoverse/media_time.cpp
build/madoverse-scene-test: $(MADOVERSE_SCENE_TEST_ALL) tests/media_fixture.hpp src/madoverse/scene_gl.hpp $(MADOVERSE_HEADERS) build/cgltf.o | build check-native
	$(CXX) $(CPPFLAGS) -Ithird_party/cgltf $(CXXFLAGS) $(NATIVE_FLAGS) $(FFMPEG_FLAGS) $(MADOVERSE_SCENE_TEST_ALL) build/cgltf.o -o $@ $(LOCAL_RPATH) $(NATIVE_LIBS) $(FFMPEG_LIBS)

.PHONY: window-lab
window-lab: build/madoverse-make-window-lab
	./build/madoverse-make-window-lab build/library all

madoverse-test: build/madoverse-import-test build/madoverse-import build/madoverse-make-import-media build/madoverse-scene-test build/madoverse-pack-test build/madoverse-make-window-lab build/madoverse-make-media build/madoverse-window build/madoverse-geometry-test build/madoverse-calibrate build/madoverse-tracking-test build/madoverse-eye-tune build/madoverse-frameset-test build/madoverse-render-test build/madoverse-media-test build/madoverse-audio-test build/madoverse-sound-test build/madoverse-make-sounds build/madoverse-make-miniature
	./build/madoverse-geometry-test
	./build/madoverse-tracking-test
	./build/madoverse-frameset-test
	./build/madoverse-media-test
	./build/madoverse-audio-test
	./build/madoverse-sound-test
	./build/madoverse-pack-test
	LIBGL_ALWAYS_SOFTWARE=1 MESA_SHADER_CACHE_DISABLE=true ./build/madoverse-render-test
	LIBGL_ALWAYS_SOFTWARE=1 MESA_SHADER_CACHE_DISABLE=true ./build/madoverse-scene-test
	node tests/madoverse_view_client_test.js
	node tests/madoverse_control_client_test.js
	$(PYTHON) tests/madoverse_window_app_check.py
	$(PYTHON) tests/madoverse_media_app_check.py
	$(PYTHON) tests/madoverse_scene_app_check.py
	$(PYTHON) tests/madoverse_window_check.py
	$(PYTHON) tests/madoverse_viewpoint_check.py
	$(PYTHON) tests/madoverse_motion_check.py
	$(PYTHON) tests/madoverse_sound_check.py
	$(PYTHON) tests/madoverse_miniature_check.py
	$(PYTHON) tests/madoverse_operations_check.py
	$(PYTHON) tests/madoverse_launcher_check.py
	./build/madoverse-import-test
	node tests/madoverse_import_client_test.js
	$(PYTHON) tests/madoverse_studio_check.py
	$(PYTHON) tests/madoverse_studio_relay_check.py

# Studio (M6): a Python 3.12 virtual environment of its own; the Studio needs the standard library
# only, so no pip is required (python3-venv without ensurepip works).
.PHONY: studio-venv
studio-venv:
	$(PYTHON) -m venv --without-pip local/studio-venv
	local/studio-venv/bin/python -c "import sys; assert sys.version_info >= (3, 12), sys.version"

CALIBRATION_SRC = src/calibration.cpp src/geometry/geometry.cpp src/tracking/pose.cpp src/tracking/tracking.cpp
build/portal-calibrate: $(CALIBRATION_SRC) $(wildcard include/portal/*.hpp) src/tracking/latest_slot.hpp | build check-native
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(NATIVE_FLAGS) $(CALIBRATION_SRC) -o $@ $(LOCAL_RPATH) $(NATIVE_LIBS)

build/portal-capture: src/capture.cpp $(TRACKING_SRC) src/geometry/geometry.cpp $(wildcard include/portal/*.hpp) $(TRACKING_HEADERS) | build check-native
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(NATIVE_FLAGS) src/capture.cpp $(TRACKING_SRC) src/geometry/geometry.cpp -o $@ $(LOCAL_RPATH) $(NATIVE_LIBS)

.PHONY: capture-test
capture-test: build/portal-capture
	$(PYTHON) scripts/test_capture.py

.PHONY: camera-prepare-test
camera-prepare-test: build/portal-calibrate build/portal
	$(PYTHON) scripts/test_camera_prepare.py

build/calibration-test: $(CALIBRATION_SRC) tests/calibration_test.cpp $(wildcard include/portal/*.hpp) src/tracking/latest_slot.hpp | build check-native
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(NATIVE_FLAGS) -DPORTAL_CALIBRATION_NO_MAIN $(CALIBRATION_SRC) tests/calibration_test.cpp -o $@ $(LOCAL_RPATH) $(NATIVE_LIBS)

build/geometry-test: src/geometry/geometry.cpp tests/geometry_test.cpp include/portal/geometry.hpp | build
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) src/geometry/geometry.cpp tests/geometry_test.cpp -o $@

build/latest-slot-test: tests/latest_slot_test.cpp src/tracking/latest_slot.hpp | build
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) tests/latest_slot_test.cpp -o $@

core-test: build/geometry-test build/latest-slot-test
	./build/geometry-test
	./build/latest-slot-test

test: core-test
	$(PYTHON) -m unittest discover -s tests -v

build/config-test: src/geometry/geometry.cpp src/geometry/config.cpp tests/geometry_test.cpp include/portal/geometry.hpp | build check-native
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(NATIVE_FLAGS) -DPORTAL_TEST_CONFIG src/geometry/geometry.cpp src/geometry/config.cpp tests/geometry_test.cpp -o $@ $(LOCAL_RPATH) $(NATIVE_LIBS)

build/tracking-test: $(TRACKING_SRC) src/geometry/geometry.cpp tests/tracking_test.cpp $(TRACKING_HEADERS) | build check-native
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(NATIVE_FLAGS) $(TRACKING_SRC) src/geometry/geometry.cpp tests/tracking_test.cpp -o $@ $(LOCAL_RPATH) $(NATIVE_LIBS)

build/stream-test: $(STREAM_SRC) tests/stream_test.cpp include/portal/stream.hpp src/stream/timing.hpp | build check-native
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(NATIVE_FLAGS) $(STREAM_SRC) tests/stream_test.cpp -o $@ $(LOCAL_RPATH) $(NATIVE_LIBS)

native-test: build/config-test build/tracking-test build/stream-test build/calibration-test
	./build/config-test
	./build/tracking-test
	./build/stream-test
	./build/calibration-test

stream-test: build/stream-test
	$(PYTHON) scripts/test_stream.py

build/render-checks: src/geometry/geometry.cpp src/render/renderer.cpp src/tracking/tracking.cpp tests/render_checks.cpp include/portal/geometry.hpp include/portal/renderer.hpp include/portal/tracking.hpp | build check-native
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(NATIVE_FLAGS) src/geometry/geometry.cpp src/render/renderer.cpp src/tracking/tracking.cpp tests/render_checks.cpp -o $@ $(LOCAL_RPATH) $(NATIVE_LIBS)

render-test: build/render-checks
	MESA_SHADER_CACHE_DISABLE=true $(PYTHON) tests/render_checks.py --software

integration: build/portal
	LIBGL_ALWAYS_SOFTWARE=1 MESA_SHADER_CACHE_DISABLE=true $(PYTHON) scripts/validate_app.py

MODEL_PATH ?= $(ROOT)/local/models/face_detection_yunet_2022mar.onnx
build/model-check: tests/model_check.cpp $(TRACKING_HEADERS) | build check-native
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(NATIVE_FLAGS) tests/model_check.cpp -o $@ $(LOCAL_RPATH) $(NATIVE_LIBS)

.PHONY: model-test
model-test: build/model-check
	@test -f "$(MODEL_PATH)" || { echo 'Actual YuNet model absent: see docs/model-manifest.md; this is a failed check, not a pass/skip.' >&2; exit 1; }
	@printf '%s  %s\n' '50ef07f702a31741ca46a4c0d947773b64143b9362780237bf0d427d6c79bab7' "$(MODEL_PATH)" | sha256sum --check --status
	./build/model-check "$(MODEL_PATH)"

doctor:
	$(PYTHON) scripts/check_environment.py --require-dev --output artifacts/environment.json

smoke-gl:
	$(PYTHON) scripts/gl_smoke.py --software --output artifacts/gl-smoke.json

reference-build:
	$(MAKE) -C reference/path_tracing_demo
	$(MAKE) -C reference/portal_path_tracing

verify: test doctor smoke-gl reference-build native-test render-test stream-test integration capture-test camera-prepare-test madoverse-test

clean:
	rm -rf build
	$(MAKE) -C reference/path_tracing_demo clean
	$(MAKE) -C reference/portal_path_tracing clean

