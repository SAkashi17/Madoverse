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
UNAME_S := $(shell uname -s)
ifeq ($(UNAME_S),Darwin)
# macOS (docs/madoverse/macos-port.md): Homebrew's OpenCV and FFmpeg (the arm64 prefix first),
# CGL instead of EGL, AVFoundation instead of V4L2. OpenCV is whatever Homebrew ships (opencv4 or opencv5).
HOMEBREW ?= $(firstword $(wildcard /opt/homebrew) $(shell brew --prefix 2>/dev/null))
# The browser-side tests: Homebrew's node when the shell's PATH does not have it.
NODE ?= $(or $(shell command -v node 2>/dev/null),$(wildcard $(HOMEBREW)/bin/node),node)
PKG_CONFIG ?= $(firstword $(wildcard $(HOMEBREW)/bin/pkg-config) pkg-config)
OPENCV_PC := $(shell $(PKG_CONFIG) --exists opencv4 2>/dev/null && echo opencv4 || echo opencv5)
# -isystem: Homebrew's OpenCV headers are not -Wpedantic clean.
NATIVE_FLAGS = $(patsubst -I%,-isystem %,$(shell $(PKG_CONFIG) --cflags $(OPENCV_PC) 2>/dev/null))
APPLE_FRAMEWORKS = -framework OpenGL -framework AppKit -framework AVFoundation -framework CoreMedia -framework CoreVideo \
	-framework Foundation -framework IOKit -framework CoreFoundation -framework QuartzCore -framework CoreImage -framework ImageIO -framework CoreGraphics
# An embedded Info.plist with the camera usage text: macOS asks the binary itself for camera access
# when it is the responsible process (a launchd agent); from Terminal it asks for Terminal.
APPLE_INFO_PLIST = -Wl,-sectcreate,__TEXT,__info_plist,config/macos/Info.plist
NATIVE_LIBS = $(shell $(PKG_CONFIG) --libs $(OPENCV_PC) 2>/dev/null) $(APPLE_FRAMEWORKS) $(APPLE_INFO_PLIST)
MINIAUDIO_LIBS = build/miniaudio.o -lm -framework CoreAudio -framework AudioToolbox -framework CoreFoundation
LOCAL_RPATH =
SHA256SUM = shasum -a 256
# FaceDetectorYN of OpenCV 4.8+ reads only YuNet 2023mar (include/portal/yunet_model.hpp).
YUNET_FILE = face_detection_yunet_2023mar.onnx
YUNET_SHA256 = 8f2383e4dd3cfbb4553ea8718107fc0423210dc964f9f4280604804ed2552fa4
# Apple's software renderer is too slow for the realtime checks: the GPU (still not a hardware pass, SPEC 0.5).
GL_TEST_ENV = MESA_SHADER_CACHE_DISABLE=true
else
PKG_CONFIG ?= pkg-config
OPENCV_PC := opencv4
NATIVE_FLAGS = $(shell $(PKG_CONFIG) --cflags opencv4 egl gl 2>/dev/null)
NATIVE_LIBS = $(shell $(PKG_CONFIG) --libs opencv4 egl gl 2>/dev/null)
MINIAUDIO_LIBS = build/miniaudio.o -ldl -lm
LOCAL_RPATH = -Wl,-rpath,$(LOCAL)/sysroot/usr/lib/x86_64-linux-gnu -Wl,-rpath,$(LOCAL)/sysroot/usr/lib
SHA256SUM = sha256sum
YUNET_FILE = face_detection_yunet_2022mar.onnx
YUNET_SHA256 = 50ef07f702a31741ca46a4c0d947773b64143b9362780237bf0d427d6c79bab7
GL_TEST_ENV = LIBGL_ALWAYS_SOFTWARE=1 MESA_SHADER_CACHE_DISABLE=true
endif
NODE ?= node
FFMPEG_FLAGS = $(shell $(PKG_CONFIG) --cflags libavformat libavcodec libavutil libswscale libswresample 2>/dev/null)
FFMPEG_LIBS = $(shell $(PKG_CONFIG) --libs libavformat libavcodec libavutil libswscale libswresample 2>/dev/null)
# OpenSSL for the phone listener's TLS 1.3 (M14, the user's decision of 2026-10-23, docs/dependencies.md):
# Homebrew's openssl@4 on macOS, libssl-dev on Ubuntu. Without it the Window builds with
# phone_tls_stub.cpp and the stereo mode's listener stays closed (tls_unavailable).
# (GNU make 3.81's $(shell) does not see exported variables: the search path is passed explicitly.)
OPENSSL_PC_PATH := $(if $(HOMEBREW),$(HOMEBREW)/opt/openssl@4/lib/pkgconfig:$(HOMEBREW)/opt/openssl@3/lib/pkgconfig:)$(PKG_CONFIG_PATH)
OPENSSL_PC = PKG_CONFIG_PATH="$(OPENSSL_PC_PATH)" $(PKG_CONFIG)
HAVE_OPENSSL := $(shell $(OPENSSL_PC) --exists openssl 2>/dev/null && echo yes)
ifeq ($(HAVE_OPENSSL),yes)
OPENSSL_FLAGS = $(patsubst -I%,-isystem %,$(shell $(OPENSSL_PC) --cflags openssl 2>/dev/null))
OPENSSL_LIBS = $(shell $(OPENSSL_PC) --libs openssl 2>/dev/null)
PHONE_TLS_SRC = src/madoverse/phone_tls.cpp
else
PHONE_TLS_SRC = src/madoverse/phone_tls_stub.cpp
endif
# The stereo mode's phone (M14): its eye from the marker corners, the listener, TLS.
MADOVERSE_PHONE_SRC = src/madoverse/phone_eye.cpp src/madoverse/phone_gateway.cpp src/madoverse/marker_pose.cpp src/madoverse/screen_markers.cpp $(PHONE_TLS_SRC)

