// Test tool: starts a program locked in the way Windows locks in Store apps (AppContainer). It has no Store identity: Movies & TV refuses our decoder although this passes (2026-12-27).
//   storebox <program> <arguments>...        prints what the program prints and ends with its exit code
// Such a program can read only what is open to "ALL APPLICATION PACKAGES", its own file included.
#include <windows.h>
#include <sddl.h>
#include <stdio.h>
#include <userenv.h>

int wmain(int argc, wchar_t **argv) {
    if (argc < 2) return 2;
    const wchar_t *name = L"heic.storebox.test";
    PSID sid = nullptr;
    HRESULT hr = CreateAppContainerProfile(name, name, name, nullptr, 0, &sid);
    if (hr == HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS)) hr = DeriveAppContainerSidFromAppContainerName(name, &sid);
    if (FAILED(hr)) return printf("no box: %08lX\n", hr), 3;
    SECURITY_CAPABILITIES caps = {sid, nullptr, 0, 0};
    STARTUPINFOEXW si = {};
    si.StartupInfo.cb = sizeof si;
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    si.StartupInfo.hStdOutput = si.StartupInfo.hStdError = GetStdHandle(STD_OUTPUT_HANDLE);
    SetHandleInformation(si.StartupInfo.hStdOutput, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
    SIZE_T n = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &n);
    si.lpAttributeList = static_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(malloc(n));
    InitializeProcThreadAttributeList(si.lpAttributeList, 1, 0, &n);
    UpdateProcThreadAttribute(si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_SECURITY_CAPABILITIES, &caps, sizeof caps, nullptr, nullptr);
    static wchar_t line[32768];
    for (int i = 1; i < argc; i++) wcscat(wcscat(wcscat(line, L"\""), argv[i]), L"\" ");
    PROCESS_INFORMATION p = {};
    DWORD code = 4;
    if (CreateProcessW(argv[1], line, nullptr, nullptr, TRUE, EXTENDED_STARTUPINFO_PRESENT | DETACHED_PROCESS, nullptr, nullptr, &si.StartupInfo, &p)) {
        if (WaitForSingleObject(p.hProcess, 60000)) TerminateProcess(p.hProcess, 5);
        WaitForSingleObject(p.hProcess, 5000);
        GetExitCodeProcess(p.hProcess, &code);
    } else {
        printf("not started: %lu\n", GetLastError());
    }
    DeleteAppContainerProfile(name);
    return static_cast<int>(code);
}
