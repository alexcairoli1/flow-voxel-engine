#include "crash_report.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <dbghelp.h>

#include <cstdio>
#include <cstring>

namespace {

void printFrame(HANDLE process, DWORD64 address) {
    char moduleName[MAX_PATH] = "?";
    HMODULE module = nullptr;
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCSTR>(address), &module)) {
        GetModuleFileNameA(module, moduleName, MAX_PATH);
    }
    const char* base = std::strrchr(moduleName, '\\');
    base = base != nullptr ? base + 1 : moduleName;
    alignas(SYMBOL_INFO) char symbolBuffer[sizeof(SYMBOL_INFO) + 256] = {};
    auto* symbol = reinterpret_cast<SYMBOL_INFO*>(symbolBuffer);
    symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
    symbol->MaxNameLen = 255;
    DWORD64 displacement = 0;
    IMAGEHLP_LINE64 line{};
    line.SizeOfStruct = sizeof(line);
    DWORD lineDisplacement = 0;
    const bool haveSymbol = SymFromAddr(process, address, &displacement, symbol) != FALSE;
    const bool haveLine = SymGetLineFromAddr64(process, address, &lineDisplacement, &line) != FALSE;
    std::fprintf(stderr, "    %s+0x%llx  %s", base,
                 static_cast<unsigned long long>(address - reinterpret_cast<DWORD64>(module)),
                 haveSymbol ? symbol->Name : "");
    if (haveLine) std::fprintf(stderr, "  (%s:%lu)", line.FileName, line.LineNumber);
    std::fprintf(stderr, "\n");
}

LONG CALLBACK crashHandler(EXCEPTION_POINTERS* info) {
    const DWORD code = info->ExceptionRecord->ExceptionCode;
    switch (code) {
    case EXCEPTION_ACCESS_VIOLATION:
    case EXCEPTION_ARRAY_BOUNDS_EXCEEDED:
    case EXCEPTION_DATATYPE_MISALIGNMENT:
    case EXCEPTION_ILLEGAL_INSTRUCTION:
    case EXCEPTION_IN_PAGE_ERROR:
    case EXCEPTION_INT_DIVIDE_BY_ZERO:
    case EXCEPTION_PRIV_INSTRUCTION:
    case EXCEPTION_STACK_OVERFLOW:
    case EXCEPTION_NONCONTINUABLE_EXCEPTION:
    case 0xC0000409:  // stack buffer overrun / fast fail
        break;
    default:
        return EXCEPTION_CONTINUE_SEARCH;  // C++ exceptions and the like
    }
    std::fflush(stdout);
    std::fprintf(stderr, "\nCRASH: exception 0x%08lx at address %p (thread %lu)\n", code,
                 info->ExceptionRecord->ExceptionAddress, GetCurrentThreadId());
    if (code == EXCEPTION_ACCESS_VIOLATION && info->ExceptionRecord->NumberParameters >= 2) {
        const ULONG_PTR kind = info->ExceptionRecord->ExceptionInformation[0];
        std::fprintf(stderr, "  %s address %p\n", kind == 0 ? "reading" : (kind == 1 ? "writing" : "executing"),
                     reinterpret_cast<void*>(info->ExceptionRecord->ExceptionInformation[1]));
    }
    HANDLE process = GetCurrentProcess();
    SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS);
    SymInitialize(process, nullptr, TRUE);
    std::fprintf(stderr, "  stack:\n");
    CONTEXT context = *info->ContextRecord;
    STACKFRAME64 frame{};
    frame.AddrPC.Offset = context.Rip;
    frame.AddrPC.Mode = AddrModeFlat;
    frame.AddrFrame.Offset = context.Rbp;
    frame.AddrFrame.Mode = AddrModeFlat;
    frame.AddrStack.Offset = context.Rsp;
    frame.AddrStack.Mode = AddrModeFlat;
    for (int i = 0; i < 32; ++i) {
        if (frame.AddrPC.Offset == 0) break;
        printFrame(process, frame.AddrPC.Offset);
        if (!StackWalk64(IMAGE_FILE_MACHINE_AMD64, process, GetCurrentThread(), &frame, &context, nullptr,
                         SymFunctionTableAccess64, SymGetModuleBase64, nullptr)) {
            break;
        }
    }
    std::fflush(stderr);
    TerminateProcess(process, 0xC0DE);
    return EXCEPTION_CONTINUE_SEARCH;
}

}  // namespace

void installCrashReporter() {
    // First in line, ahead of Tracy's handler (which suspends every thread and
    // waits for a profiler, so a crash looks like a silent freeze).
    AddVectoredExceptionHandler(1, crashHandler);
}

#else

void installCrashReporter() {}

#endif
