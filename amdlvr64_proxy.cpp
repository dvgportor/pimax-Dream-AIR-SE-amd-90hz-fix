// pimax-amd-90hz-fix v0.1 — AMD LiquidVR (amdlvr64.dll) proxy fix for Pimax Dream Air SE 90 Hz
// License: MIT (see LICENSE)
//
// Fixes two AMD-specific issues preventing 90 Hz mode on Pimax Dream Air SE:
//   1. AMD Adrenalin kernel display driver (amdkmdag.sys, Dal::DalWDDM) computes integer
//      refresh rate in SetDisplayMode using truncating integer division instead of rounding:
//          refreshHz = (pixelClockInKhz * 1000) / (hTotal * vTotal)
//      Dream Air SE's DisplayID 1.2 EDID rounds pixel clocks down to 10 kHz steps:
//        - 90 Hz (3840x1920, 4400x1944): 769,820 kHz = 89.999532 Hz -> floor 89 != 90 -> ALVR_FAIL (2)
//        - 72 Hz (5088x2544, 5648x2568): 1,044,290 kHz = 71.999820 Hz -> floor 71 != 72 -> ALVR_FAIL (2)
//      This proxy hooks ALVRDisplay::SetDisplayMode (+0x60) and clamps pixelClockInKhz up to the
//      minimum integer kHz whose floor equals the rounded target Hz (769824 / 1044293 kHz).
//
//   2. SteamVR's vrcompositor.exe (used with SBoys3 CustomHeadsetOpenVR / SteamVR Direct Mode)
//      never calls ALVRDisplay::SetDisplayMode() on AMD LiquidVR; it only calls Open() +
//      GetDisplayMode(), staying stuck on EDID Timing [0] (72 Hz). When loaded by vrcompositor.exe,
//      this proxy switches a detected Dream Air SE panel to 90 Hz or 72 Hz right inside Open()
//      based on %LOCALAPPDATA%\Pimax\runtime\profile.json ("display_timing_selection") or an
//      optional override file %LOCALAPPDATA%\Pimax\runtime\amdlvr64_force_hz.txt ("90" or "72").

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdint>
#include <cstdio>
#include <cstdarg>
#include <cstring>

