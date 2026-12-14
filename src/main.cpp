#include <Geode/Geode.hpp>
#include <Geode/modify/CCEGLView.hpp>

#include "crash_trace.hpp"
#include "gl_shim.hpp"

using namespace geode::prelude;

namespace {

void logToGeode(glcompat::LogLevel level, char const* message) {
    switch (level) {
        case glcompat::LogLevel::Debug: log::debug("{}", message); break;
        case glcompat::LogLevel::Info: log::info("{}", message); break;
        case glcompat::LogLevel::Warn: log::warn("{}", message); break;
        case glcompat::LogLevel::Error: log::error("{}", message); break;
    }
}

using WglGetProcAddressFn = PROC(WINAPI*)(LPCSTR);
WglGetProcAddressFn s_wglGetProcAddress = nullptr;

// opengl32!wglGetProcAddress. Covers mods that load GL themselves (for example
// Dear ImGui's bundled loader) instead of using the game's GLEW.
PROC WINAPI hookWglGetProcAddress(LPCSTR name) {
    // Calling the hooked address from inside the detour reaches the original.
    PROC original = s_wglGetProcAddress(name);
    if (glcompat::isInternalLookup()) return original;
    return reinterpret_cast<PROC>(glcompat::filterGetProcAddress(name, reinterpret_cast<void*>(original)));
}

using GlewInitFn = unsigned int(WINAPI*)();
GlewInitFn s_glewInit = nullptr;

// glew32!glewInit. GLEW resets its function table here, so patch it again.
unsigned int WINAPI hookGlewInit() {
    unsigned int result = s_glewInit();
    glcompat::patchGlew();
    return result;
}

} // namespace

$execute {
    glcompat::setLogger(&logToGeode);
    glcompat::installCrashTrace();

    if (HMODULE gl = GetModuleHandleA("opengl32.dll")) {
        if (auto addr = GetProcAddress(gl, "wglGetProcAddress")) {
            s_wglGetProcAddress = reinterpret_cast<WglGetProcAddressFn>(addr);
            auto res = Mod::get()->hook(reinterpret_cast<void*>(addr), &hookWglGetProcAddress, "opengl32.dll!wglGetProcAddress");
            if (!res) log::error("Couldn't hook wglGetProcAddress: {}", res.unwrapErr());
        }
    }
    else {
        log::warn("opengl32.dll isn't loaded yet");
    }

    if (HMODULE glew = GetModuleHandleA("glew32.dll")) {
        if (auto addr = GetProcAddress(glew, "glewInit")) {
            s_glewInit = reinterpret_cast<GlewInitFn>(addr);
            auto res = Mod::get()->hook(reinterpret_cast<void*>(addr), &hookGlewInit, "glew32.dll!glewInit");
            if (!res) log::error("Couldn't hook glewInit: {}", res.unwrapErr());
        }
    }
    else {
        log::warn("glew32.dll isn't loaded yet");
    }

    // If the game already made its GL context, patch right away so mods that
    // load after us see a complete function table.
    if (wglGetCurrentContext()) glcompat::patchGlew();
}

$on_game(ModsLoaded) {
    glcompat::onFrame();
}

class $modify(GLCompatEGLView, CCEGLView) {
    void swapBuffers() {
        glcompat::onFrame();
        CCEGLView::swapBuffers();
    }
};
