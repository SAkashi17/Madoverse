# Project instructions (Madoverse)

- Read `SPEC.md` (Madoverse v2.2), `README.md`, and `docs/madoverse/M0-audit.md` first. `docs/previous-spec-v1.2.md` is the superseded path-tracing specification; `docs/spec-review-v2.md` records why v2.0 was revised.
- Current scope is phase 1 (SPEC 0.6): finish the window with imported landscape videos, milestones M0–M8 in SPEC 19, in order. Judge each gate before moving on.
- Do not implement phase 2 (voice input, intent parsing, AI generation, external provider calls, API keys, billing) until it is requested. Keep the phase 2 names in schemas and job states reserved (SPEC 0.6, 2.3).
- Window: C++17 / Make / pkg-config / OpenCV 4.6.0 / EGL / OpenGL 3.3 Core on Ubuntu 24.04, with the FFmpeg 6.1 libraries (no `ffmpeg` command) and vendored miniaudio 0.11.21 for media (M4). Do not add Python or machine-learning dependencies to the Window. Studio is a separate Python 3.12 virtual environment.
- Automated audio tests use miniaudio's null backend; never play sound through the real device in tests.
- Preserve user changes. `reference/` is an archived prototype; record any intentional change there.
- The path tracer (`src/render/`, `shaders/pathtrace.frag`, `temporal.frag`, `filter.frag`, `compose.frag`, `scene.glsl`) is frozen: do not extend or delete it. Madoverse uses a new raster renderer.
- Reuse and extend the geometry, calibration, tracking and streaming code (SPEC 3.4). Settings stay JSON.
- Support stable surface IDs and N surfaces; software validation for 1, 2, 3 and 4 surfaces is required. Do not hardcode A/B or two-element arrays.
- All surfaces in one render cycle use the same immutable eye, SceneMediaSample and generations. Publish only complete FrameSets.
- Listeners bind loopback only. State-changing requests must pass the Host, Origin and session-token checks in SPEC 7.2.
- Do not download models or assets on normal startup. Use the pinned YuNet 2022mar model for OpenCV 4.6 (`docs/model-manifest.md`).
- Never log or commit credentials, personal calibration data, face images or recordings. Private data lives in the git-ignored `local/`.
- Automated tests must not open `/dev/video0`, display windows, SSH or browsers. Open the camera only for an explicit hardware measurement on this Ubuntu host, and save no images unless the procedure requires it.
- Disk space is tight (about 12 GB free on 2026-10-19). Check free space before large builds, model downloads or video imports.
- Main commands: `make`, `make test`, `make native-test`, `make madoverse-test`, `make verify` (everything), `make model-test`. Record exact commands and results.
- Report results as pass / fail / not_run / blocked. Never count unmeasured, synthetic, software-rendered or mock results as hardware or real-provider passes (SPEC 0.5).
