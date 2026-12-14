#include "crash_trace.hpp"
#include "gl_shim.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <cwchar>

namespace {

wchar_t g_reportPath[MAX_PATH * 2] = {};
volatile LONG g_reported = 0;

void appendToReport(char const* text, size_t len) {
    if (!g_reportPath[0]) return;
    HANDLE f = CreateFileW(g_reportPath, FILE_APPEND_DATA, FILE_SHARE_READ, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    WriteFile(f, text, static_cast<DWORD>(len), &written, nullptr);
    CloseHandle(f);
}

// Formats "module.dll+0x1234" (or the raw address) into buf.
void describeAddress(std::uintptr_t addr, char* buf, size_t size) {
    HMODULE mod = nullptr;
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCSTR>(addr), &mod) && mod) {
        char path[MAX_PATH] = {};
        GetModuleFileNameA(mod, path, MAX_PATH);
        char const* name = path;
        for (char const* p = path; *p; ++p) if (*p == '\\' || *p == '/') name = p + 1;
        std::snprintf(buf, size, "%s+0x%llx", name,
            static_cast<unsigned long long>(addr - reinterpret_cast<std::uintptr_t>(mod)));
    }
    else {
        std::snprintf(buf, size, "0x%llx (no module)", static_cast<unsigned long long>(addr));
    }
}

bool isExecutable(std::uintptr_t addr) {
    MEMORY_BASIC_INFORMATION mbi;
    if (!VirtualQuery(reinterpret_cast<void*>(addr), &mbi, sizeof(mbi))) return false;
    if (mbi.State != MEM_COMMIT) return false;
    DWORD p = mbi.Protect & 0xFF;
    return p == PAGE_EXECUTE || p == PAGE_EXECUTE_READ || p == PAGE_EXECUTE_READWRITE || p == PAGE_EXECUTE_WRITECOPY;
}

bool isReadable(std::uintptr_t addr) {
    MEMORY_BASIC_INFORMATION mbi;
    if (!VirtualQuery(reinterpret_cast<void*>(addr), &mbi, sizeof(mbi))) return false;
    if (mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS))) return false;
    return true;
}

LONG CALLBACK crashTraceHandler(EXCEPTION_POINTERS* info) {
    auto rec = info->ExceptionRecord;
    auto ctx = info->ContextRecord;
    bool nullCall = rec->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && ctx->Rip < 0x10000;
    bool overflow = rec->ExceptionCode == EXCEPTION_STACK_OVERFLOW;
    if (!nullCall && !overflow) return EXCEPTION_CONTINUE_SEARCH;
    // Only report the first one; later ones are usually fallout.
    if (InterlockedExchange(&g_reported, 1) != 0) return EXCEPTION_CONTINUE_SEARCH;

    if (overflow) {
        // Very little stack is left here, so keep it minimal.
        static char const msg[] =
            "\r\n=== GL Compat crash trace: stack overflow. Often two hooks calling each other forever. ===\r\n";
        appendToReport(msg, sizeof(msg) - 1);
        return EXCEPTION_CONTINUE_SEARCH;
    }

    char buf[4096];
    int len = 0;
    auto add = [&](char const* fmt, auto... args) {
        if (len < static_cast<int>(sizeof(buf)) - 1) {
            int n = std::snprintf(buf + len, sizeof(buf) - len, fmt, args...);
            if (n > 0) len += n;
            if (len > static_cast<int>(sizeof(buf)) - 1) len = sizeof(buf) - 1;
        }
    };

    SYSTEMTIME t;
    GetLocalTime(&t);
    add("\r\n=== GL Compat crash trace %04d-%02d-%02d %02d:%02d:%02d ===\r\n",
        t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    add("Exception %08lx at rip=0x%llx, thread %lu\r\n", static_cast<unsigned long>(rec->ExceptionCode),
        static_cast<unsigned long long>(ctx->Rip), GetCurrentThreadId());

    // Return addresses on the stack, starting with the caller of the NULL
    // function ([rsp] right after the call).
    add("Return addresses on the stack (newest first):\r\n");
    auto sp = static_cast<std::uintptr_t>(ctx->Rsp);
    int found = 0;
    for (int i = 0; i < 512 && found < 24; ++i) {
        std::uintptr_t slot = sp + i * sizeof(std::uintptr_t);
        if ((i == 0 || (slot & 0xFFF) == 0) && !isReadable(slot)) break;
        std::uintptr_t value = *reinterpret_cast<std::uintptr_t*>(slot);
        if (value < 0x10000 || !isExecutable(value)) continue;
        char where[MAX_PATH + 32];
        describeAddress(value, where, sizeof(where));
        add("  [rsp+0x%x] %s\r\n", i * 8, where);
        ++found;
    }

    char const* missing[8];
    int n = glcompat::recentMissing(missing, 8);
    if (n > 0) {
        add("GL functions that were looked up and not found (newest first):\r\n");
        for (int i = 0; i < n; ++i) add("  %s\r\n", missing[i]);
    }

    appendToReport(buf, static_cast<size_t>(len));
    OutputDebugStringA(buf);
    return EXCEPTION_CONTINUE_SEARCH;
}

} // namespace

namespace glcompat {

void installCrashTrace() {
    // <game folder>\geode\logs\gl-compat-crash.txt
    wchar_t exe[MAX_PATH] = {};
    DWORD n = GetModuleFileNameW(nullptr, exe, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return;
    wchar_t* slash = std::wcsrchr(exe, L'\\');
    if (!slash) return;
    *(slash + 1) = 0;
    std::swprintf(g_reportPath, sizeof(g_reportPath) / sizeof(wchar_t), L"%lsgeode\\logs\\gl-compat-crash.txt", exe);

    // First in line, so we see the exception before anyone else swallows or
    // rewrites it.
    AddVectoredExceptionHandler(1, &crashTraceHandler);
}

} // namespace glcompat
