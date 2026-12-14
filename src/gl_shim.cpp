#include "gl_shim.hpp"
#include "glsl_translate.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <atomic>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

// Minimal GL types. GLEW's headers are not included here on purpose.
using GLenum = unsigned int;
using GLuint = unsigned int;
using GLbitfield = unsigned int;
using GLint = int;
using GLsizei = int;
using GLfloat = float;
using GLchar = char;
using GLboolean = unsigned char;
using GLubyte = unsigned char;
using GLintptr = std::ptrdiff_t;
using GLsizeiptr = std::ptrdiff_t;
using GLint64 = std::int64_t;
using GLuint64 = std::uint64_t;
// Matches GLEW's definition (Geode's precompiled header pulls in glew.h).
using GLsync = struct __GLsync*;

#define GLC_API __stdcall

namespace {

constexpr GLenum GL_VERSION_ = 0x1F02;
constexpr GLenum GL_RENDERER_ = 0x1F01;
constexpr GLenum GL_EXTENSIONS_ = 0x1F03;
constexpr GLenum GL_VIEWPORT_ = 0x0BA2;
constexpr GLenum GL_SCISSOR_BOX_ = 0x0C10;
constexpr GLenum GL_MAX_VIEWPORT_DIMS_ = 0x0D3A;
constexpr GLenum GL_COLOR_WRITEMASK_ = 0x0C23;
constexpr GLenum GL_FRAGMENT_SHADER_ = 0x8B30;
constexpr GLenum GL_VERTEX_SHADER_ = 0x8B31;
constexpr GLenum GL_SHADER_TYPE_ = 0x8B4F;
constexpr GLenum GL_COMPILE_STATUS_ = 0x8B81;
constexpr GLenum GL_LINK_STATUS_ = 0x8B82;
constexpr GLenum GL_CURRENT_PROGRAM_ = 0x8B8D;
constexpr GLenum GL_READ_ONLY_ = 0x88B8;
constexpr GLenum GL_WRITE_ONLY_ = 0x88B9;
constexpr GLenum GL_READ_WRITE_ = 0x88BA;
constexpr GLbitfield GL_MAP_READ_BIT_ = 0x0001;
constexpr GLbitfield GL_MAP_WRITE_BIT_ = 0x0002;
constexpr GLenum GL_OBJECT_TYPE_ = 0x9112;
constexpr GLenum GL_SYNC_CONDITION_ = 0x9113;
constexpr GLenum GL_SYNC_STATUS_ = 0x9114;
constexpr GLenum GL_SYNC_FLAGS_ = 0x9115;
constexpr GLenum GL_SYNC_FENCE_ = 0x9116;
constexpr GLenum GL_SYNC_GPU_COMMANDS_COMPLETE_ = 0x9117;
constexpr GLenum GL_SIGNALED_ = 0x9119;
constexpr GLenum GL_ALREADY_SIGNALED_ = 0x911A;

// Locations handed out by glGetUniformLocation for uniforms without an
// explicit location in a program that also has explicit ones.
constexpr GLint kVirtualBase = 1024;

glcompat::LogFn g_logger = nullptr;

void logf(glcompat::LogLevel level, char const* fmt, ...) {
    if (!g_logger) return;
    char buf[2048];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    g_logger(level, buf);
}

void logLong(glcompat::LogLevel level, std::string const& text) {
    if (!g_logger) return;
    // Geode's log is happier with moderately sized lines.
    size_t start = 0;
    while (start < text.size()) {
        size_t end = text.find('\n', start);
        if (end == std::string::npos) end = text.size();
        g_logger(level, text.substr(start, end - start).c_str());
        start = end + 1;
    }
}

thread_local int t_internal = 0;

struct InternalScope {
    InternalScope() { ++t_internal; }
    ~InternalScope() { --t_internal; }
};

HMODULE opengl32() {
    static HMODULE mod = GetModuleHandleA("opengl32.dll");
    if (!mod) mod = GetModuleHandleA("opengl32.dll");
    return mod;
}

using PFN_wglGetProcAddress = PROC(WINAPI*)(LPCSTR);

// Looks up a GL function without going through our own filtering.
void* rawWglProc(char const* name) {
    static PFN_wglGetProcAddress fn = nullptr;
    if (!fn && opengl32()) fn = reinterpret_cast<PFN_wglGetProcAddress>(GetProcAddress(opengl32(), "wglGetProcAddress"));
    if (!fn) return nullptr;
    InternalScope scope;
    void* p = reinterpret_cast<void*>(fn(name));
    // Some drivers return small sentinel values instead of NULL.
    auto v = reinterpret_cast<std::intptr_t>(p);
    if (v == 0 || v == 1 || v == 2 || v == 3 || v == -1) return nullptr;
    return p;
}

void* opengl32Export(char const* name) {
    return opengl32() ? reinterpret_cast<void*>(GetProcAddress(opengl32(), name)) : nullptr;
}

// --- GLEW export table -----------------------------------------------------

struct GlewTable {
    HMODULE module = nullptr;
    std::unordered_map<std::string, void**> slots; // "glFoo" -> &__glewFoo
};

GlewTable& glewTable() {
    static GlewTable table;
    HMODULE mod = GetModuleHandleA("glew32.dll");
    if (mod != table.module) {
        table.module = mod;
        table.slots.clear();
        if (!mod) return table;

        auto base = reinterpret_cast<std::uint8_t*>(mod);
        auto dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
        auto nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
        auto const& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
        if (!dir.VirtualAddress) return table;
        auto exp = reinterpret_cast<IMAGE_EXPORT_DIRECTORY*>(base + dir.VirtualAddress);
        auto names = reinterpret_cast<DWORD*>(base + exp->AddressOfNames);
        auto ordinals = reinterpret_cast<WORD*>(base + exp->AddressOfNameOrdinals);
        auto funcs = reinterpret_cast<DWORD*>(base + exp->AddressOfFunctions);
        for (DWORD i = 0; i < exp->NumberOfNames; ++i) {
            char const* name = reinterpret_cast<char const*>(base + names[i]);
            // Function pointer variables look like "__glewBlitFramebuffer".
            if (std::strncmp(name, "__glew", 6) != 0) continue;
            if (!(name[6] >= 'A' && name[6] <= 'Z')) continue;
            DWORD rva = funcs[ordinals[i]];
            // Forwarded exports point inside the export directory.
            if (rva >= dir.VirtualAddress && rva < dir.VirtualAddress + dir.Size) continue;
            table.slots[std::string("gl") + (name + 6)] = reinterpret_cast<void**>(base + rva);
        }
    }
    return table;
}

void** glewSlot(std::string const& glName) {
    auto& t = glewTable();
    auto it = t.slots.find(glName);
    return it == t.slots.end() ? nullptr : it->second;
}

// Real implementation of a GL function: GLEW's pointer if it has one,
// otherwise wglGetProcAddress, otherwise an opengl32 export.
void* realProc(std::string const& name);
bool isOurWrapper(void* p);

// --- Real function pointers we call ourselves ------------------------------

#define GLC_REAL(ret, name, params) \
    using PFN_##name = ret(GLC_API*) params; \
    PFN_##name r_##name = nullptr;

GLC_REAL(GLubyte const*, GetString, (GLenum))
GLC_REAL(void, GetIntegerv, (GLenum, GLint*))
GLC_REAL(void, Flush, ())
GLC_REAL(void, Finish, ())
GLC_REAL(void*, MapBuffer, (GLenum, GLenum))
GLC_REAL(void, GetShaderiv, (GLuint, GLenum, GLint*))
GLC_REAL(void, GetShaderInfoLog, (GLuint, GLsizei, GLsizei*, GLchar*))
GLC_REAL(void, GetProgramiv, (GLuint, GLenum, GLint*))
GLC_REAL(void, GetProgramInfoLog, (GLuint, GLsizei, GLsizei*, GLchar*))
GLC_REAL(void, GetAttachedShaders, (GLuint, GLsizei, GLsizei*, GLuint*))
GLC_REAL(void, BindAttribLocation, (GLuint, GLuint, GLchar const*))

bool loadBasics() {
    if (!r_GetString) r_GetString = reinterpret_cast<PFN_GetString>(opengl32Export("glGetString"));
    if (!r_GetIntegerv) r_GetIntegerv = reinterpret_cast<PFN_GetIntegerv>(opengl32Export("glGetIntegerv"));
    if (!r_Flush) r_Flush = reinterpret_cast<PFN_Flush>(opengl32Export("glFlush"));
    if (!r_Finish) r_Finish = reinterpret_cast<PFN_Finish>(opengl32Export("glFinish"));
    return r_GetString && r_GetIntegerv && r_Flush && r_Finish;
}

void loadShaderBasics() {
    if (!r_MapBuffer) r_MapBuffer = reinterpret_cast<PFN_MapBuffer>(realProc("glMapBuffer"));
    if (!r_GetShaderiv) r_GetShaderiv = reinterpret_cast<PFN_GetShaderiv>(realProc("glGetShaderiv"));
    if (!r_GetShaderInfoLog) r_GetShaderInfoLog = reinterpret_cast<PFN_GetShaderInfoLog>(realProc("glGetShaderInfoLog"));
    if (!r_GetProgramiv) r_GetProgramiv = reinterpret_cast<PFN_GetProgramiv>(realProc("glGetProgramiv"));
    if (!r_GetProgramInfoLog) r_GetProgramInfoLog = reinterpret_cast<PFN_GetProgramInfoLog>(realProc("glGetProgramInfoLog"));
    if (!r_GetAttachedShaders) r_GetAttachedShaders = reinterpret_cast<PFN_GetAttachedShaders>(realProc("glGetAttachedShaders"));
    if (!r_BindAttribLocation) r_BindAttribLocation = reinterpret_cast<PFN_BindAttribLocation>(realProc("glBindAttribLocation"));
}

// --- Emulated GL 3 functions -----------------------------------------------

std::atomic<std::uintptr_t> g_syncCounter{0x1000};

GLsync GLC_API e_FenceSync(GLenum, GLbitfield) {
    if (r_Flush) r_Flush();
    return reinterpret_cast<GLsync>(g_syncCounter.fetch_add(16));
}
GLenum GLC_API e_ClientWaitSync(GLsync, GLbitfield, GLuint64) {
    if (r_Finish) r_Finish();
    return GL_ALREADY_SIGNALED_;
}
void GLC_API e_WaitSync(GLsync, GLbitfield, GLuint64) {}
void GLC_API e_DeleteSync(GLsync) {}
GLboolean GLC_API e_IsSync(GLsync s) { return s != nullptr; }
void GLC_API e_GetSynciv(GLsync, GLenum pname, GLsizei bufSize, GLsizei* length, GLint* values) {
    GLint v = 0;
    switch (pname) {
        case GL_OBJECT_TYPE_: v = GL_SYNC_FENCE_; break;
        case GL_SYNC_CONDITION_: v = GL_SYNC_GPU_COMMANDS_COMPLETE_; break;
        case GL_SYNC_STATUS_: if (r_Finish) r_Finish(); v = GL_SIGNALED_; break;
        case GL_SYNC_FLAGS_: v = 0; break;
        default: break;
    }
    if (values && bufSize > 0) values[0] = v;
    if (length) *length = 1;
}

void GLC_API e_GetInteger64v(GLenum pname, GLint64* data) {
    GLint tmp[16] = {};
    if (r_GetIntegerv) r_GetIntegerv(pname, tmp);
    int count = 1;
    if (pname == GL_VIEWPORT_ || pname == GL_SCISSOR_BOX_ || pname == GL_COLOR_WRITEMASK_) count = 4;
    else if (pname == GL_MAX_VIEWPORT_DIMS_) count = 2;
    for (int i = 0; i < count; ++i) data[i] = tmp[i];
}

std::vector<std::string>& extensionList() {
    static std::vector<std::string> list;
    if (list.empty() && r_GetString) {
        if (auto s = reinterpret_cast<char const*>(r_GetString(GL_EXTENSIONS_))) {
            std::string all = s;
            size_t start = 0;
            while (start < all.size()) {
                size_t end = all.find(' ', start);
                if (end == std::string::npos) end = all.size();
                if (end > start) list.push_back(all.substr(start, end - start));
                start = end + 1;
            }
        }
    }
    return list;
}

GLubyte const* GLC_API e_GetStringi(GLenum name, GLuint index) {
    if (name != GL_EXTENSIONS_) return nullptr;
    auto& list = extensionList();
    if (index >= list.size()) return nullptr;
    return reinterpret_cast<GLubyte const*>(list[index].c_str());
}

void* GLC_API e_MapBufferRange(GLenum target, GLintptr offset, GLsizeiptr, GLbitfield access) {
    if (!r_MapBuffer) return nullptr;
    GLenum mode = GL_READ_WRITE_;
    bool read = access & GL_MAP_READ_BIT_;
    bool write = access & GL_MAP_WRITE_BIT_;
    if (read && !write) mode = GL_READ_ONLY_;
    else if (write && !read) mode = GL_WRITE_ONLY_;
    auto base = static_cast<std::uint8_t*>(r_MapBuffer(target, mode));
    return base ? base + offset : nullptr;
}
void GLC_API e_FlushMappedBufferRange(GLenum, GLintptr, GLsizeiptr) {}

void GLC_API e_BindFragDataLocation(GLuint, GLuint, GLchar const*) {}
GLint GLC_API e_GetFragDataLocation(GLuint, GLchar const*) { return 0; }

// Sampler objects (GL 3.3) don't exist here. Texture parameters are used
// instead, which is what most code falls back to anyway.
std::atomic<GLuint> g_samplerCounter{1};
void GLC_API e_GenSamplers(GLsizei n, GLuint* ids) { for (GLsizei i = 0; i < n; ++i) ids[i] = g_samplerCounter++; }
void GLC_API e_DeleteSamplers(GLsizei, GLuint const*) {}
void GLC_API e_BindSampler(GLuint, GLuint) {}
void GLC_API e_SamplerParameteri(GLuint, GLenum, GLint) {}
void GLC_API e_SamplerParameterf(GLuint, GLenum, GLfloat) {}
void GLC_API e_SamplerParameteriv(GLuint, GLenum, GLint const*) {}
void GLC_API e_SamplerParameterfv(GLuint, GLenum, GLfloat const*) {}
GLboolean GLC_API e_IsSampler(GLuint s) { return s != 0; }

void GLC_API e_VertexAttribDivisor(GLuint, GLuint) {}

// Always use these emulations, even if a similarly named extension exists.
std::unordered_map<std::string, void*> const& emulateFirst() {
    static std::unordered_map<std::string, void*> m = {
        {"glFenceSync", reinterpret_cast<void*>(&e_FenceSync)},
        {"glClientWaitSync", reinterpret_cast<void*>(&e_ClientWaitSync)},
        {"glWaitSync", reinterpret_cast<void*>(&e_WaitSync)},
        {"glDeleteSync", reinterpret_cast<void*>(&e_DeleteSync)},
        {"glIsSync", reinterpret_cast<void*>(&e_IsSync)},
        {"glGetSynciv", reinterpret_cast<void*>(&e_GetSynciv)},
        {"glGetInteger64v", reinterpret_cast<void*>(&e_GetInteger64v)},
        {"glGetStringi", reinterpret_cast<void*>(&e_GetStringi)},
        {"glMapBufferRange", reinterpret_cast<void*>(&e_MapBufferRange)},
        {"glFlushMappedBufferRange", reinterpret_cast<void*>(&e_FlushMappedBufferRange)},
    };
    return m;
}

// Use these only if no extension provides the function.
std::unordered_map<std::string, void*> const& emulateLast() {
    static std::unordered_map<std::string, void*> m = {
        {"glBindFragDataLocation", reinterpret_cast<void*>(&e_BindFragDataLocation)},
        {"glGetFragDataLocation", reinterpret_cast<void*>(&e_GetFragDataLocation)},
        {"glGenSamplers", reinterpret_cast<void*>(&e_GenSamplers)},
        {"glDeleteSamplers", reinterpret_cast<void*>(&e_DeleteSamplers)},
        {"glBindSampler", reinterpret_cast<void*>(&e_BindSampler)},
        {"glSamplerParameteri", reinterpret_cast<void*>(&e_SamplerParameteri)},
        {"glSamplerParameterf", reinterpret_cast<void*>(&e_SamplerParameterf)},
        {"glSamplerParameteriv", reinterpret_cast<void*>(&e_SamplerParameteriv)},
        {"glSamplerParameterfv", reinterpret_cast<void*>(&e_SamplerParameterfv)},
        {"glIsSampler", reinterpret_cast<void*>(&e_IsSampler)},
        {"glVertexAttribDivisor", reinterpret_cast<void*>(&e_VertexAttribDivisor)},
    };
    return m;
}

// Core names whose extension equivalent has a different name.
std::unordered_map<std::string, std::string> const& aliases() {
    static std::unordered_map<std::string, std::string> m = {
        {"glColorMaski", "glColorMaskIndexedEXT"},
        {"glEnablei", "glEnableIndexedEXT"},
        {"glDisablei", "glDisableIndexedEXT"},
        {"glIsEnabledi", "glIsEnabledIndexedEXT"},
        {"glGetIntegeri_v", "glGetIntegerIndexedvEXT"},
        {"glGetBooleani_v", "glGetBooleanIndexedvEXT"},
    };
    return m;
}

void* lookupCandidate(std::string const& name) {
    if (auto slot = glewSlot(name); slot && *slot && !isOurWrapper(*slot)) return *slot;
    return rawWglProc(name.c_str());
}

// Finds a stand-in for a core GL function the driver doesn't expose.
void* resolveFallback(std::string const& name, char const** how) {
    if (name.size() < 3 || name.compare(0, 2, "gl") != 0) return nullptr;

    if (auto it = emulateFirst().find(name); it != emulateFirst().end()) {
        *how = "emulated";
        return it->second;
    }
    if (auto it = aliases().find(name); it != aliases().end()) {
        if (auto p = lookupCandidate(it->second)) {
            *how = "alias";
            return p;
        }
    }
    static char const* suffixes[] = {"ARB", "EXT", "APPLE"};
    for (auto suffix : suffixes) {
        if (auto p = lookupCandidate(name + suffix)) {
            *how = suffix;
            return p;
        }
    }
    if (auto it = emulateLast().find(name); it != emulateLast().end()) {
        *how = "stub";
        return it->second;
    }
    return nullptr;
}

void* realProc(std::string const& name) {
    if (auto slot = glewSlot(name); slot && *slot && !isOurWrapper(*slot)) return *slot;
    if (auto p = rawWglProc(name.c_str())) return p;
    return opengl32Export(name.c_str());
}

// --- Shader and program tracking --------------------------------------------

struct ShaderInfo {
    glcompat::ShaderStage stage;
    bool translated = false;
    std::string translatedSource;
    std::map<std::string, int> attribLocations;
    std::map<int, std::string> uniformLocations;
    std::map<std::string, int> samplerBindings;
};

struct ProgramInfo {
    GLuint id = 0;
    std::unordered_map<GLint, GLint> explicitToReal;
    std::unordered_map<std::string, GLint> explicitByName;
};

std::unordered_map<GLuint, ShaderInfo> g_shaders;
std::unordered_map<GLuint, ProgramInfo> g_programs;
ProgramInfo* g_current = nullptr;
int g_translatedCount = 0;

ProgramInfo* findProgram(GLuint id) {
    if (g_programs.empty()) return nullptr;
    auto it = g_programs.find(id);
    return it == g_programs.end() ? nullptr : &it->second;
}

// --- Wrapped GL functions ----------------------------------------------------

// Declares r_<name> (the real function) and w_<name> (our wrapper).
#define GLC_WRAP_DECL(ret, name, params) \
    using PFN_##name = ret(GLC_API*) params; \
    PFN_##name r_##name = nullptr; \
    ret GLC_API w_##name params;

GLC_WRAP_DECL(void, ShaderSource, (GLuint, GLsizei, GLchar const* const*, GLint const*))
GLC_WRAP_DECL(void, CompileShader, (GLuint))
GLC_WRAP_DECL(void, LinkProgram, (GLuint))
GLC_WRAP_DECL(void, UseProgram, (GLuint))
GLC_WRAP_DECL(void, DeleteProgram, (GLuint))
GLC_WRAP_DECL(GLint, GetUniformLocation, (GLuint, GLchar const*))

GLint remapLocation(GLint loc) {
    ProgramInfo* p = g_current;
    if (!p || loc < 0) return loc;
    // Make sure the program we think is bound really is (someone may have
    // bound another program through a pointer we don't wrap).
    GLint cur = 0;
    r_GetIntegerv(GL_CURRENT_PROGRAM_, &cur);
    if (static_cast<GLuint>(cur) != p->id) {
        p = g_current = findProgram(static_cast<GLuint>(cur));
        if (!p) return loc;
    }
    if (loc >= kVirtualBase) return loc - kVirtualBase;
    auto it = p->explicitToReal.find(loc);
    return it == p->explicitToReal.end() ? -1 : it->second;
}

#define GLC_UNPACK(...) __VA_ARGS__

// Every glUniform* takes the location first. The wrappers remap it.
#define GLC_UNIFORM_LIST(X) \
    X(Uniform1f, (GLfloat a), (a)) \
    X(Uniform2f, (GLfloat a, GLfloat b), (a, b)) \
    X(Uniform3f, (GLfloat a, GLfloat b, GLfloat c), (a, b, c)) \
    X(Uniform4f, (GLfloat a, GLfloat b, GLfloat c, GLfloat d), (a, b, c, d)) \
    X(Uniform1i, (GLint a), (a)) \
    X(Uniform2i, (GLint a, GLint b), (a, b)) \
    X(Uniform3i, (GLint a, GLint b, GLint c), (a, b, c)) \
    X(Uniform4i, (GLint a, GLint b, GLint c, GLint d), (a, b, c, d)) \
    X(Uniform1ui, (GLuint a), (a)) \
    X(Uniform2ui, (GLuint a, GLuint b), (a, b)) \
    X(Uniform3ui, (GLuint a, GLuint b, GLuint c), (a, b, c)) \
    X(Uniform4ui, (GLuint a, GLuint b, GLuint c, GLuint d), (a, b, c, d)) \
    X(Uniform1fv, (GLsizei n, GLfloat const* v), (n, v)) \
    X(Uniform2fv, (GLsizei n, GLfloat const* v), (n, v)) \
    X(Uniform3fv, (GLsizei n, GLfloat const* v), (n, v)) \
    X(Uniform4fv, (GLsizei n, GLfloat const* v), (n, v)) \
    X(Uniform1iv, (GLsizei n, GLint const* v), (n, v)) \
    X(Uniform2iv, (GLsizei n, GLint const* v), (n, v)) \
    X(Uniform3iv, (GLsizei n, GLint const* v), (n, v)) \
    X(Uniform4iv, (GLsizei n, GLint const* v), (n, v)) \
    X(Uniform1uiv, (GLsizei n, GLuint const* v), (n, v)) \
    X(Uniform2uiv, (GLsizei n, GLuint const* v), (n, v)) \
    X(Uniform3uiv, (GLsizei n, GLuint const* v), (n, v)) \
    X(Uniform4uiv, (GLsizei n, GLuint const* v), (n, v)) \
    X(UniformMatrix2fv, (GLsizei n, GLboolean t, GLfloat const* v), (n, t, v)) \
    X(UniformMatrix3fv, (GLsizei n, GLboolean t, GLfloat const* v), (n, t, v)) \
    X(UniformMatrix4fv, (GLsizei n, GLboolean t, GLfloat const* v), (n, t, v)) \
    X(UniformMatrix2x3fv, (GLsizei n, GLboolean t, GLfloat const* v), (n, t, v)) \
    X(UniformMatrix3x2fv, (GLsizei n, GLboolean t, GLfloat const* v), (n, t, v)) \
    X(UniformMatrix2x4fv, (GLsizei n, GLboolean t, GLfloat const* v), (n, t, v)) \
    X(UniformMatrix4x2fv, (GLsizei n, GLboolean t, GLfloat const* v), (n, t, v)) \
    X(UniformMatrix3x4fv, (GLsizei n, GLboolean t, GLfloat const* v), (n, t, v)) \
    X(UniformMatrix4x3fv, (GLsizei n, GLboolean t, GLfloat const* v), (n, t, v))

#define GLC_DEFINE_UNIFORM(name, params, args) \
    using PFN_##name = void(GLC_API*)(GLint, GLC_UNPACK params); \
    PFN_##name r_##name = nullptr; \
    void GLC_API w_##name(GLint loc, GLC_UNPACK params) { \
        if (r_##name) r_##name(remapLocation(loc), GLC_UNPACK args); \
    }
GLC_UNIFORM_LIST(GLC_DEFINE_UNIFORM)

void GLC_API w_ShaderSource(GLuint shader, GLsizei count, GLchar const* const* strings, GLint const* lengths) {
    std::string src;
    for (GLsizei i = 0; i < count; ++i) {
        if (!strings[i]) continue;
        if (lengths && lengths[i] >= 0) src.append(strings[i], static_cast<size_t>(lengths[i]));
        else src.append(strings[i]);
    }

    if (!glcompat::needsTranslation(src)) {
        g_shaders.erase(shader);
        r_ShaderSource(shader, count, strings, lengths);
        return;
    }

    GLint type = 0;
    if (r_GetShaderiv) r_GetShaderiv(shader, GL_SHADER_TYPE_, &type);
    auto stage = type == GL_VERTEX_SHADER_ ? glcompat::ShaderStage::Vertex
        : type == GL_FRAGMENT_SHADER_ ? glcompat::ShaderStage::Fragment
        : glcompat::ShaderStage::Other;

    auto t = glcompat::translateToGLSL120(src, stage);
    ShaderInfo info;
    info.stage = stage;
    info.translated = t.translated;
    info.translatedSource = t.source;
    info.attribLocations = std::move(t.attribLocations);
    info.uniformLocations = std::move(t.uniformLocations);
    info.samplerBindings = std::move(t.samplerBindings);

    if (++g_translatedCount <= 64) {
        logf(glcompat::LogLevel::Info, "Translated %s shader %u from GLSL %d to 1.20 (%zu attrib, %zu uniform locations)",
            stage == glcompat::ShaderStage::Vertex ? "vertex" : stage == glcompat::ShaderStage::Fragment ? "fragment" : "other",
            shader, glcompat::glslVersionOf(src), info.attribLocations.size(), info.uniformLocations.size());
    }

    char const* ptr = info.translatedSource.c_str();
    g_shaders[shader] = std::move(info);
    r_ShaderSource(shader, 1, &ptr, nullptr);
}

void GLC_API w_CompileShader(GLuint shader) {
    r_CompileShader(shader);
    auto it = g_shaders.find(shader);
    if (it == g_shaders.end() || !r_GetShaderiv) return;
    GLint ok = 1;
    r_GetShaderiv(shader, GL_COMPILE_STATUS_, &ok);
    if (ok) return;
    std::string log(4096, '\0');
    GLsizei len = 0;
    if (r_GetShaderInfoLog) r_GetShaderInfoLog(shader, static_cast<GLsizei>(log.size()), &len, log.data());
    log.resize(len > 0 ? static_cast<size_t>(len) : 0);
    logf(glcompat::LogLevel::Error, "Translated shader %u failed to compile:", shader);
    logLong(glcompat::LogLevel::Error, log);
    logLong(glcompat::LogLevel::Error, "--- translated source ---\n" + it->second.translatedSource);
}

void GLC_API w_LinkProgram(GLuint program) {
    GLuint shaders[32];
    GLsizei n = 0;
    if (r_GetAttachedShaders) r_GetAttachedShaders(program, 32, &n, shaders);

    std::map<int, std::string> uniformLocations;
    std::map<std::string, int> samplerBindings;
    bool anyTranslated = false;
    for (GLsizei i = 0; i < n; ++i) {
        auto it = g_shaders.find(shaders[i]);
        if (it == g_shaders.end()) continue;
        anyTranslated = true;
        if (r_BindAttribLocation) {
            for (auto const& [name, loc] : it->second.attribLocations) {
                r_BindAttribLocation(program, static_cast<GLuint>(loc), name.c_str());
            }
        }
        for (auto const& [loc, name] : it->second.uniformLocations) uniformLocations[loc] = name;
        for (auto const& [name, unit] : it->second.samplerBindings) samplerBindings[name] = unit;
    }

    r_LinkProgram(program);

    bool wasCurrent = g_current && g_current->id == program;
    if (g_current && g_current->id == program) g_current = nullptr;
    g_programs.erase(program);

    if (!anyTranslated) return;

    GLint ok = 0;
    if (r_GetProgramiv) r_GetProgramiv(program, GL_LINK_STATUS_, &ok);
    if (!ok) {
        std::string log(4096, '\0');
        GLsizei len = 0;
        if (r_GetProgramInfoLog) r_GetProgramInfoLog(program, static_cast<GLsizei>(log.size()), &len, log.data());
        log.resize(len > 0 ? static_cast<size_t>(len) : 0);
        logf(glcompat::LogLevel::Error, "Program %u with translated shaders failed to link:", program);
        logLong(glcompat::LogLevel::Error, log);
        return;
    }

    if (!uniformLocations.empty()) {
        ProgramInfo info;
        info.id = program;
        for (auto const& [loc, name] : uniformLocations) {
            info.explicitToReal[loc] = r_GetUniformLocation(program, name.c_str());
            info.explicitByName[name] = loc;
        }
        auto& stored = g_programs[program] = std::move(info);
        if (wasCurrent) g_current = &stored;
    }

    if (!samplerBindings.empty() && r_UseProgram && r_Uniform1i) {
        GLint prev = 0;
        r_GetIntegerv(GL_CURRENT_PROGRAM_, &prev);
        r_UseProgram(program);
        for (auto const& [name, unit] : samplerBindings) {
            GLint loc = r_GetUniformLocation(program, name.c_str());
            if (loc >= 0) r_Uniform1i(loc, unit);
        }
        r_UseProgram(static_cast<GLuint>(prev));
    }
}

void GLC_API w_UseProgram(GLuint program) {
    r_UseProgram(program);
    g_current = findProgram(program);
}

void GLC_API w_DeleteProgram(GLuint program) {
    r_DeleteProgram(program);
    if (g_current && g_current->id == program) g_current = nullptr;
    g_programs.erase(program);
}

GLint GLC_API w_GetUniformLocation(GLuint program, GLchar const* name) {
    ProgramInfo* p = findProgram(program);
    if (!p || !name) return r_GetUniformLocation(program, name);
    auto it = p->explicitByName.find(name);
    if (it == p->explicitByName.end()) it = p->explicitByName.find(std::string(name) + "[0]");
    if (it != p->explicitByName.end()) return it->second;
    GLint real = r_GetUniformLocation(program, name);
    return real < 0 ? real : real + kVirtualBase;
}

struct WrapEntry {
    char const* name;
    void** real;
    void* wrapper;
};

std::vector<WrapEntry> const& wrapEntries() {
    static std::vector<WrapEntry> entries = [] {
        std::vector<WrapEntry> e = {
            {"glShaderSource", reinterpret_cast<void**>(&r_ShaderSource), reinterpret_cast<void*>(&w_ShaderSource)},
            {"glCompileShader", reinterpret_cast<void**>(&r_CompileShader), reinterpret_cast<void*>(&w_CompileShader)},
            {"glLinkProgram", reinterpret_cast<void**>(&r_LinkProgram), reinterpret_cast<void*>(&w_LinkProgram)},
            {"glUseProgram", reinterpret_cast<void**>(&r_UseProgram), reinterpret_cast<void*>(&w_UseProgram)},
            {"glDeleteProgram", reinterpret_cast<void**>(&r_DeleteProgram), reinterpret_cast<void*>(&w_DeleteProgram)},
            {"glGetUniformLocation", reinterpret_cast<void**>(&r_GetUniformLocation), reinterpret_cast<void*>(&w_GetUniformLocation)},
        };
#define GLC_UNIFORM_ENTRY(name, params, args) \
        e.push_back({"gl" #name, reinterpret_cast<void**>(&r_##name), reinterpret_cast<void*>(&w_##name)});
        GLC_UNIFORM_LIST(GLC_UNIFORM_ENTRY)
#undef GLC_UNIFORM_ENTRY
        return e;
    }();
    return entries;
}

WrapEntry const* findWrap(char const* name) {
    static std::unordered_map<std::string, WrapEntry const*> byName = [] {
        std::unordered_map<std::string, WrapEntry const*> m;
        for (auto const& e : wrapEntries()) m[e.name] = &e;
        return m;
    }();
    auto it = byName.find(name);
    return it == byName.end() ? nullptr : it->second;
}

bool isOurWrapper(void* p) {
    for (auto const& e : wrapEntries()) if (e.wrapper == p) return true;
    return false;
}

// Makes sure every wrapper has a real function to call, even if it was
// handed out before GLEW was patched.
void loadWrapReals() {
    for (auto const& e : wrapEntries()) {
        if (*e.real) continue;
        void* p = realProc(e.name);
        if (p && !isOurWrapper(p)) *e.real = p;
    }
}

// True for names like glFooEXT / glBarARB / glBazNV.
bool looksVendorSpecific(std::string const& name) {
    size_t n = name.size();
    size_t upper = 0;
    while (upper < n && name[n - 1 - upper] >= 'A' && name[n - 1 - upper] <= 'Z') ++upper;
    if (upper >= 2) return true;
    // e.g. glFoo3DFX, glBar2SGIS
    return false;
}

// Small fixed ring of the most recent lookups that came back NULL, readable
// from the crash handler without allocating.
constexpr int kMissingSlots = 8;
char g_missing[kMissingSlots][64] = {};
std::atomic<int> g_missingNext{0};
std::set<std::string> g_missingLogged;

void noteMissing(char const* name) {
    int i = g_missingNext.fetch_add(1) % kMissingSlots;
    std::snprintf(g_missing[i], sizeof(g_missing[i]), "%s", name);
    if (g_missingLogged.insert(name).second && g_missingLogged.size() < 200) {
        logf(glcompat::LogLevel::Warn, "wglGetProcAddress(%s) returned NULL and no fallback exists", name);
    }
}

int g_legacy = -1;
bool g_patchedOnce = false;

} // namespace

namespace glcompat {

void setLogger(LogFn fn) { g_logger = fn; }

bool isInternalLookup() { return t_internal > 0; }

int recentMissing(char const** out, int max) {
    int next = g_missingNext.load();
    int count = 0;
    for (int k = 1; k <= kMissingSlots && count < max; ++k) {
        int i = next - k;
        if (i < 0) break;
        char const* s = g_missing[i % kMissingSlots];
        if (s[0]) out[count++] = s;
    }
    return count;
}

bool isLegacyContext() {
    if (g_legacy >= 0) return g_legacy == 1;
    if (!loadBasics()) return false;
    if (!wglGetCurrentContext()) return false;
    auto version = reinterpret_cast<char const*>(r_GetString(GL_VERSION_));
    if (!version) return false;
    int major = std::atoi(version);
    g_legacy = major > 0 && major < 3 ? 1 : 0;
    auto renderer = reinterpret_cast<char const*>(r_GetString(GL_RENDERER_));
    logf(LogLevel::Info, "OpenGL %s (%s): %s", version, renderer ? renderer : "?",
        g_legacy ? "legacy context, compatibility layer active" : "nothing to do");
    return g_legacy == 1;
}

void patchGlew() {
    if (!isLegacyContext()) return;
    InternalScope scope;
    auto& table = glewTable();
    if (!table.module) {
        logf(LogLevel::Warn, "glew32.dll is not loaded; only wglGetProcAddress users are covered");
        return;
    }
    loadShaderBasics();

    // 1. Fill missing GL 3 functions.
    int filled = 0;
    std::string filledNames;
    std::vector<std::string> missing;
    for (auto const& [name, slot] : table.slots) {
        if (*slot) continue;
        char const* how = "";
        if (void* p = resolveFallback(name, &how)) {
            *slot = p;
            ++filled;
            if (filledNames.size() < 3000) filledNames += name + "(" + how + ") ";
        }
    }

    loadWrapReals();

    // 2. Install wrappers.
    int wrapped = 0;
    for (auto const& e : wrapEntries()) {
        void** slot = glewSlot(e.name);
        if (!slot || !*slot || *slot == e.wrapper) continue;
        // Never replace a real pointer we already have: if another mod has
        // wrapped this slot in the meantime, taking theirs as "real" could
        // make the two wrappers call each other forever.
        if (!*e.real && !isOurWrapper(*slot)) *e.real = *slot;
        *slot = e.wrapper;
        ++wrapped;
    }

    if (filled || wrapped) {
        logf(LogLevel::Info, "Patched GLEW: filled %d missing functions, wrapped %d", filled, wrapped);
        if (!filledNames.empty()) logLong(LogLevel::Debug, "Filled: " + filledNames);
    }
    // Report core-looking functions that are still missing.
    std::string stillMissing;
    int missingCount = 0;
    for (auto const& [name, slot] : table.slots) {
        if (*slot || looksVendorSpecific(name)) continue;
        ++missingCount;
        if (stillMissing.size() < 3000) stillMissing += name + " ";
    }
    if (missingCount) {
        logf(LogLevel::Info, "%d core GL functions are still unavailable:", missingCount);
        logLong(LogLevel::Info, stillMissing);
    }
    g_patchedOnce = true;
}

void onFrame() {
    if (g_patchedOnce || g_legacy == 0) return;
    patchGlew();
}

void* filterGetProcAddress(char const* name, void* original) {
    if (t_internal > 0 || !name || g_legacy == 0) return original;
    if (!isLegacyContext()) return original;

    InternalScope scope;
    std::string n = name;
    if (auto const* wrap = findWrap(name)) {
        void* real = original;
        if (!real) {
            char const* how = "";
            real = resolveFallback(n, &how);
        }
        if (!real) return nullptr;
        if (!*wrap->real && !isOurWrapper(real)) *wrap->real = real;
        loadShaderBasics();
        loadWrapReals();
        return wrap->wrapper;
    }
    if (original) return original;

    char const* how = "";
    void* p = resolveFallback(n, &how);
    if (p) logf(LogLevel::Debug, "wglGetProcAddress(%s): using %s fallback", name, how);
    else if (!looksVendorSpecific(n)) noteMissing(name);
    return p;
}

} // namespace glcompat
