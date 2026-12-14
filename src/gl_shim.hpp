#pragma once

// OpenGL 3 compatibility layer for Geometry Dash running on an OpenGL 2.1
// context (CrossOver/Wine on macOS).
//
// This header deliberately avoids Geode and GLEW headers: gl_shim.cpp defines
// functions with the same names as GLEW's macros, so it is kept in its own
// translation unit.

namespace glcompat {

enum class LogLevel { Debug, Info, Warn, Error };
using LogFn = void (*)(LogLevel level, char const* message);

void setLogger(LogFn fn);

// True when the current GL context is older than 3.0. Returns false while no
// context is current.
bool isLegacyContext();

// Fills missing GL 3 entries in GLEW's function table and installs the shader
// translation wrappers. Safe to call more than once (for example after every
// glewInit). Does nothing on a GL 3.0+ context.
void patchGlew();

// Called once per frame. Patches GLEW the first time a legacy context is seen.
void onFrame();

// Used by the wglGetProcAddress hook: given the name a caller asked for and
// what the real wglGetProcAddress returned, returns what the caller should get.
void* filterGetProcAddress(char const* name, void* original);

// True while gl_shim is looking up functions itself, so the hook should pass
// results through untouched.
bool isInternalLookup();

// Fills `out` with up to `max` of the most recent GL names that resolved to
// NULL, newest first. Safe to call from a crash handler.
int recentMissing(char const** out, int max);

} // namespace glcompat
