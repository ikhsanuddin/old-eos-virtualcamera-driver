// Tiny append-only file logger shared by the app and the media source.
// Logs go to %ProgramData%\Canon Old EOS Camera Driver\logs\<name>.log (rotated at 2 MB).
#pragma once
#include <windows.h>
#include <shlobj.h>
#include <cstdarg>
#include <cstdio>
#include <mutex>
#include <string>

namespace logging
{
    struct State
    {
        std::mutex lock;
        std::wstring path;
        bool ready = false;
    };

    inline State& GetState()
    {
        static State s;
        return s;
    }

    inline std::wstring LogDirectory()
    {
        PWSTR pd = nullptr;
        std::wstring dir = L"C:\\ProgramData";
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_ProgramData, 0, nullptr, &pd)))
            dir = pd;
        CoTaskMemFree(pd);
        dir += L"\\Canon Old EOS Camera Driver";
        CreateDirectoryW(dir.c_str(), nullptr);
        dir += L"\\logs";
        CreateDirectoryW(dir.c_str(), nullptr);
        return dir;
    }

    inline void Init(const wchar_t* name)
    {
        State& s = GetState();
        std::lock_guard lock(s.lock);
        s.path = LogDirectory() + L"\\" + name + L".log";
        s.ready = true;
    }

    inline void Write(const wchar_t* fmt, ...)
    {
        State& s = GetState();
        if (!s.ready)
            return;
        wchar_t msg[1024];
        va_list args;
        va_start(args, fmt);
        _vsnwprintf_s(msg, _TRUNCATE, fmt, args);
        va_end(args);

        SYSTEMTIME t;
        GetLocalTime(&t);
        char line[1400];
        int n = _snprintf_s(line, _TRUNCATE, "%04u-%02u-%02u %02u:%02u:%02u.%03u [%lu:%lu] %ls\r\n", t.wYear, t.wMonth, t.wDay,
            t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, GetCurrentProcessId(), GetCurrentThreadId(), msg);
        if (n < 0)
            n = static_cast<int>(strlen(line));

        std::lock_guard lock(s.lock);
        HANDLE f = CreateFileW(s.path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
            OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (f == INVALID_HANDLE_VALUE)
            return;
        LARGE_INTEGER size{};
        GetFileSizeEx(f, &size);
        if (size.QuadPart > 2 * 1024 * 1024)
        {
            CloseHandle(f);
            std::wstring old = s.path + L".old";
            MoveFileExW(s.path.c_str(), old.c_str(), MOVEFILE_REPLACE_EXISTING);
            f = CreateFileW(s.path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (f == INVALID_HANDLE_VALUE)
                return;
        }
        DWORD written = 0;
        WriteFile(f, line, static_cast<DWORD>(n), &written, nullptr);
        CloseHandle(f);
    }
}

#define LOG(...) ::logging::Write(__VA_ARGS__)
