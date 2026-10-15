#!/usr/bin/env python3
import argparse
import ctypes as C
import ctypes.util
import json
import os
from pathlib import Path


def smoke():
    egl = C.CDLL(ctypes.util.find_library("EGL") or "libEGL.so.1")
    def bind(name, result, arguments):
        function = getattr(egl, name)
        function.restype, function.argtypes = result, arguments
        return function
    ptr, integer, uint = C.c_void_p, C.c_int, C.c_uint
    initialize = bind("eglInitialize", uint, [ptr, C.POINTER(integer), C.POINTER(integer)])
    choose = bind("eglChooseConfig", uint, [ptr, C.POINTER(integer), C.POINTER(ptr), integer, C.POINTER(integer)])
    create_surface = bind("eglCreatePbufferSurface", ptr, [ptr, ptr, C.POINTER(integer)])
    create_context = bind("eglCreateContext", ptr, [ptr, ptr, ptr, C.POINTER(integer)])
    make_current = bind("eglMakeCurrent", uint, [ptr, ptr, ptr, ptr])
    get_proc = bind("eglGetProcAddress", ptr, [C.c_char_p])
    bind_api = bind("eglBindAPI", uint, [uint])
    error = bind("eglGetError", uint, [])
    destroy_surface = bind("eglDestroySurface", uint, [ptr, ptr])
    destroy_context = bind("eglDestroyContext", uint, [ptr, ptr])
    terminate = bind("eglTerminate", uint, [ptr])
    address = get_proc(b"eglGetPlatformDisplayEXT")
    if not address:
        raise RuntimeError("EGL surfaceless platform entry point unavailable")
    display = C.CFUNCTYPE(ptr, uint, ptr, C.POINTER(integer))(address)(0x31DD, None, None)
    major, minor = integer(), integer()
    if not display or not initialize(display, C.byref(major), C.byref(minor)):
        raise RuntimeError(f"surfaceless EGL initialize failed: {error():#x}")
    surface, context = None, None
    try:
        if not bind_api(0x30A2):
            raise RuntimeError("EGL OpenGL API unavailable")
        attributes = (integer * 13)(0x3033, 1, 0x3040, 8, 0x3024, 8, 0x3023, 8, 0x3022, 8, 0x3021, 8, 0x3038)
        config, count = ptr(), integer()
        if not choose(display, attributes, C.byref(config), 1, C.byref(count)) or not count.value:
            raise RuntimeError("No EGL pbuffer/OpenGL config")
        surface = create_surface(display, config, (integer * 5)(0x3057, 8, 0x3056, 8, 0x3038))
        context = create_context(display, config, None, (integer * 7)(0x3098, 3, 0x30FB, 3, 0x30FD, 1, 0x3038))
        if not surface or not context or not make_current(display, surface, surface, context):
            raise RuntimeError(f"OpenGL 3.3 core context failed: {error():#x}")

        def gl(name, result, arguments):
            location = get_proc(name.encode())
            if not location:
                raise RuntimeError(f"Missing {name}")
            return C.CFUNCTYPE(result, *arguments)(location)
        get_string = gl("glGetString", C.c_char_p, [uint])
        get_error = gl("glGetError", uint, [])
        report = {"egl_version": f"{major.value}.{minor.value}",
                  "vendor": get_string(0x1F00).decode(), "renderer": get_string(0x1F01).decode(),
                  "gl_version": get_string(0x1F02).decode(), "glsl_version": get_string(0x8B8C).decode()}
        create_shader = gl("glCreateShader", uint, [uint])
        shader_source = gl("glShaderSource", None, [uint, integer, C.POINTER(C.c_char_p), C.POINTER(integer)])
        compile_shader = gl("glCompileShader", None, [uint])
        shader_iv = gl("glGetShaderiv", None, [uint, uint, C.POINTER(integer)])
        shader_log = gl("glGetShaderInfoLog", None, [uint, integer, C.POINTER(integer), C.POINTER(C.c_char)])
        sources = [
            (0x8B31, b'#version 330 core\nconst vec2 p[3]=vec2[3](vec2(-1,-1),vec2(3,-1),vec2(-1,3));void main(){gl_Position=vec4(p[gl_VertexID],0,1);}\n'),
            (0x8B30, b'#version 330 core\nout vec4 color;void main(){color=vec4(0.25,0.5,0.75,1.0);}\n')]
        shaders = []
        for kind, source in sources:
            shader = create_shader(kind)
            shader_source(shader, 1, (C.c_char_p * 1)(source), None)
            compile_shader(shader)
            ok = integer()
            shader_iv(shader, 0x8B81, C.byref(ok))
            if not ok.value:
                message = C.create_string_buffer(8192)
                shader_log(shader, len(message), None, message)
                raise RuntimeError(message.value.decode())
            shaders.append(shader)
        program = gl("glCreateProgram", uint, [])()
        attach = gl("glAttachShader", None, [uint, uint])
        for shader in shaders:
            attach(program, shader)
        gl("glLinkProgram", None, [uint])(program)
        ok = integer()
        gl("glGetProgramiv", None, [uint, uint, C.POINTER(integer)])(program, 0x8B82, C.byref(ok))
        if not ok.value:
            message = C.create_string_buffer(8192)
            gl("glGetProgramInfoLog", None, [uint, integer, C.POINTER(integer), C.POINTER(C.c_char)])(program, len(message), None, message)
            raise RuntimeError(message.value.decode())
        gl("glUseProgram", None, [uint])(program)
        vao, texture, fbo = uint(), uint(), uint()
        gl("glGenVertexArrays", None, [integer, C.POINTER(uint)])(1, C.byref(vao))
        gl("glBindVertexArray", None, [uint])(vao)
        gl("glGenTextures", None, [integer, C.POINTER(uint)])(1, C.byref(texture))
        gl("glBindTexture", None, [uint, uint])(0x0DE1, texture)
        tex_parameter = gl("glTexParameteri", None, [uint, uint, integer])
        tex_parameter(0x0DE1, 0x2801, 0x2600)
        tex_parameter(0x0DE1, 0x2800, 0x2600)
        gl("glTexImage2D", None, [uint, integer, integer, integer, integer, integer, uint, uint, ptr])(0x0DE1, 0, 0x8814, 8, 8, 0, 0x1908, 0x1406, None)
        gl("glGenFramebuffers", None, [integer, C.POINTER(uint)])(1, C.byref(fbo))
        gl("glBindFramebuffer", None, [uint, uint])(0x8D40, fbo)
        gl("glFramebufferTexture2D", None, [uint, uint, uint, uint, integer])(0x8D40, 0x8CE0, 0x0DE1, texture, 0)
        status = gl("glCheckFramebufferStatus", uint, [uint])(0x8D40)
        if status != 0x8CD5:
            raise RuntimeError(f"RGBA32F framebuffer incomplete: {status:#x}")
        gl("glViewport", None, [integer, integer, integer, integer])(0, 0, 8, 8)
        gl("glDrawArrays", None, [uint, integer, integer])(4, 0, 3)
        pixels = (C.c_float * 4)()
        gl("glReadPixels", None, [integer, integer, integer, integer, uint, uint, ptr])(4, 4, 1, 1, 0x1908, 0x1406, pixels)
        code = get_error()
        if code:
            raise RuntimeError(f"OpenGL error: {code:#x}")
        expected = [0.25, 0.5, 0.75, 1.0]
        if any(abs(a-b) > 1e-5 for a, b in zip(pixels, expected)):
            raise RuntimeError(f"Unexpected float pixel: {list(pixels)}")
        report.update({"rgba32f_pixel": list(pixels), "ok": True,
                       "software_renderer": any(n in report["renderer"].lower() for n in ["llvmpipe", "softpipe", "swrast", "software"]),
                       "scope": "Environment smoke test, not the artwork or a performance benchmark"})
        return report
    finally:
        make_current(display, None, None, None)
        if context:
            destroy_context(display, context)
        if surface:
            destroy_surface(display, surface)
        terminate(display)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--software", action="store_true")
    parser.add_argument("--output")
    args = parser.parse_args()
    if args.software:
        os.environ["LIBGL_ALWAYS_SOFTWARE"] = "1"
    try:
        report = smoke()
    except (OSError, RuntimeError) as exc:
        report = {"ok": False, "error": str(exc)}
    text = json.dumps(report, ensure_ascii=False, indent=2)
    print(text)
    if args.output:
        destination = Path(args.output)
        destination.parent.mkdir(parents=True, exist_ok=True)
        destination.write_text(text + "\n")
    raise SystemExit(0 if report["ok"] else 1)