namespace {

constexpr const char* kProxyVersion = "v0.1";
constexpr DWORD kMaxLogSizeBytes    = 256 * 1024;

// Verified 88-byte (0x58) ALVRDisplayMode layout used by pi_server.exe, vrcompositor.exe & amdlvr64.dll
struct ALVRDisplayMode {
    uint32_t width;            // 0x00
    uint32_t height;           // 0x04
    uint64_t pixelClockInKhz;  // 0x08
    uint32_t hActive;          // 0x10
    uint32_t hBlank;           // 0x14
    uint32_t hSyncOffset;      // 0x18
    uint32_t hSyncWidth;       // 0x1c
    uint8_t  hPolarity;        // 0x20
    uint8_t  pad1[3];          // 0x21..0x23
    uint32_t vActive;          // 0x24
    uint32_t vBlank;           // 0x28
    uint32_t vSyncOffset;      // 0x2c
    uint32_t vSyncWidth;       // 0x30
    uint8_t  vPolarity;        // 0x34
    uint8_t  pad2[3];          // 0x35..0x37
    uint32_t colorDepth;       // 0x38
    uint32_t pixelFormat;      // 0x3c
    uint8_t  scalingEnabled;   // 0x40
    uint8_t  pad3[3];          // 0x41..0x43
    uint32_t srcWidth;         // 0x44
    uint32_t srcHeight;        // 0x48
    uint32_t reserved[3];      // 0x4c..0x57
};
static_assert(sizeof(ALVRDisplayMode) == 0x58, "ALVRDisplayMode must be 0x58 bytes");

using FnALVRDisplayInit     = int(__cdecl*)(uint64_t version, void** ppFactory);
using FnALVRInit            = int(__cdecl*)(uint64_t version, void** ppFactory);
using FnALVRQueryVersion    = int(__cdecl*)(uint64_t* pVersion);

using FnCreateManager       = int(__cdecl*)(void* pThis, uint64_t flags, void** ppManager);
using FnCreateHiddenDisplay = int(__cdecl*)(void* pThis, uint64_t handle, void** ppDisplay);
using FnCreateDisplay       = int(__cdecl*)(void* pThis, void* hMonitor, uint8_t flag, void** ppDisplay);
using FnOpenDisplay         = int(__cdecl*)(void* pThis, void* pDevEx, uint32_t* pFlags);
using FnGetDisplayMode      = int(__cdecl*)(void* pThis, ALVRDisplayMode* pMode);
using FnSetDisplayMode      = int(__cdecl*)(void* pThis, const ALVRDisplayMode* pMode);

constexpr size_t kSlotCreateManager       = 0x00 / sizeof(void*);
constexpr size_t kSlotCreateHiddenDisplay = 0x50 / sizeof(void*);
constexpr size_t kSlotCreateDisplay       = 0x58 / sizeof(void*);
constexpr size_t kSlotOpenDisplay         = 0x48 / sizeof(void*);
constexpr size_t kSlotGetDisplayMode      = 0x58 / sizeof(void*);
constexpr size_t kSlotSetDisplayMode      = 0x60 / sizeof(void*);

SRWLOCK            g_lock           = SRWLOCK_INIT;
INIT_ONCE          g_initOnce       = INIT_ONCE_STATIC_INIT;
HMODULE            g_realModule     = nullptr;
FnALVRDisplayInit  g_realDispInit   = nullptr;
FnALVRInit         g_realInit       = nullptr;
FnALVRQueryVersion g_realQuery      = nullptr;
char               g_procName[64]   = "unknown";
bool               g_isVrCompositor = false;

struct VtableHookEntry {
    void** vtbl;
    size_t slot;
    void*  origFn;
};

constexpr size_t kMaxHooks = 48;
VtableHookEntry g_hooks[kMaxHooks] = {};
size_t          g_hookCount        = 0;

void DetectProcessName() {
    char path[MAX_PATH] = {};
    DWORD n = GetModuleFileNameA(nullptr, path, MAX_PATH);
    if (n > 0 && n < MAX_PATH) {
        const char* base = strrchr(path, '\\');
        base = base ? (base + 1) : path;
        strncpy_s(g_procName, sizeof(g_procName), base, _TRUNCATE);
        g_isVrCompositor = (_stricmp(g_procName, "vrcompositor.exe") == 0);
    }
}

bool GetLogPath(wchar_t* outPath, size_t outCap) {
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", outPath, static_cast<DWORD>(outCap));
    if (n > 0 && n + 64 < outCap) {
        wcscat_s(outPath, outCap, L"\\Pimax\\runtime\\amdlvr64_90hz_fix.log");
        return true;
    }
    DWORD tn = GetTempPathW(static_cast<DWORD>(outCap), outPath);
    if (tn > 0 && tn + 32 < outCap) {
        wcscat_s(outPath, outCap, L"amdlvr64_90hz_fix.log");
        return true;
    }
    return false;
}

void TrimLogIfOversized() {
    wchar_t path[MAX_PATH] = {};
    if (!GetLogPath(path, MAX_PATH)) return;
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (GetFileAttributesExW(path, GetFileExInfoStandard, &fad)) {
        if (fad.nFileSizeHigh > 0 || fad.nFileSizeLow > kMaxLogSizeBytes) {
            HANDLE hFile = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                       nullptr, TRUNCATE_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (hFile != INVALID_HANDLE_VALUE) {
                CloseHandle(hFile);
            }
        }
    }
}

void Logf(const char* fmt, ...) {
    char msg[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);

    SYSTEMTIME st{};
    GetLocalTime(&st);

    char line[700];
    int len = snprintf(
        line, sizeof(line),
        "[%04u-%02u-%02u %02u:%02u:%02u.%03u][%s pid=%lu] %s\r\n",
        st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
        g_procName,
        static_cast<unsigned long>(GetCurrentProcessId()),
        msg
    );
    if (len <= 0) return;

    OutputDebugStringA(line);

    wchar_t path[MAX_PATH] = {};
    if (!GetLogPath(path, MAX_PATH)) return;

    HANDLE hFile = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
                               nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) {
        DWORD tn = GetTempPathW(MAX_PATH, path);
        if (tn > 0 && tn + 32 < MAX_PATH) {
            wcscat_s(path, L"amdlvr64_90hz_fix.log");
            hFile = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        }
    }
    if (hFile != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        WriteFile(hFile, line, static_cast<DWORD>(len), &written, nullptr);
        CloseHandle(hFile);
    }
}

