#pragma once

namespace glcompat {

// Installs a vectored exception handler that writes a short report to
// geode/logs/gl-compat-crash.txt when the game calls a NULL function pointer
// or overflows its stack. Those crashes often leave Geode's own crash log
// empty (no stack trace) or missing, and a missing GL function is the usual
// cause on OpenGL 2.1. The handler never handles the exception itself.
void installCrashTrace();

} // namespace glcompat
