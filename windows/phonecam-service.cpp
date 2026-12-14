#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif

#include <windows.h>
#include <stdint.h>
#include <wchar.h>

static const wchar_t *kServiceMutexName = L"Local\\PhoneCamServiceMutex";
static const wchar_t *kRunKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
static const wchar_t *kApprovedKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\Run";
static const wchar_t *kEntryName = L"PhoneCam";

static bool FileExistsW(const wchar_t *path) {
    DWORD attr = GetFileAttributesW(path);
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

static bool IsUserDisabledInStartupApproved(void) {
    HKEY hk = NULL;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kApprovedKey, 0, KEY_READ, &hk) != ERROR_SUCCESS) {
        return false;
    }
    BYTE buf[32] = {0};
    DWORD sz = sizeof(buf);
    DWORD type = 0;
    LONG rc = RegQueryValueExW(hk, kEntryName, NULL, &type, buf, &sz);
    RegCloseKey(hk);
    if (rc == ERROR_SUCCESS && type == REG_BINARY && sz >= 1) {
        /* Odd first byte (e.g. 0x03) indicates user disabled item in Task Manager Startup */
        return (buf[0] & 1u) != 0;
    }
    return false;
}

static bool HasNoAutoStartOptOut(void) {
    wchar_t appdata[MAX_PATH] = {0};
    DWORD n = GetEnvironmentVariableW(L"APPDATA", appdata, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return false;
    wchar_t marker[MAX_PATH + 64];
    _snwprintf(marker, MAX_PATH + 64, L"%ls\\PhoneCam\\no-autostart", appdata);
    marker[MAX_PATH + 63] = L'\0';
    return FileExistsW(marker);
}

static void EnsureAutoStartEntry(const wchar_t *exe_path) {
    if (HasNoAutoStartOptOut() || IsUserDisabledInStartupApproved()) {
        return;
    }
    HKEY hk = NULL;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kRunKey, 0, NULL, REG_OPTION_NON_VOLATILE,
                        KEY_SET_VALUE, NULL, &hk, NULL) == ERROR_SUCCESS) {
        wchar_t quoted[MAX_PATH + 4];
        _snwprintf(quoted, MAX_PATH + 4, L"\"%ls\"", exe_path);
        quoted[MAX_PATH + 3] = L'\0';
        RegSetValueExW(hk, kEntryName, 0, REG_SZ, (const BYTE *)quoted,
                       (DWORD)((wcslen(quoted) + 1) * sizeof(wchar_t)));
        RegCloseKey(hk);
    }
}

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPSTR lpCmdLine, int nCmdShow) {
    (void)hInstance;
    (void)hPrevInstance;
    (void)lpCmdLine;
    (void)nCmdShow;

    HANDLE hMutex = CreateMutexW(NULL, TRUE, kServiceMutexName);
    if (!hMutex) return 1;
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(hMutex);
        return 0;
    }

    wchar_t exe_path[MAX_PATH] = {0};
    if (GetModuleFileNameW(NULL, exe_path, MAX_PATH) == 0) {
        ReleaseMutex(hMutex);
        CloseHandle(hMutex);
        return 1;
    }

    /* Automatically place PhoneCam in Windows Startup (auto-start list) once service starts */
    EnsureAutoStartEntry(exe_path);

    wchar_t dir[MAX_PATH] = {0};
    wcscpy(dir, exe_path);
    wchar_t *slash = wcsrchr(dir, L'\\');
    if (slash) *slash = L'\0';

    wchar_t start_ps1[MAX_PATH + 32];
    _snwprintf(start_ps1, MAX_PATH + 32, L"%ls\\start.ps1", dir);
    start_ps1[MAX_PATH + 31] = L'\0';
    if (!FileExistsW(start_ps1)) {
        ReleaseMutex(hMutex);
        CloseHandle(hMutex);
        return 1;
    }

    HANDLE hJob = CreateJobObjectW(NULL, NULL);
    if (hJob) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION jeli;
        ZeroMemory(&jeli, sizeof(jeli));
        jeli.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(hJob, JobObjectExtendedLimitInformation, &jeli, sizeof(jeli));
    }

    for (;;) {
        wchar_t cmd[2048];
        _snwprintf(cmd, 2048,
                   L"powershell.exe -NoProfile -WindowStyle Hidden -ExecutionPolicy Bypass -File \"%ls\" -Service",
                   start_ps1);
        cmd[2047] = L'\0';

        STARTUPINFOW si;
        PROCESS_INFORMATION pi;
        ZeroMemory(&si, sizeof(si));
        ZeroMemory(&pi, sizeof(pi));
        si.cb = sizeof(si);

        BOOL ok = CreateProcessW(NULL, cmd, NULL, NULL, FALSE,
                                 CREATE_NO_WINDOW, NULL, dir, &si, &pi);
        if (!ok) {
            Sleep(5000);
            continue;
        }
        if (hJob) {
            AssignProcessToJobObject(hJob, pi.hProcess);
        }
        CloseHandle(pi.hThread);

        WaitForSingleObject(pi.hProcess, INFINITE);
        DWORD exit_code = 0;
        GetExitCodeProcess(pi.hProcess, &exit_code);
        CloseHandle(pi.hProcess);

        if (exit_code == 0) {
            break;
        }
        Sleep(3000);
    }

    if (hJob) CloseHandle(hJob);
    ReleaseMutex(hMutex);
    CloseHandle(hMutex);
    return 0;
}