// Determines desired Dream Air SE refresh mode for vrcompositor.exe:
//   1. Optional explicit override file: %LOCALAPPDATA%\Pimax\runtime\amdlvr64_force_hz.txt ("90" or "72")
//   2. Pimax Play profile: %LOCALAPPDATA%\Pimax\runtime\profile.json ("display_timing_selection": 1=90Hz, 0=72Hz)
// Returns 1 (90 Hz), 0 (72 Hz), or -1 (leave unchanged).
int ReadDesiredDreamAirMode() {
    wchar_t baseDir[MAX_PATH] = {};
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", baseDir, MAX_PATH);
    if (n == 0 || n + 64 >= MAX_PATH) return -1;

    // 1. Optional override file
    wchar_t overridePath[MAX_PATH] = {};
    swprintf_s(overridePath, L"%s\\Pimax\\runtime\\amdlvr64_force_hz.txt", baseDir);
    HANDLE hOver = CreateFileW(overridePath, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                               nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hOver != INVALID_HANDLE_VALUE) {
        char buf[64] = {};
        DWORD rb = 0;
        BOOL ok = ReadFile(hOver, buf, sizeof(buf) - 1, &rb, nullptr);
        CloseHandle(hOver);
        if (ok && rb > 0) {
            if (strstr(buf, "90")) return 1;
            if (strstr(buf, "72")) return 0;
        }
    }

    // 2. Pimax Play profile.json
    wchar_t profPath[MAX_PATH] = {};
    swprintf_s(profPath, L"%s\\Pimax\\runtime\\profile.json", baseDir);
    HANDLE hFile = CreateFileW(profPath, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                               nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) return -1;

    char buf[16384] = {};
    DWORD readBytes = 0;
    BOOL ok = ReadFile(hFile, buf, sizeof(buf) - 1, &readBytes, nullptr);
    CloseHandle(hFile);
    if (!ok || readBytes == 0) return -1;
    buf[readBytes] = '\0';

    const char* key = strstr(buf, "\"display_timing_selection\"");
    if (!key) return -1;
    const char* colon = strchr(key, ':');
    if (!colon) return -1;
    const char* p = colon + 1;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') ++p;
    if (*p >= '0' && *p <= '9') {
        return *p - '0';
    }
    return -1;
}

BOOL CALLBACK InitRealDll(PINIT_ONCE, PVOID, PVOID*) {
    DetectProcessName();
    TrimLogIfOversized();

    wchar_t sysDir[MAX_PATH] = {};
    UINT len = GetSystemDirectoryW(sysDir, MAX_PATH);
    if (len == 0 || len + 16 >= MAX_PATH) {
        Logf("ERROR: GetSystemDirectoryW failed (err=%lu)", GetLastError());
        return FALSE;
    }

    wchar_t fullPath[MAX_PATH] = {};
    swprintf_s(fullPath, L"%s\\amdlvr64.dll", sysDir);

    g_realModule = LoadLibraryExW(fullPath, nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!g_realModule) {
        Logf("ERROR: failed to load real System32\\amdlvr64.dll (err=%lu)", GetLastError());
        return FALSE;
    }

    g_realDispInit = reinterpret_cast<FnALVRDisplayInit>(GetProcAddress(g_realModule, "ALVRDisplayInit"));
    g_realInit     = reinterpret_cast<FnALVRInit>(GetProcAddress(g_realModule, "ALVRInit"));
    g_realQuery    = reinterpret_cast<FnALVRQueryVersion>(GetProcAddress(g_realModule, "ALVRQueryVersion"));

    Logf("pimax-amd-90hz-fix %s loaded real amdlvr64.dll at %p (isVrCompositor=%d)",
         kProxyVersion, static_cast<void*>(g_realModule), g_isVrCompositor ? 1 : 0);
    return TRUE;
}

bool EnsureRealLoaded() {
    InitOnceExecuteOnce(&g_initOnce, InitRealDll, nullptr, nullptr);
    return g_realModule != nullptr;
}

