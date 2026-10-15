CXX ?= g++
CXXFLAGS := -O2 -std=c++17 -Wall -Wextra -pthread $(shell pkg-config --cflags opencv4)
LDLIBS := $(shell pkg-config --libs opencv4) -lglut -lGLEW -lGL -pthread

portal_path_tracing: portal_path_tracing.cpp

clean:
	rm -f portal_path_tracing

.PHONY: clean