TRACKING_SRC = src/tracking/tracking.cpp src/tracking/replay.cpp src/tracking/pose.cpp src/tracking/camera.cpp src/tracking/landmark_flow.cpp src/tracking/face_landmarker.cpp src/tracking/face_mesh.cpp src/tracking/hand_tracker.cpp
ifeq ($(UNAME_S),Darwin)
# The AVFoundation capture (Objective-C++, ARC): one object, linked wherever camera.cpp is.
TRACKING_SRC += build/camera_avfoundation.o
endif
TRACKING_HEADERS = include/portal/tracking.hpp include/portal/yunet_model.hpp include/portal/landmark_flow.hpp include/portal/face_landmarker.hpp include/portal/face_mesh.hpp include/portal/hand_tracker.hpp src/tracking/latest_slot.hpp src/tracking/detector_input.hpp
STREAM_SRC = src/stream/publisher.cpp src/stream/http.cpp
APP_SRC = src/main.cpp src/geometry/geometry.cpp src/geometry/config.cpp $(TRACKING_SRC) src/render/renderer.cpp $(STREAM_SRC)

.PHONY: all help test core-test native-test stream-test render-test integration doctor smoke-gl reference-build verify clean check-native madoverse-test face-mesh-test app install-app

ifeq ($(UNAME_S),Darwin)
# The predecessor app (build/portal, the frozen path tracer) is not ported to macOS.
all: build/portal-calibrate build/portal-capture build/madoverse-window build/madoverse-calibrate build/madoverse-import build/madoverse-eye-tune build/madoverse-make-sounds build/madoverse-make-miniature build/madoverse-make-window-lab build/madoverse-lid-angle build/madoverse-video-track build/madoverse-render-landscape

# Madoverse.app's icon (docs/madoverse/ui-design-brief.md 7.5): drawn by a small tool without a
# window (Core Graphics, Core Text), then macOS's iconutil.
build/madoverse-make-icon: src/madoverse/make_icon_main.mm | build
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -fobjc-arc src/madoverse/make_icon_main.mm -o $@ -framework AppKit -framework CoreText -framework CoreGraphics -framework ImageIO

build/AppIcon.icns: build/madoverse-make-icon
	rm -rf build/AppIcon.iconset
	./build/madoverse-make-icon build/AppIcon.iconset
	iconutil -c icns -o $@ build/AppIcon.iconset

# The lid (hinge) angle sensor, read-only (docs/madoverse/macos-port.md, chapter 5).
build/madoverse-lid-angle: src/madoverse/lid_angle_main.cpp src/madoverse/lid_angle.cpp include/madoverse/lid_angle.hpp | build
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) src/madoverse/lid_angle_main.cpp src/madoverse/lid_angle.cpp -o $@ -framework IOKit -framework CoreFoundation
else
all: build/portal build/portal-calibrate build/portal-capture build/madoverse-window build/madoverse-calibrate build/madoverse-import build/madoverse-eye-tune
endif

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

ifeq ($(UNAME_S),Darwin)
check-native:
	@$(PKG_CONFIG) --exists $(OPENCV_PC) || { echo 'Homebrew opencv required (brew install opencv pkgconf); see docs/madoverse/macos-port.md' >&2; exit 1; }
	@$(PKG_CONFIG) --exists libavformat libavcodec libavutil libswscale libswresample || { echo 'Homebrew ffmpeg required' >&2; exit 1; }

# The Window's own full-screen display (--present, AppKit + CGL).
build/display_presenter_macos.o: src/madoverse/display_presenter_macos.mm include/madoverse/display_presenter.hpp include/madoverse/window_app.hpp include/madoverse/app_ui_macos.h | build
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -fobjc-arc $(NATIVE_FLAGS) -c src/madoverse/display_presenter_macos.mm -o $@

# The app's own controls (docs/madoverse/app-ui.md): menu bar item, library and import window, control strip.
build/app_ui_macos.o: src/madoverse/app_ui_macos.mm include/madoverse/app_ui_macos.h include/madoverse/app_ui_shared_macos.h include/madoverse/app_theme_macos.h include/madoverse/app_strip.hpp include/madoverse/window_app.hpp | build
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -fobjc-arc $(NATIVE_FLAGS) -c src/madoverse/app_ui_macos.mm -o $@

# The depth library (ui-design-brief.md 4.7), the library window's second view.
build/library_depth_macos.o: src/madoverse/library_depth_macos.mm include/madoverse/app_ui_shared_macos.h include/madoverse/app_theme_macos.h include/madoverse/app_strip.hpp | build
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -fobjc-arc $(NATIVE_FLAGS) -c src/madoverse/library_depth_macos.mm -o $@

# The globe (ui-design-brief.md 6 C), the library window's third view, and the scene panel's place picker.
build/library_globe_macos.o: src/madoverse/library_globe_macos.mm include/madoverse/app_ui_shared_macos.h include/madoverse/app_theme_macos.h include/madoverse/globe.hpp | build
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -fobjc-arc $(NATIVE_FLAGS) -c src/madoverse/library_globe_macos.mm -o $@

# The library and import window (ui-design-brief.md 4.6, 4.8).
build/library_window_macos.o: src/madoverse/library_window_macos.mm include/madoverse/app_ui_shared_macos.h include/madoverse/app_theme_macos.h include/madoverse/app_strip.hpp include/madoverse/globe.hpp | build
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -fobjc-arc $(NATIVE_FLAGS) -c src/madoverse/library_window_macos.mm -o $@

build/camera_avfoundation.o: src/tracking/camera_avfoundation.mm src/tracking/camera_avfoundation.hpp include/portal/tracking.hpp | build check-native
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -fobjc-arc $(NATIVE_FLAGS) -c src/tracking/camera_avfoundation.mm -o $@
else
check-native:
	@test "$$($(PKG_CONFIG) --modversion opencv4)" = 4.6.0 || { echo 'OpenCV 4.6.0 development files required; see docs/native-dependencies.md' >&2; exit 1; }
	@$(PKG_CONFIG) --exists egl gl
endif