void* LookupOrigSlot(void* pObj, size_t slot) {
    if (!pObj) return nullptr;
    void** vtbl = *reinterpret_cast<void***>(pObj);
    void* orig = nullptr;
    AcquireSRWLockShared(&g_lock);
    for (size_t i = 0; i < g_hookCount; ++i) {
        if (g_hooks[i].vtbl == vtbl && g_hooks[i].slot == slot) {
            orig = g_hooks[i].origFn;
            break;
        }
    }
    ReleaseSRWLockShared(&g_lock);
    return orig;
}

bool InstallVtableHook(void* pObj, size_t slot, void* hookFn, const char* label) {
    if (!pObj || !hookFn) return false;
    void** vtbl = *reinterpret_cast<void***>(pObj);
    if (!vtbl) return false;

    AcquireSRWLockExclusive(&g_lock);
    for (size_t i = 0; i < g_hookCount; ++i) {
        if (g_hooks[i].vtbl == vtbl && g_hooks[i].slot == slot) {
            ReleaseSRWLockExclusive(&g_lock);
            return true;
        }
    }
    if (g_hookCount >= kMaxHooks) {
        ReleaseSRWLockExclusive(&g_lock);
        Logf("WARN: hook table full, could not hook %s", label);
        return false;
    }

    void* origFn = vtbl[slot];
    if (origFn == hookFn) {
        ReleaseSRWLockExclusive(&g_lock);
        return true;
    }

    DWORD oldProt = 0;
    if (!VirtualProtect(&vtbl[slot], sizeof(void*), PAGE_READWRITE, &oldProt)) {
        DWORD err = GetLastError();
        ReleaseSRWLockExclusive(&g_lock);
        Logf("ERROR: VirtualProtect failed for %s (err=%lu)", label, err);
        return false;
    }

    g_hooks[g_hookCount++] = { vtbl, slot, origFn };
    vtbl[slot] = hookFn;

    DWORD dummy = 0;
    VirtualProtect(&vtbl[slot], sizeof(void*), oldProt, &dummy);
    ReleaseSRWLockExclusive(&g_lock);

    Logf("Hooked %s (vtbl=%p slot=0x%zx orig=%p -> hook=%p)",
         label, static_cast<void*>(vtbl), slot * sizeof(void*), origFn, hookFn);
    return true;
}

ALVRDisplayMode MakeDreamAirSEMode(bool mode90Hz) {
    ALVRDisplayMode m{};
    if (mode90Hz) {
        m.width           = 3840;
        m.height          = 1920;
        m.pixelClockInKhz = 769824; // exact 90.000000 Hz (4400 * 1944 * 90 / 1000)
        m.hActive         = 3840;
        m.vActive         = 1920;
        m.srcWidth        = 3840;
        m.srcHeight       = 1920;
    } else {
        m.width           = 5088;
        m.height          = 2544;
        m.pixelClockInKhz = 1044293; // 72.000027 Hz (5648 * 2568 * 72 / 1000 = 1044292.608)
        m.hActive         = 5088;
        m.vActive         = 2544;
        m.srcWidth        = 5088;
        m.srcHeight       = 2544;
    }
    m.hBlank         = 560;
    m.hSyncOffset    = 176;
    m.hSyncWidth     = 88;
    m.hPolarity      = 1;
    m.vBlank         = 24;
    m.vSyncOffset    = 15;
    m.vSyncWidth     = 2;
    m.vPolarity      = 1;
    m.colorDepth     = 1;
    m.pixelFormat    = 0;
    m.scalingEnabled = 0;
    return m;
}

