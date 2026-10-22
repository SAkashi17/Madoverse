#pragma once

// The OpenGL 3.3 Core declarations: Mesa's glcorearb.h on Linux, the system's gl3.h on macOS
// (a 4.1 Core context through CGL). Only 3.3 functions are used, so both declare everything.
#if defined(__APPLE__)
#define GL_SILENCE_DEPRECATION 1
#include <OpenGL/gl3.h>
#else
#define GL_GLEXT_PROTOTYPES 1
#include <GL/glcorearb.h>
#endif
