PYTHON ?= python3

.PHONY: help test doctor smoke-gl reference-build verify clean

help:
	@echo 'test             Validate 1/2/3/4-surface sample layouts'
	@echo 'doctor           Check C++17, OpenCV 4.6, EGL and GL development tools'
	@echo 'smoke-gl         Render a pixel with software EGL + GLSL 3.3 + RGBA32F FBO'
	@echo 'reference-build  Build both archived C++ prototypes'
	@echo 'verify           Run all environment checks'

test:
	$(PYTHON) -m unittest discover -s tests -v

doctor:
	$(PYTHON) scripts/check_environment.py --require-dev --output artifacts/environment.json

smoke-gl:
	$(PYTHON) scripts/gl_smoke.py --software --output artifacts/gl-smoke.json

reference-build:
	$(MAKE) -C reference/path_tracing_demo
	$(MAKE) -C reference/portal_path_tracing

verify: test doctor smoke-gl reference-build

clean:
	$(MAKE) -C reference/path_tracing_demo clean
	$(MAKE) -C reference/portal_path_tracing clean