build/portal: $(APP_SRC) $(wildcard include/portal/*.hpp) src/stream/timing.hpp $(TRACKING_HEADERS) | build check-native
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(NATIVE_FLAGS) $(APP_SRC) -o $@ $(LOCAL_RPATH) $(NATIVE_LIBS)

# cgltf 1.15, vendored (third_party/cgltf): one C translation unit.
build/cgltf.o: src/madoverse/cgltf_impl.c third_party/cgltf/cgltf.h | build
	$(CC) -O2 -std=c99 -w -Ithird_party/cgltf -c src/madoverse/cgltf_impl.c -o $@

# miniaudio 0.11.21, vendored (third_party/miniaudio): one C translation unit.
build/miniaudio.o: src/madoverse/miniaudio_impl.c third_party/miniaudio/miniaudio.h | build
	$(CC) -O2 -std=c99 -D_GNU_SOURCE -w -Ithird_party/miniaudio -c src/madoverse/miniaudio_impl.c -o $@

MADOVERSE_SCENE_SRC = src/madoverse/json.cpp src/madoverse/mode.cpp src/madoverse/pack.cpp src/madoverse/motion.cpp src/madoverse/sound.cpp src/madoverse/scene.cpp src/madoverse/scene_gl.cpp src/madoverse/viewpoint.cpp src/madoverse/glass_drops.cpp
MADOVERSE_GEOMETRY_SRC = src/madoverse/geometry.cpp src/madoverse/screens.cpp src/madoverse/diagnostics.cpp src/geometry/geometry.cpp src/geometry/config.cpp
MADOVERSE_HEADERS = $(wildcard include/madoverse/*.hpp) include/portal/geometry.hpp
MADOVERSE_WINDOW_SRC = src/madoverse/window_main.cpp src/madoverse/lid_angle.cpp src/madoverse/gl_probe.cpp src/madoverse/gl_context.cpp src/madoverse/display_presenter_stub.cpp src/madoverse/window_app.cpp src/madoverse/raster.cpp \
	src/madoverse/display_map.cpp src/madoverse/fake_presenter.cpp src/madoverse/timecode.cpp \
	src/madoverse/frameset.cpp src/madoverse/http.cpp src/madoverse/runtime.cpp src/madoverse/tracking.cpp \
	src/madoverse/media_time.cpp src/madoverse/video.cpp src/madoverse/playback.cpp src/madoverse/audio.cpp src/madoverse/audio_output.cpp \
	$(MADOVERSE_SCENE_SRC) src/madoverse/preview.cpp src/madoverse/studio_relay.cpp src/madoverse/thumbnails.cpp $(MADOVERSE_GEOMETRY_SRC) $(TRACKING_SRC) \
	$(MADOVERSE_PHONE_SRC) src/madoverse/remote_surface.cpp src/madoverse/placement_calibration.cpp
ifeq ($(UNAME_S),Darwin)
MADOVERSE_WINDOW_SRC += build/display_presenter_macos.o build/app_ui_macos.o build/library_window_macos.o build/library_depth_macos.o build/library_globe_macos.o \
	src/madoverse/app_strip.cpp src/madoverse/globe.cpp
# What madoverse-test builds only on macOS (the app's icon tool).
MADOVERSE_MAC_TEST_BIN = build/madoverse-make-icon build/madoverse-remote-renderer
endif
# The trick-art game (M15, SPEC 6.10): trick.json, its checks, the judge and the pack's game in W.
MADOVERSE_TRICK_SRC = src/madoverse/trick.cpp src/madoverse/trick_judge.cpp src/madoverse/trick_pack.cpp
MADOVERSE_WINDOW_SRC += $(MADOVERSE_TRICK_SRC)
build/madoverse-window: $(MADOVERSE_WINDOW_SRC) $(MADOVERSE_HEADERS) $(TRACKING_HEADERS) src/madoverse/scene_gl.hpp build/miniaudio.o build/cgltf.o | build check-native
	$(CXX) $(CPPFLAGS) -Ithird_party/miniaudio -Ithird_party/cgltf $(CXXFLAGS) $(NATIVE_FLAGS) $(FFMPEG_FLAGS) $(OPENSSL_FLAGS) $(MADOVERSE_WINDOW_SRC) -o $@ $(LOCAL_RPATH) $(NATIVE_LIBS) $(FFMPEG_LIBS) $(OPENSSL_LIBS) $(MINIAUDIO_LIBS) build/cgltf.o

# The pure parts of the app's control strip (app_strip.hpp): plain C++, tested on Linux and macOS alike.
build/madoverse-app-strip-test: tests/madoverse_app_strip_test.cpp src/madoverse/app_strip.cpp include/madoverse/app_strip.hpp | build
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) tests/madoverse_app_strip_test.cpp src/madoverse/app_strip.cpp -o $@

# The pure parts of the library's globe (globe.hpp): the projection, the land file, the places.
build/madoverse-globe-test: tests/madoverse_globe_test.cpp src/madoverse/globe.cpp src/madoverse/json.cpp include/madoverse/globe.hpp include/madoverse/json.hpp | build
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) tests/madoverse_globe_test.cpp src/madoverse/globe.cpp src/madoverse/json.cpp -o $@

build/madoverse-geometry-test: tests/madoverse_geometry_test.cpp $(MADOVERSE_GEOMETRY_SRC) $(MADOVERSE_HEADERS) | build check-native
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(NATIVE_FLAGS) tests/madoverse_geometry_test.cpp $(MADOVERSE_GEOMETRY_SRC) -o $@ $(LOCAL_RPATH) $(NATIVE_LIBS)

MADOVERSE_TRACKING_SRC = src/madoverse/tracking.cpp src/madoverse/stereo.cpp src/madoverse/viewpoint.cpp $(MADOVERSE_GEOMETRY_SRC) $(TRACKING_SRC) src/calibration.cpp
build/madoverse-calibrate: src/madoverse/calibrate_main.cpp $(MADOVERSE_TRACKING_SRC) $(MADOVERSE_HEADERS) $(TRACKING_HEADERS) include/portal/calibration.hpp | build check-native
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(NATIVE_FLAGS) -DPORTAL_CALIBRATION_NO_MAIN src/madoverse/calibrate_main.cpp $(MADOVERSE_TRACKING_SRC) -o $@ $(LOCAL_RPATH) $(NATIVE_LIBS)

# The tracker's landmark step on a recorded video (portal-capture --record-video), for offline comparisons.
build/madoverse-video-track: src/madoverse/video_track_main.cpp $(MADOVERSE_TRACKING_SRC) $(MADOVERSE_HEADERS) $(TRACKING_HEADERS) include/portal/calibration.hpp | build check-native
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(NATIVE_FLAGS) -DPORTAL_CALIBRATION_NO_MAIN src/madoverse/video_track_main.cpp $(MADOVERSE_TRACKING_SRC) -o $@ $(LOCAL_RPATH) $(NATIVE_LIBS)

build/madoverse-eye-tune: src/madoverse/eye_tune_main.cpp $(MADOVERSE_TRACKING_SRC) $(MADOVERSE_HEADERS) $(TRACKING_HEADERS) include/portal/calibration.hpp | build check-native
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(NATIVE_FLAGS) -DPORTAL_CALIBRATION_NO_MAIN src/madoverse/eye_tune_main.cpp $(MADOVERSE_TRACKING_SRC) -o $@ $(LOCAL_RPATH) $(NATIVE_LIBS)

build/madoverse-tracking-test: tests/madoverse_tracking_test.cpp $(MADOVERSE_TRACKING_SRC) $(MADOVERSE_HEADERS) $(TRACKING_HEADERS) include/portal/calibration.hpp | build check-native
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(NATIVE_FLAGS) -DPORTAL_CALIBRATION_NO_MAIN tests/madoverse_tracking_test.cpp $(MADOVERSE_TRACKING_SRC) -o $@ $(LOCAL_RPATH) $(NATIVE_LIBS)

# The phone's camera pose from printed markers (stereo mode, M14; docs/madoverse/phone-markers.md).
MADOVERSE_MARKER_SRC = src/madoverse/marker_pose.cpp src/madoverse/json.cpp $(MADOVERSE_GEOMETRY_SRC)
build/madoverse-marker-pose-test: tests/madoverse_marker_pose_test.cpp src/madoverse/aruco.cpp $(MADOVERSE_MARKER_SRC) $(MADOVERSE_HEADERS) | build check-native
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(NATIVE_FLAGS) tests/madoverse_marker_pose_test.cpp src/madoverse/aruco.cpp $(MADOVERSE_MARKER_SRC) -o $@ $(LOCAL_RPATH) $(NATIVE_LIBS)
# Markers on the screens (stereo mode, the user's decision of 2026-10-26; screen_markers.hpp): the bit table against
# OpenCV's, the placements, the drawn picture through the detector and the pose from a synthetic photograph.
build/madoverse-screen-markers-test: tests/madoverse_screen_markers_test.cpp src/madoverse/screen_markers.cpp src/madoverse/aruco.cpp $(MADOVERSE_MARKER_SRC) $(MADOVERSE_HEADERS) | build check-native
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(NATIVE_FLAGS) tests/madoverse_screen_markers_test.cpp src/madoverse/screen_markers.cpp src/madoverse/aruco.cpp $(MADOVERSE_MARKER_SRC) -o $@ $(LOCAL_RPATH) $(NATIVE_LIBS)
# The stereo mode's placement calibration (placement_calibration.hpp): a synthetic phone, a misplaced surface and the seam's hidden markers.
build/madoverse-calibration-test: tests/madoverse_calibration_test.cpp src/madoverse/placement_calibration.cpp src/madoverse/screen_markers.cpp $(MADOVERSE_MARKER_SRC) $(MADOVERSE_HEADERS) | build check-native
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(NATIVE_FLAGS) tests/madoverse_calibration_test.cpp src/madoverse/placement_calibration.cpp src/madoverse/screen_markers.cpp $(MADOVERSE_MARKER_SRC) -o $@ $(LOCAL_RPATH) $(NATIVE_LIBS)
# Printable markers (ArUco: objdetect in OpenCV 4.7+, opencv_contrib's aruco in Ubuntu's 4.6).
build/madoverse-make-markers: src/madoverse/make_markers_main.cpp src/madoverse/aruco.cpp $(MADOVERSE_MARKER_SRC) $(MADOVERSE_HEADERS) | build check-native
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(NATIVE_FLAGS) src/madoverse/make_markers_main.cpp src/madoverse/aruco.cpp $(MADOVERSE_MARKER_SRC) -o $@ $(LOCAL_RPATH) $(NATIVE_LIBS)

# The stereo mode's screens on this Mac's displays (docs/madoverse/stereo-displays.md): which display shows
# which surface, the display timecode, and the tool that reads it from a camera video.
MADOVERSE_DISPLAY_SRC = src/madoverse/display_map.cpp src/madoverse/timecode.cpp src/madoverse/timecode_camera.cpp src/madoverse/aruco.cpp $(MADOVERSE_MARKER_SRC)
build/madoverse-display-test: tests/madoverse_display_test.cpp $(MADOVERSE_DISPLAY_SRC) $(MADOVERSE_HEADERS) | build check-native
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(NATIVE_FLAGS) tests/madoverse_display_test.cpp $(MADOVERSE_DISPLAY_SRC) -o $@ $(LOCAL_RPATH) $(NATIVE_LIBS)
build/madoverse-display-timing: src/madoverse/display_timing_main.cpp $(MADOVERSE_DISPLAY_SRC) $(MADOVERSE_HEADERS) | build check-native
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(NATIVE_FLAGS) src/madoverse/display_timing_main.cpp $(MADOVERSE_DISPLAY_SRC) -o $@ $(LOCAL_RPATH) $(NATIVE_LIBS)
# The phone's eye and listener (M14): T61, T62 and the T09/T29 runs with the phone, with the mock phone on
# the loopback interface only (never a real-phone result, SPEC 0.5).
MADOVERSE_PHONE_TEST_SRC = tests/madoverse_phone_test.cpp src/madoverse/phone_mock.cpp $(MADOVERSE_PHONE_SRC) src/madoverse/json.cpp $(MADOVERSE_TRACKING_SRC)
build/madoverse-phone-test: $(MADOVERSE_PHONE_TEST_SRC) $(MADOVERSE_HEADERS) $(TRACKING_HEADERS) include/portal/calibration.hpp | build check-native
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(NATIVE_FLAGS) $(FFMPEG_FLAGS) $(OPENSSL_FLAGS) -DPORTAL_CALIBRATION_NO_MAIN $(MADOVERSE_PHONE_TEST_SRC) -o $@ $(LOCAL_RPATH) $(NATIVE_LIBS) $(FFMPEG_LIBS) $(OPENSSL_LIBS)
MADOVERSE_PHONE_MOCK_SRC = src/madoverse/phone_mock_main.cpp src/madoverse/phone_mock.cpp $(MADOVERSE_PHONE_SRC) src/madoverse/json.cpp src/madoverse/http.cpp $(MADOVERSE_GEOMETRY_SRC)
build/madoverse-phone-mock: $(MADOVERSE_PHONE_MOCK_SRC) $(MADOVERSE_HEADERS) | build check-native
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(NATIVE_FLAGS) $(FFMPEG_FLAGS) $(OPENSSL_FLAGS) $(MADOVERSE_PHONE_MOCK_SRC) -o $@ $(LOCAL_RPATH) $(NATIVE_LIBS) $(FFMPEG_LIBS) $(OPENSSL_LIBS)

MADOVERSE_FRAMESET_SRC = src/madoverse/frameset.cpp
build/madoverse-frameset-test: tests/madoverse_frameset_test.cpp $(MADOVERSE_FRAMESET_SRC) $(MADOVERSE_HEADERS) | build check-native
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(NATIVE_FLAGS) tests/madoverse_frameset_test.cpp $(MADOVERSE_FRAMESET_SRC) src/madoverse/tracking.cpp $(MADOVERSE_GEOMETRY_SRC) $(TRACKING_SRC) -o $@ $(LOCAL_RPATH) $(NATIVE_LIBS)

MADOVERSE_RENDER_SRC = src/madoverse/raster.cpp src/madoverse/timecode.cpp src/madoverse/screen_markers.cpp src/madoverse/marker_pose.cpp src/madoverse/gl_context.cpp src/madoverse/runtime.cpp src/madoverse/tracking.cpp $(MADOVERSE_GEOMETRY_SRC) $(TRACKING_SRC)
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

MADOVERSE_PACK_SRC = src/madoverse/json.cpp src/madoverse/mode.cpp src/madoverse/pack.cpp src/madoverse/motion.cpp src/madoverse/sound.cpp src/madoverse/video.cpp src/madoverse/media_time.cpp $(MADOVERSE_GEOMETRY_SRC)
build/madoverse-make-window-lab: src/madoverse/window_lab_main.cpp src/madoverse/sound_library.cpp src/madoverse/http.cpp $(MADOVERSE_PACK_SRC) $(MADOVERSE_HEADERS) build/cgltf.o | build check-native
	$(CXX) $(CPPFLAGS) -Ithird_party/cgltf $(CXXFLAGS) $(NATIVE_FLAGS) $(FFMPEG_FLAGS) src/madoverse/window_lab_main.cpp src/madoverse/sound_library.cpp src/madoverse/http.cpp $(MADOVERSE_PACK_SRC) build/cgltf.o -o $@ $(LOCAL_RPATH) $(NATIVE_LIBS) $(FFMPEG_LIBS)

# The stereo mode's side surface drawn by another Mac (docs/madoverse/remote-surface.md 9.4): the 2018 MacBook
# Air (Intel, macOS 14) gets programs built here, x86_64 for macOS 14, against the static OpenCV of
# scripts/build-air-deps.sh (run it first; nothing is installed on the Air) and without FFmpeg.
# madoverse-render-bench measures how fast a machine draws a pack with the Window's renderer.
MADOVERSE_RENDER_BENCH_SRC = src/madoverse/render_bench_main.cpp src/madoverse/raster.cpp src/madoverse/screen_markers.cpp src/madoverse/marker_pose.cpp \
	src/madoverse/timecode.cpp src/madoverse/gl_context.cpp src/madoverse/runtime.cpp src/madoverse/json.cpp src/madoverse/mode.cpp src/madoverse/pack.cpp \
	src/madoverse/motion.cpp src/madoverse/sound.cpp src/madoverse/scene.cpp src/madoverse/scene_gl.cpp src/madoverse/glass_drops.cpp $(MADOVERSE_GEOMETRY_SRC)
# Another Mac's surface (remote_surface.hpp): the messages, the clock, T65 with the island of madoverse-make-island,
# and the listener with a remote on the loopback interface (the plain test transport).
MADOVERSE_REMOTE_TEST_SRC = tests/madoverse_remote_test.cpp src/madoverse/remote_surface.cpp src/madoverse/phone_gateway.cpp src/madoverse/phone_eye.cpp src/madoverse/placement_calibration.cpp \
	$(filter-out src/madoverse/render_bench_main.cpp,$(MADOVERSE_RENDER_BENCH_SRC)) src/madoverse/video.cpp src/madoverse/media_time.cpp
build/madoverse-remote-test: $(MADOVERSE_REMOTE_TEST_SRC) $(MADOVERSE_HEADERS) src/madoverse/scene_gl.hpp build/cgltf.o | build check-native
	$(CXX) $(CPPFLAGS) -Ithird_party/cgltf $(CXXFLAGS) $(NATIVE_FLAGS) $(FFMPEG_FLAGS) $(MADOVERSE_REMOTE_TEST_SRC) build/cgltf.o -o $@ $(LOCAL_RPATH) $(NATIVE_LIBS) $(FFMPEG_LIBS)
ifeq ($(UNAME_S),Darwin)
build/madoverse-render-bench: $(MADOVERSE_RENDER_BENCH_SRC) $(MADOVERSE_HEADERS) src/madoverse/scene_gl.hpp build/cgltf.o | build check-native
	$(CXX) $(CPPFLAGS) -Ithird_party/cgltf $(CXXFLAGS) $(NATIVE_FLAGS) -DMADOVERSE_NO_FFMPEG $(MADOVERSE_RENDER_BENCH_SRC) build/cgltf.o -o $@ $(LOCAL_RPATH) $(NATIVE_LIBS)
# madoverse-remote-renderer: the program the other Mac runs (remote_surface.hpp); built here too for the tests.
MADOVERSE_RENDER_CORE_SRC = $(filter-out src/madoverse/render_bench_main.cpp,$(MADOVERSE_RENDER_BENCH_SRC))
MADOVERSE_REMOTE_SRC = src/madoverse/remote_surface.cpp src/madoverse/phone_gateway.cpp src/madoverse/phone_eye.cpp src/madoverse/placement_calibration.cpp
MADOVERSE_REMOTE_RENDERER_SRC = src/madoverse/remote_renderer_main.cpp $(MADOVERSE_REMOTE_SRC) $(MADOVERSE_RENDER_CORE_SRC)
build/remote_present_macos.o: src/madoverse/remote_present_macos.mm include/madoverse/remote_present.hpp include/madoverse/raster.hpp | build
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -fobjc-arc $(NATIVE_FLAGS) -c src/madoverse/remote_present_macos.mm -o $@
build/madoverse-remote-renderer: $(MADOVERSE_REMOTE_RENDERER_SRC) $(PHONE_TLS_SRC) $(MADOVERSE_HEADERS) src/madoverse/scene_gl.hpp build/cgltf.o build/remote_present_macos.o | build check-native
	$(CXX) $(CPPFLAGS) -Ithird_party/cgltf $(CXXFLAGS) $(NATIVE_FLAGS) $(OPENSSL_FLAGS) -DMADOVERSE_NO_FFMPEG $(MADOVERSE_REMOTE_RENDERER_SRC) $(PHONE_TLS_SRC) build/cgltf.o build/remote_present_macos.o -o $@ $(LOCAL_RPATH) $(NATIVE_LIBS) $(OPENSSL_LIBS)
AIR_OPENCV ?= $(LOCAL)/air-build/opencv-x86_64
AIR_ARCH = -arch x86_64 -mmacosx-version-min=14.0
AIR_FLAGS = $(AIR_ARCH) -DMADOVERSE_NO_FFMPEG -isystem $(AIR_OPENCV)/include/opencv4
AIR_LIBS = -L$(AIR_OPENCV)/lib -lopencv_calib3d -lopencv_features2d -lopencv_flann -lopencv_imgcodecs -lopencv_imgproc -lopencv_core \
	-L$(AIR_OPENCV)/lib/opencv4/3rdparty -llibjpeg-turbo -llibpng -lzlib -framework OpenGL -framework AppKit
AIR_OPENSSL ?= $(LOCAL)/air-build/openssl-x86_64
.PHONY: air
air: build/air/madoverse-render-bench build/air/madoverse-remote-renderer
build/air:
	mkdir -p build/air
build/air/cgltf.o: src/madoverse/cgltf_impl.c third_party/cgltf/cgltf.h | build/air
	$(CC) $(AIR_ARCH) -O2 -std=c99 -w -Ithird_party/cgltf -c src/madoverse/cgltf_impl.c -o $@
build/air/madoverse-render-bench: $(MADOVERSE_RENDER_BENCH_SRC) $(MADOVERSE_HEADERS) src/madoverse/scene_gl.hpp build/air/cgltf.o | build/air
	@test -f $(AIR_OPENCV)/lib/libopencv_core.a || { echo 'the Air'"'"'s OpenCV is missing: run scripts/build-air-deps.sh' >&2; exit 1; }
	$(CXX) $(CPPFLAGS) -Ithird_party/cgltf $(CXXFLAGS) $(AIR_FLAGS) $(MADOVERSE_RENDER_BENCH_SRC) build/air/cgltf.o -o $@ $(AIR_LIBS)
build/air/remote_present_macos.o: src/madoverse/remote_present_macos.mm include/madoverse/remote_present.hpp include/madoverse/raster.hpp | build/air
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(AIR_FLAGS) -fobjc-arc -c src/madoverse/remote_present_macos.mm -o $@
build/air/madoverse-remote-renderer: $(MADOVERSE_REMOTE_RENDERER_SRC) src/madoverse/phone_tls.cpp $(MADOVERSE_HEADERS) src/madoverse/scene_gl.hpp build/air/cgltf.o build/air/remote_present_macos.o | build/air
	@test -f $(AIR_OPENCV)/lib/libopencv_core.a -a -f $(AIR_OPENSSL)/lib/libssl.a || { echo 'the Air'"'"'s OpenCV or OpenSSL is missing: run scripts/build-air-deps.sh' >&2; exit 1; }
	$(CXX) $(CPPFLAGS) -Ithird_party/cgltf $(CXXFLAGS) $(AIR_FLAGS) -isystem $(AIR_OPENSSL)/include $(MADOVERSE_REMOTE_RENDERER_SRC) src/madoverse/phone_tls.cpp \
		build/air/cgltf.o build/air/remote_present_macos.o -o $@ $(AIR_LIBS) $(AIR_OPENSSL)/lib/libssl.a $(AIR_OPENSSL)/lib/libcrypto.a
endif

# The synthesized starter sound library (M10, SPEC 5.9): madoverse-make-sounds DIR.
# The peeking-mode prototype (SPEC 20.2): a procedural miniature island town behind surface A.
# The procedural landscapes of the Door-mode samples (scenes/landscapes/, CC0): rendered offline on the GPU.
build/madoverse-render-landscape: src/madoverse/landscape_render_main.cpp src/madoverse/gl_context.cpp include/madoverse/gl.hpp include/madoverse/gl_context.hpp | build check-native
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(NATIVE_FLAGS) src/madoverse/landscape_render_main.cpp src/madoverse/gl_context.cpp -o $@ $(LOCAL_RPATH) $(NATIVE_LIBS)

build/madoverse-make-miniature: src/madoverse/miniature_main.cpp src/madoverse/procedural_mesh.cpp src/madoverse/sound_library.cpp src/madoverse/http.cpp $(MADOVERSE_PACK_SRC) $(MADOVERSE_HEADERS) build/cgltf.o | build check-native
	$(CXX) $(CPPFLAGS) -Ithird_party/cgltf $(CXXFLAGS) $(NATIVE_FLAGS) $(FFMPEG_FLAGS) src/madoverse/miniature_main.cpp src/madoverse/procedural_mesh.cpp src/madoverse/sound_library.cpp src/madoverse/http.cpp $(MADOVERSE_PACK_SRC) build/cgltf.o -o $@ $(LOCAL_RPATH) $(NATIVE_LIBS) $(FFMPEG_LIBS)

# The stereo mode's floating island and trick-art figures (M15, docs/madoverse/stereo-island.md), the
# phone-camera view put together from three rendered screens, and the checks of trick.json.
MADOVERSE_ISLAND_SRC = src/madoverse/procedural_mesh.cpp src/madoverse/trick.cpp src/madoverse/http.cpp $(MADOVERSE_PACK_SRC)
build/madoverse-make-island: src/madoverse/island_main.cpp src/madoverse/sound_library.cpp $(MADOVERSE_ISLAND_SRC) $(MADOVERSE_HEADERS) build/cgltf.o | build check-native
	$(CXX) $(CPPFLAGS) -Ithird_party/cgltf $(CXXFLAGS) $(NATIVE_FLAGS) $(FFMPEG_FLAGS) src/madoverse/island_main.cpp src/madoverse/sound_library.cpp $(MADOVERSE_ISLAND_SRC) build/cgltf.o -o $@ $(LOCAL_RPATH) $(NATIVE_LIBS) $(FFMPEG_LIBS)

build/madoverse-phone-view: src/madoverse/phone_view_main.cpp src/madoverse/trick.cpp src/madoverse/http.cpp $(MADOVERSE_PACK_SRC) $(MADOVERSE_HEADERS) build/cgltf.o | build check-native
	$(CXX) $(CPPFLAGS) -Ithird_party/cgltf $(CXXFLAGS) $(NATIVE_FLAGS) $(FFMPEG_FLAGS) src/madoverse/phone_view_main.cpp src/madoverse/trick.cpp src/madoverse/http.cpp $(MADOVERSE_PACK_SRC) build/cgltf.o -o $@ $(LOCAL_RPATH) $(NATIVE_LIBS) $(FFMPEG_LIBS)

# The judge (T63), the cues of motion.json and sound.json, the pack check of the game and the progress file.
build/madoverse-trick-judge-test: tests/madoverse_trick_judge_test.cpp $(MADOVERSE_TRICK_SRC) src/madoverse/http.cpp $(MADOVERSE_PACK_SRC) $(MADOVERSE_HEADERS) build/cgltf.o | build check-native
	$(CXX) $(CPPFLAGS) -Ithird_party/cgltf $(CXXFLAGS) $(NATIVE_FLAGS) $(FFMPEG_FLAGS) tests/madoverse_trick_judge_test.cpp $(MADOVERSE_TRICK_SRC) src/madoverse/http.cpp $(MADOVERSE_PACK_SRC) build/cgltf.o -o $@ $(LOCAL_RPATH) $(NATIVE_LIBS) $(FFMPEG_LIBS)

build/madoverse-trick-test: tests/madoverse_trick_test.cpp $(MADOVERSE_ISLAND_SRC) $(MADOVERSE_HEADERS) build/cgltf.o | build check-native
	$(CXX) $(CPPFLAGS) -Ithird_party/cgltf $(CXXFLAGS) $(NATIVE_FLAGS) $(FFMPEG_FLAGS) tests/madoverse_trick_test.cpp $(MADOVERSE_ISLAND_SRC) build/cgltf.o -o $@ $(LOCAL_RPATH) $(NATIVE_LIBS) $(FFMPEG_LIBS)

build/madoverse-make-sounds: src/madoverse/sound_library_main.cpp src/madoverse/sound_library.cpp src/madoverse/http.cpp $(MADOVERSE_PACK_SRC) $(MADOVERSE_HEADERS) build/cgltf.o | build check-native
	$(CXX) $(CPPFLAGS) -Ithird_party/cgltf $(CXXFLAGS) $(NATIVE_FLAGS) $(FFMPEG_FLAGS) src/madoverse/sound_library_main.cpp src/madoverse/sound_library.cpp src/madoverse/http.cpp $(MADOVERSE_PACK_SRC) build/cgltf.o -o $@ $(LOCAL_RPATH) $(NATIVE_LIBS) $(FFMPEG_LIBS)

build/madoverse-pack-test: tests/madoverse_pack_test.cpp tests/media_fixture.cpp tests/media_fixture.hpp $(MADOVERSE_PACK_SRC) src/madoverse/scene.cpp src/madoverse/runtime.cpp $(MADOVERSE_HEADERS) build/cgltf.o | build check-native
	$(CXX) $(CPPFLAGS) -Ithird_party/cgltf $(CXXFLAGS) $(NATIVE_FLAGS) $(FFMPEG_FLAGS) tests/madoverse_pack_test.cpp tests/media_fixture.cpp $(MADOVERSE_PACK_SRC) src/madoverse/scene.cpp src/madoverse/runtime.cpp build/cgltf.o -o $@ $(LOCAL_RPATH) $(NATIVE_LIBS) $(FFMPEG_LIBS)

MADOVERSE_IMPORT_SRC = src/madoverse/import_media.cpp src/madoverse/image_file.cpp src/madoverse/normalize.cpp src/madoverse/reconstruct.cpp src/madoverse/segmentation.cpp src/madoverse/scene_elements.cpp src/madoverse/sound_library.cpp src/madoverse/coverage.cpp \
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

madoverse-test: build/madoverse-import-test build/madoverse-import build/madoverse-make-import-media build/madoverse-scene-test build/madoverse-pack-test build/madoverse-make-window-lab build/madoverse-make-media build/madoverse-window build/madoverse-geometry-test build/madoverse-calibrate build/madoverse-tracking-test build/madoverse-eye-tune build/madoverse-frameset-test build/madoverse-render-test build/madoverse-media-test build/madoverse-audio-test build/madoverse-sound-test build/madoverse-make-sounds build/madoverse-make-miniature build/madoverse-app-strip-test build/madoverse-globe-test $(MADOVERSE_MAC_TEST_BIN) build/madoverse-make-island build/madoverse-trick-test build/madoverse-marker-pose-test build/madoverse-screen-markers-test build/madoverse-calibration-test build/madoverse-remote-test build/madoverse-make-markers build/madoverse-trick-judge-test build/madoverse-phone-test build/madoverse-phone-mock \
	build/madoverse-display-test build/madoverse-display-timing
	./build/madoverse-geometry-test
	./build/madoverse-display-test
	./build/madoverse-tracking-test
	./build/madoverse-marker-pose-test
	./build/madoverse-screen-markers-test
	./build/madoverse-calibration-test
	$(GL_TEST_ENV) ./build/madoverse-remote-test
	./build/madoverse-phone-test
	./build/madoverse-frameset-test
	./build/madoverse-media-test
	./build/madoverse-audio-test
	./build/madoverse-sound-test
	./build/madoverse-pack-test
	./build/madoverse-trick-test
	./build/madoverse-trick-judge-test
	./build/madoverse-app-strip-test
	./build/madoverse-globe-test third_party/natural-earth/ne_110m_land.json
	$(GL_TEST_ENV) ./build/madoverse-render-test
	$(GL_TEST_ENV) ./build/madoverse-scene-test
	$(NODE) tests/madoverse_view_client_test.js
	$(NODE) tests/madoverse_control_client_test.js
	$(PYTHON) tests/madoverse_window_app_check.py
	$(PYTHON) tests/madoverse_media_app_check.py
	$(PYTHON) tests/madoverse_scene_app_check.py
	$(PYTHON) tests/madoverse_window_check.py
	$(PYTHON) tests/madoverse_viewpoint_check.py
	$(PYTHON) tests/madoverse_motion_check.py
	$(PYTHON) tests/madoverse_sound_check.py
	$(PYTHON) tests/madoverse_miniature_check.py
	$(PYTHON) tests/madoverse_island_check.py
	$(PYTHON) tests/madoverse_trick_check.py
	$(PYTHON) tests/madoverse_modes_check.py
	$(PYTHON) tests/madoverse_markers_check.py
	$(PYTHON) tests/madoverse_displays_check.py
	$(PYTHON) tests/test_make_stereo_screens.py
	$(PYTHON) tests/madoverse_phone_check.py
	$(PYTHON) tests/madoverse_remote_check.py
	$(PYTHON) tests/madoverse_game_check.py
	$(PYTHON) tests/madoverse_operations_check.py
	$(PYTHON) tests/madoverse_launcher_check.py
	$(PYTHON) tests/madoverse_icon_check.py
	./build/madoverse-import-test
	$(NODE) tests/madoverse_import_client_test.js
	$(PYTHON) tests/madoverse_studio_check.py
	$(PYTHON) tests/madoverse_studio_relay_check.py

# The iPad window (ipad/, 2026-10-27): the Swift package's tests on this Mac (no camera, no window, no device), and
# the app's build for a device without signing (macOS with Xcode only).
.PHONY: ipad-test ipad-build
ipad-test:
	cd ipad/MadoverseWindowKit && swift test
ipad-build:
	xcodebuild -project ipad/MadoverseWindow.xcodeproj -scheme MadoverseWindow -configuration Release -destination 'generic/platform=iOS' \
		-derivedDataPath ipad/build/device CODE_SIGNING_ALLOWED=NO build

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

MODEL_PATH ?= $(ROOT)/local/models/$(YUNET_FILE)
build/model-check: tests/model_check.cpp $(TRACKING_HEADERS) | build check-native
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(NATIVE_FLAGS) tests/model_check.cpp -o $@ $(LOCAL_RPATH) $(NATIVE_LIBS)

.PHONY: model-test
model-test: build/model-check
	@test -f "$(MODEL_PATH)" || { echo 'Actual YuNet model absent: see docs/model-manifest.md; this is a failed check, not a pass/skip.' >&2; exit 1; }
	@printf '%s  %s\n' '$(YUNET_SHA256)' "$(MODEL_PATH)" | $(SHA256SUM) --check --status
	./build/model-check "$(MODEL_PATH)"

# Madoverse.app (macOS): the Window as an app started from the Finder, Spotlight or Launchpad; it takes
# its arguments from ~/Library/Application Support/Madoverse/app.json (scripts/install-app.sh writes it).
# Signed ad hoc, so the camera permission is asked for the app itself (again after each rebuild).
APP := build/Madoverse.app
app: build/madoverse-window config/macos/Madoverse-Info.plist build/AppIcon.icns third_party/natural-earth/ne_110m_land.json
	rm -rf $(APP)
	mkdir -p $(APP)/Contents/MacOS $(APP)/Contents/Resources
	cp config/macos/Madoverse-Info.plist $(APP)/Contents/Info.plist
	cp build/AppIcon.icns $(APP)/Contents/Resources/AppIcon.icns
	cp third_party/natural-earth/ne_110m_land.json $(APP)/Contents/Resources/ne_110m_land.json
	cp build/madoverse-window $(APP)/Contents/MacOS/Madoverse
	codesign --force --sign - --identifier local.madoverse.window $(APP)
	codesign --verify $(APP)

install-app: app
	scripts/install-app.sh

# The dense face mesh (portal::FaceMesh; macOS, OpenCV 4.8+): scripts/fetch-face-mesh.sh first.
FACE_MESH_DIR ?= local/models/face_landmarker
build/face-mesh-check: tests/face_mesh_check.cpp $(TRACKING_SRC) src/geometry/geometry.cpp $(TRACKING_HEADERS) include/portal/capture.hpp | build check-native
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(NATIVE_FLAGS) tests/face_mesh_check.cpp $(TRACKING_SRC) src/geometry/geometry.cpp -o $@ $(LOCAL_RPATH) $(NATIVE_LIBS)

face-mesh-test: build/face-mesh-check
	./build/face-mesh-check "$(FACE_MESH_DIR)/face_landmarks_detector.tflite" "$(FACE_MESH_DIR)/face-mesh.manifest"

doctor:
	$(PYTHON) scripts/check_environment.py --require-dev --output artifacts/environment.json

smoke-gl:
	$(PYTHON) scripts/gl_smoke.py --software --output artifacts/gl-smoke.json

reference-build:
	$(MAKE) -C reference/path_tracing_demo
	$(MAKE) -C reference/portal_path_tracing

# macOS: the Linux-only parts are left out (the environment doctor and the EGL smoke test, and the frozen
# path tracer with its reference build, the portal integration and camera-prepare-test, which need
# build/portal: EGL/GLEW). The Window's tests all run.
ifeq ($(UNAME_S),Darwin)
verify: test native-test stream-test capture-test madoverse-test
	@echo "verify (macOS): not_run here, Linux only: doctor smoke-gl reference-build render-test integration camera-prepare-test (build/portal)"
else
verify: test doctor smoke-gl reference-build native-test render-test stream-test integration capture-test camera-prepare-test madoverse-test
endif

clean:
	rm -rf build
	$(MAKE) -C reference/path_tracing_demo clean
	$(MAKE) -C reference/portal_path_tracing clean