int __cdecl Hooked_SetDisplayMode(void* pThis, const ALVRDisplayMode* pMode) {
    auto origFn = reinterpret_cast<FnSetDisplayMode>(LookupOrigSlot(pThis, kSlotSetDisplayMode));
    if (!origFn) {
        Logf("ERROR: orig SetDisplayMode not found for obj=%p", pThis);
        return 2;
    }

    if (pMode) {
        uint64_t hTotal      = static_cast<uint64_t>(pMode->hActive) + static_cast<uint64_t>(pMode->hBlank);
        uint64_t vTotal      = static_cast<uint64_t>(pMode->vActive) + static_cast<uint64_t>(pMode->vBlank);
        uint64_t totalPixels = hTotal * vTotal;
        uint64_t pclk        = pMode->pixelClockInKhz;

        if (totalPixels > 0 && pclk > 0) {
            uint64_t targetHz = (pclk * 1000ULL + totalPixels / 2ULL) / totalPixels;
            uint64_t floorHz  = (pclk * 1000ULL) / totalPixels;

            if (targetHz > 0 && floorHz < targetHz) {
                uint64_t minPclkKhz = (targetHz * totalPixels + 999ULL) / 1000ULL;
                if (minPclkKhz > pclk && (minPclkKhz - pclk) <= 100ULL) {
                    ALVRDisplayMode patched = *pMode;
                    patched.pixelClockInKhz = minPclkKhz;

                    int rc = origFn(pThis, &patched);
                    Logf("SetDisplayMode %ux%u (H=%llu, V=%llu): bumped pclk %llu -> %llu kHz (floor %llu -> target %llu Hz) => rc=%d",
                         pMode->width, pMode->height,
                         static_cast<unsigned long long>(hTotal),
                         static_cast<unsigned long long>(vTotal),
                         static_cast<unsigned long long>(pclk),
                         static_cast<unsigned long long>(minPclkKhz),
                         static_cast<unsigned long long>(floorHz),
                         static_cast<unsigned long long>(targetHz),
                         rc);

                    if (rc == 0) {
                        return 0;
                    }

                    int rcFallback = origFn(pThis, pMode);
                    Logf("SetDisplayMode fallback to unpatched pclk %llu kHz => rc=%d",
                         static_cast<unsigned long long>(pclk), rcFallback);
                    return rcFallback;
                }
            }
        }
    }

    int rc = origFn(pThis, pMode);
    if (pMode) {
        Logf("SetDisplayMode passthrough %ux%u pclk=%llu kHz => rc=%d",
             pMode->width, pMode->height,
             static_cast<unsigned long long>(pMode->pixelClockInKhz), rc);
    }
    return rc;
}

int __cdecl Hooked_OpenDisplay(void* pThis, void* pDevEx, uint32_t* pFlags) {
    auto origOpen = reinterpret_cast<FnOpenDisplay>(LookupOrigSlot(pThis, kSlotOpenDisplay));
    if (!origOpen) return 2;

    int rc = origOpen(pThis, pDevEx, pFlags);
    if (rc != 0 || !g_isVrCompositor) {
        return rc;
    }

    // Inside SteamVR vrcompositor.exe: SteamVR never calls ALVRDisplay::SetDisplayMode on AMD.
    // Check if the opened display is a Pimax Dream Air SE and align it with the selected mode.
    void** vtbl = *reinterpret_cast<void***>(pThis);
    auto getMode = reinterpret_cast<FnGetDisplayMode>(vtbl[kSlotGetDisplayMode]);
    auto origSet = reinterpret_cast<FnSetDisplayMode>(LookupOrigSlot(pThis, kSlotSetDisplayMode));
    if (!origSet) {
        origSet = reinterpret_cast<FnSetDisplayMode>(vtbl[kSlotSetDisplayMode]);
    }
    if (!getMode || !origSet) return rc;

    ALVRDisplayMode cur{};
    if (getMode(pThis, &cur) != 0) return rc;

    const bool isDreamAir72 = (cur.hActive == 5088 && cur.vActive == 2544 && cur.hBlank == 560 && cur.vBlank == 24);
    const bool isDreamAir90 = (cur.hActive == 3840 && cur.vActive == 1920 && cur.hBlank == 560 && cur.vBlank == 24);
    if (!isDreamAir72 && !isDreamAir90) {
        return rc;
    }

    int sel = ReadDesiredDreamAirMode();
    Logf("vrcompositor Open() on Dream Air SE: current=%ux%u pclk=%llu kHz, desired mode=%d",
         cur.hActive, cur.vActive, static_cast<unsigned long long>(cur.pixelClockInKhz), sel);

    if (sel == 1 && !isDreamAir90) {
        ALVRDisplayMode m90 = MakeDreamAirSEMode(true);
        int src = origSet(pThis, &m90);
        Logf("vrcompositor auto-switch Dream Air SE -> 3840x1920 @ 769824 kHz (90 Hz) => rc=%d", src);
    } else if (sel == 0 && !isDreamAir72) {
        ALVRDisplayMode m72 = MakeDreamAirSEMode(false);
        int src = origSet(pThis, &m72);
        Logf("vrcompositor auto-switch Dream Air SE -> 5088x2544 @ 1044293 kHz (72 Hz) => rc=%d", src);
    }

    return rc;
}

