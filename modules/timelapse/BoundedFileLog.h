#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace CspPlusTimeLapse::BoundedLog {

inline SRWLOCK gLock = SRWLOCK_INIT;
inline char gQueue[128][768]{};
inline char gUrgentQueue[16][768]{};
inline unsigned gHead = 0, gCount = 0;
inline unsigned gUrgentHead = 0, gUrgentCount = 0;
inline unsigned long long gDropped = 0;
inline unsigned long long gUrgentDropped = 0;
inline bool gScheduled = false;
inline wchar_t gPath[1024]{};
inline INIT_ONCE gPathOnce = INIT_ONCE_STATIC_INIT;
inline constexpr DWORD kMaxBytes = 1024u * 1024u;

inline BOOL CALLBACK InitPath(PINIT_ONCE, void*, void**) noexcept {
    try {
        wchar_t directory[1024]{};
        const auto n = GetEnvironmentVariableW(L"LOCALAPPDATA", directory, 800);
        if (!n || n >= 800) return TRUE;
        wcscat_s(directory, L"\\CSPPlus");
        CreateDirectoryW(directory, nullptr);
        wcscat_s(directory, L"\\logs");
        CreateDirectoryW(directory, nullptr);
        swprintf_s(gPath, L"%s\\timelapse-native-%lu.jsonl", directory, GetCurrentProcessId());

        struct OldEntry { std::wstring name; ULONGLONG time; };
        std::vector<OldEntry> oldFiles;
        wchar_t pattern[1024]{};
        swprintf_s(pattern, L"%s\\timelapse-native-*", directory);
        WIN32_FIND_DATAW data{};
        HANDLE search = FindFirstFileW(pattern, &data);
        if (search != INVALID_HANDLE_VALUE) {
            do {
                if (data.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) continue;
                const wchar_t* p = data.cFileName + 17; // after "timelapse-native-"
                if (*p < L'0' || *p > L'9') continue;
                while (*p >= L'0' && *p <= L'9') ++p;
                if (wcscmp(p, L".jsonl") != 0 && wcscmp(p, L".jsonl.1") != 0) continue;
                std::wstring full = std::wstring(directory) + L"\\" + data.cFileName;
                if (full == gPath || full == std::wstring(gPath) + L".1") continue;
                const ULONGLONG ts = (static_cast<ULONGLONG>(data.ftLastWriteTime.dwHighDateTime) << 32) |
                                     data.ftLastWriteTime.dwLowDateTime;
                oldFiles.push_back({std::move(full), ts});
            } while (FindNextFileW(search, &data));
            FindClose(search);
        }
        std::sort(oldFiles.begin(), oldFiles.end(), [](const OldEntry& a, const OldEntry& b) {
            return a.time > b.time;
        });
        for (size_t i = 0; i < oldFiles.size(); ++i) {
            WIN32_FILE_ATTRIBUTE_DATA info{};
            if (i >= 8 || (GetFileAttributesExW(oldFiles[i].name.c_str(), GetFileExInfoStandard, &info) &&
                           (info.nFileSizeHigh || info.nFileSizeLow > kMaxBytes))) {
                DeleteFileW(oldFiles[i].name.c_str());
            }
        }
    } catch (...) {
    }
    return TRUE;
}

inline void Append(const char* text) {
    InitOnceExecuteOnce(&gPathOnce, InitPath, nullptr, nullptr);
    if (!gPath[0]) return;
    WIN32_FILE_ATTRIBUTE_DATA info{};
    if (GetFileAttributesExW(gPath, GetFileExInfoStandard, &info) &&
        (info.nFileSizeHigh || info.nFileSizeLow >= kMaxBytes)) {
        wchar_t backup[1024]{};
        swprintf_s(backup, L"%s.1", gPath);
        if (!MoveFileExW(gPath, backup, MOVEFILE_REPLACE_EXISTING)) return;
    }
    HANDLE file = CreateFileW(gPath, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_DELETE,
                              nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file != INVALID_HANDLE_VALUE) {
        DWORD done = 0;
        WriteFile(file, text, static_cast<DWORD>(std::strlen(text)), &done, nullptr);
        CloseHandle(file);
    }
}

inline void CALLBACK Drain(PTP_CALLBACK_INSTANCE instance, void* module) noexcept {
    if (instance && module) FreeLibraryWhenCallbackReturns(instance, static_cast<HMODULE>(module));
    for (;;) {
        char line[768]{};
        unsigned long long lost = 0, lostUrgent = 0;
        AcquireSRWLockExclusive(&gLock);
        if (!gCount && !gUrgentCount) {
            gScheduled = false;
            ReleaseSRWLockExclusive(&gLock);
            return;
        }
        if (gUrgentCount) {
            strcpy_s(line, gUrgentQueue[gUrgentHead]);
            gUrgentHead = (gUrgentHead + 1) % 16;
            --gUrgentCount;
        } else {
            strcpy_s(line, gQueue[gHead]);
            gHead = (gHead + 1) % 128;
            --gCount;
        }
        lost = gDropped; gDropped = 0;
        lostUrgent = gUrgentDropped; gUrgentDropped = 0;
        ReleaseSRWLockExclusive(&gLock);
        try {
            if (lost) {
                char warning[160]{};
                sprintf_s(warning, "{\"event\":\"log-queue-overflow\",\"dropped\":%llu}\r\n", lost);
                Append(warning);
            }
            if (lostUrgent) {
                char warning[160]{};
                sprintf_s(warning, "{\"event\":\"log-critical-queue-overflow\",\"dropped\":%llu}\r\n", lostUrgent);
                Append(warning);
            }
            Append(line);
        } catch (...) {
        }
    }
}

inline void Enqueue(const char* text, bool urgent = false) noexcept {
    const DWORD error = GetLastError();
    if (!text) return;
    HMODULE releaseAfterUnlock = nullptr;
    AcquireSRWLockExclusive(&gLock);
    if (urgent) {
        if (gUrgentCount == 16) ++gUrgentDropped;
        else {
            strncpy_s(gUrgentQueue[(gUrgentHead + gUrgentCount) % 16], text, _TRUNCATE);
            ++gUrgentCount;
        }
    } else if (gCount == 128) {
        ++gDropped;
    } else {
        strncpy_s(gQueue[(gHead + gCount) % 128], text, _TRUNCATE);
        ++gCount;
    }
    if (!gScheduled) {
        HMODULE module = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                           reinterpret_cast<LPCWSTR>(&Drain), &module);
        gScheduled = module && TrySubmitThreadpoolCallback(Drain, module, nullptr) != FALSE;
        if (!gScheduled) releaseAfterUnlock = module;
    }
    ReleaseSRWLockExclusive(&gLock);
    if (releaseAfterUnlock) FreeLibrary(releaseAfterUnlock);
    SetLastError(error);
}

} // namespace CspPlusTimeLapse::BoundedLog
