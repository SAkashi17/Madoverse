# Project instructions

- Read `SPEC.md`, `README.md`, and `docs/implementation-audit.md` first.
- This is a C++17 / Make / OpenCV 4.6.0 / EGL / OpenGL 3.3 Core project for Ubuntu.
- Preserve user changes. The code under `reference/` is an archived prototype; record any intentional changes there.
- Begin the new implementation under `src/`, `include/`, `shaders/`, and `web/` as needed. Do not claim that the archived single-screen prototype already meets the new specification.
- Support stable surface IDs and N surfaces. Software validation for 1, 2, 3, and 4 surfaces is required. Do not hardcode A/B or two-element arrays.
- Keep all surfaces in one render cycle on the same immutable eye/scene snapshot. Maintain separate histories and previous matrices per surface.
- Do not reset the whole temporal history for ordinary camera motion. Reject invalid history per pixel. Keep curved mirror history separate from diffuse history.
- No mandatory head-mounted markers, stereo glasses, Unity, Vulkan, WebGPU, GLEW, or GLUT in the new core renderer. Legacy reference build dependencies are separate.
- Do not open `/dev/video0`, a display window, SSH, or a browser during cloud environment setup.
- Do not download a new face model on every startup. Use the pinned YuNet model described in SPEC once its actual file and hash have been verified.
- Never log credentials or include local calibration data in commits. No OpenAI API key is required for this project.
- Use `make test` for camera/GPU-independent configuration checks.
- Use `make doctor` to verify C++ and native dependencies.
- Use `make smoke-gl` for software EGL / GLSL / floating-point FBO validation. Its FPS is not a hardware benchmark.
- Use `make reference-build` to compile legacy prototypes.
- Run `make verify` after environment changes. Add meaningful checks as the implementation grows.
- Document unsupported or skipped tests explicitly. Real camera tracking, actual display geometry, network display skew, motion-to-photon latency, and Intel GPU performance require the user's Ubuntu/display setup.
- Follow milestones M0 through M7 in SPEC. Report exact commands, results, and remaining limitations. Do not stop after writing a plan when implementation is requested.