void HookDisplayObject(void* pDisplay, const char* prefix) {
    if (!pDisplay) return;
    char label[96];
    snprintf(label, sizeof(label), "%s::SetDisplayMode", prefix);
    InstallVtableHook(pDisplay, kSlotSetDisplayMode,
                      reinterpret_cast<void*>(&Hooked_SetDisplayMode), label);
    if (g_isVrCompositor) {
        snprintf(label, sizeof(label), "%s::Open", prefix);
        InstallVtableHook(pDisplay, kSlotOpenDisplay,
                          reinterpret_cast<void*>(&Hooked_OpenDisplay), label);
    }
}

int __cdecl Hooked_CreateHiddenDisplay(void* pThis, uint64_t handle, void** ppDisplay) {
    auto origFn = reinterpret_cast<FnCreateHiddenDisplay>(LookupOrigSlot(pThis, kSlotCreateHiddenDisplay));
    if (!origFn) return 2;

    int rc = origFn(pThis, handle, ppDisplay);
    if (rc == 0 && ppDisplay && *ppDisplay) {
        HookDisplayObject(*ppDisplay, "ALVRDisplay(Hidden)");
    }
    return rc;
}

int __cdecl Hooked_CreateDisplay(void* pThis, void* hMonitor, uint8_t flag, void** ppDisplay) {
    auto origFn = reinterpret_cast<FnCreateDisplay>(LookupOrigSlot(pThis, kSlotCreateDisplay));
    if (!origFn) return 2;

    int rc = origFn(pThis, hMonitor, flag, ppDisplay);
    if (rc == 0 && ppDisplay && *ppDisplay) {
        HookDisplayObject(*ppDisplay, "ALVRDisplay");
    }
    return rc;
}

int __cdecl Hooked_CreateManager(void* pThis, uint64_t flags, void** ppManager) {
    auto origFn = reinterpret_cast<FnCreateManager>(LookupOrigSlot(pThis, kSlotCreateManager));
    if (!origFn) return 2;

    int rc = origFn(pThis, flags, ppManager);
    if (rc == 0 && ppManager && *ppManager) {
        InstallVtableHook(*ppManager, kSlotCreateHiddenDisplay,
                          reinterpret_cast<void*>(&Hooked_CreateHiddenDisplay),
                          "ALVRDisplayManager::CreateHiddenDisplay");
        InstallVtableHook(*ppManager, kSlotCreateDisplay,
                          reinterpret_cast<void*>(&Hooked_CreateDisplay),
                          "ALVRDisplayManager::CreateDisplay");
    }
    return rc;
}

} // namespace

extern "C" {

int __cdecl ALVRDisplayInit(uint64_t version, void** ppFactory) {
    if (!EnsureRealLoaded() || !g_realDispInit) {
        return 2;
    }
    int rc = g_realDispInit(version, ppFactory);
    if (rc == 0 && ppFactory && *ppFactory) {
        InstallVtableHook(*ppFactory, kSlotCreateManager,
                          reinterpret_cast<void*>(&Hooked_CreateManager),
                          "ALVRDisplayFactory::CreateManager");
    }
    return rc;
}

int __cdecl ALVRInit(uint64_t version, void** ppFactory) {
    if (!EnsureRealLoaded() || !g_realInit) {
        return 2;
    }
    return g_realInit(version, ppFactory);
}

int __cdecl ALVRQueryVersion(uint64_t* pVersion) {
    if (!EnsureRealLoaded() || !g_realQuery) {
        return 2;
    }
    return g_realQuery(pVersion);
}

} // extern "C"

BOOL WINAPI DllMain(HINSTANCE hinstDLL, DWORD fdwReason, LPVOID) {
    if (fdwReason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hinstDLL);
    }
    return TRUE;
}
