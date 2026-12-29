#include "rt/RtThread.h"

#ifdef _WIN32
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#  include <intrin.h>
#else
#  include <time.h>
#endif

#include <chrono>

namespace rm::rt {

#ifdef _WIN32
namespace {
using AvSetFn = HANDLE(WINAPI*)(LPCWSTR, LPDWORD);
using AvRevertFn = BOOL(WINAPI*)(HANDLE);
struct Avrt {
    AvSetFn set = nullptr;
    AvRevertFn revert = nullptr;
    Avrt()
    {
        if (HMODULE m = LoadLibraryExW(L"avrt.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32)) {
            set = reinterpret_cast<AvSetFn>(reinterpret_cast<void*>(GetProcAddress(m, "AvSetMmThreadCharacteristicsW")));
            revert = reinterpret_cast<AvRevertFn>(reinterpret_cast<void*>(GetProcAddress(m, "AvRevertMmThreadCharacteristics")));
        }
    }
};
const Avrt& GetAvrt() { static const Avrt a; return a; }

// Cycles per microsecond of the counter behind QueryThreadCycleTime (the TSC,
// constant rate on every CPU Windows 10+ runs on), calibrated once.
double CyclesPerMicro()
{
    static const double v = [] {
        LARGE_INTEGER f, q0, q1;
        QueryPerformanceFrequency(&f);
        QueryPerformanceCounter(&q0);
        const unsigned long long c0 = __rdtsc();
        do { QueryPerformanceCounter(&q1); } while (double(q1.QuadPart - q0.QuadPart) < 0.05 * double(f.QuadPart));
        const unsigned long long c1 = __rdtsc();
        const double us = 1e6 * double(q1.QuadPart - q0.QuadPart) / double(f.QuadPart);
        return double(c1 - c0) / us;
    }();
    return v;
}
} // namespace

AudioThreadScope::AudioThreadScope()
{
    m_oldPriority = GetThreadPriority(GetCurrentThread());
    if (const auto& a = GetAvrt(); a.set) {
        DWORD idx = 0;
        m_task = a.set(L"Pro Audio", &idx);
    }
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
}

AudioThreadScope::~AudioThreadScope()
{
    if (m_task) GetAvrt().revert(m_task);
    SetThreadPriority(GetCurrentThread(), m_oldPriority);
}

double ThreadCpuMicros() noexcept
{
    ULONG64 cycles = 0;
    QueryThreadCycleTime(GetCurrentThread(), &cycles);
    return double(cycles) / CyclesPerMicro();
}
#else
AudioThreadScope::AudioThreadScope() {}
AudioThreadScope::~AudioThreadScope() {}

double ThreadCpuMicros() noexcept
{
    timespec ts{};
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
    return double(ts.tv_sec) * 1e6 + double(ts.tv_nsec) * 1e-3;
}
#endif

} // namespace rm::rt
