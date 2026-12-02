// (C) 2026 Noverse (nohuto)
// https://github.com/nohuto
// https://discord.noverse.dev

#include <windows.h>
#include <stdio.h>
#include <stdint.h>
#include <wchar.h>
#include <stdlib.h>
#include <locale.h>

#define WNF_RM_GAME_MODE_ACTIVE 0x41C6033FA3BC1075ULL
#define WNF_SEB_GAME_MODE       0x41840B3EA3BDD875ULL

typedef LONG (NTAPI *NtQueryWnfStateDataFn)(
    unsigned long long *StateName,
    const void *TypeId,
    const void *ExplicitScope,
    unsigned long *ChangeStamp,
    void *Buffer,
    unsigned long *BufferSize);

static NtQueryWnfStateDataFn NtQueryWnfStateDataPtr;

static int InitNt(void)
{
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    if (!ntdll) {
        ntdll = LoadLibraryW(L"ntdll.dll");
    }
    if (!ntdll) {
        fwprintf(stderr, L"LoadLibraryW(ntdll.dll) failed: %lu\n", GetLastError());
        return 0;
    }

    NtQueryWnfStateDataPtr = (NtQueryWnfStateDataFn)GetProcAddress(ntdll, "NtQueryWnfStateData");
    if (!NtQueryWnfStateDataPtr) {
        fwprintf(stderr, L"GetProcAddress(NtQueryWnfStateData) failed: %lu\n", GetLastError());
        return 0;
    }

    return 1;
}

static unsigned long PrintWnfU32(const char *name, unsigned long long state)
{
    unsigned char buffer[8] = { 0 };
    unsigned long bufferSize = sizeof(buffer);
    unsigned long changeStamp = 0;
    unsigned long value = 0;
    LONG status = NtQueryWnfStateDataPtr(&state, NULL, NULL, &changeStamp, buffer, &bufferSize);

    if (status < 0) {
        printf("%sQueryStatus=0x%08lX\n", name, (unsigned long)status);
        return 0;
    }
    if (bufferSize >= sizeof(value)) {
        value = *(unsigned long *)buffer;
    }
    printf("%s=%lu\n", name, value);
    return value;
}

static void PrintTimestamp(void)
{
    SYSTEMTIME st;
    GetLocalTime(&st);
    printf("Timestamp=%02u:%02u:%02u.%03u\n",
        st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
}

static void PrintCpuSets(HANDLE process)
{
    ULONG count = 0;
    ULONG *cpuSets = NULL;

    if (!GetProcessDefaultCpuSets(process, NULL, 0, &count) && GetLastError() != ERROR_INSUFFICIENT_BUFFER) {
        printf("DefaultCpuSetsQueryError=%lu\n", GetLastError());
        return;
    }
    if (count && (!(cpuSets = malloc(count * sizeof(*cpuSets))) || !GetProcessDefaultCpuSets(process, cpuSets, count, &count))) {
        printf("DefaultCpuSetsQueryError=%lu\n", cpuSets ? GetLastError() : ERROR_NOT_ENOUGH_MEMORY);
        free(cpuSets);
        return;
    }

    printf("DefaultCpuSetCount=%lu\n", count);
    if (count) {
        printf("DefaultCpuSetIDs=");
        for (ULONG i = 0; i < count; ++i) {
            printf("%s%lu", i ? "," : "", cpuSets[i]);
        }
        printf("\n");
    }
    free(cpuSets);
}

static void PrintProcess(unsigned long pid)
{
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) {
        printf("ProcessOpenError=%lu\n", GetLastError());
        return;
    }

    wchar_t path[MAX_PATH * 4];
    DWORD pathLength = (DWORD)(sizeof(path) / sizeof(path[0]));
    if (QueryFullProcessImageNameW(process, 0, path, &pathLength)) {
        const wchar_t *fileName = wcsrchr(path, L'\\');
        fileName = fileName ? fileName + 1 : path;
        wprintf(L"ProcessImage=%ls\n", fileName);
        wprintf(L"ProcessPath=%ls\n", path);
    } else {
        printf("ProcessPathQueryError=%lu\n", GetLastError());
    }

    PrintCpuSets(process);
    CloseHandle(process);
}

static void PrintForegroundPid(void)
{
    HWND hwnd = GetForegroundWindow();
    DWORD pid = 0;

    if (hwnd) {
        GetWindowThreadProcessId(hwnd, &pid);
    }

    printf("FGPid=%lu\n", pid);
}

static int ParsePid(const wchar_t *text, unsigned long *pid)
{
    wchar_t *end = NULL;
    unsigned long value = wcstoul(text, &end, 10);

    if (!text[0] || (end && *end) || value == 0) {
        return 0;
    }

    *pid = value;
    return 1;
}

static void PrintUsage(const wchar_t *exe)
{
    fwprintf(stderr, L"Usage: %ls [--pid <pid>]\n", exe);
}

static void PrintState(unsigned long targetPid)
{
    PrintTimestamp();
    PrintForegroundPid();

    unsigned long pid = PrintWnfU32("GameModeActivePid", WNF_RM_GAME_MODE_ACTIVE);
    if (pid) {
        PrintProcess(pid);
    }

    PrintWnfU32("PowerProfileLowValue", WNF_SEB_GAME_MODE);

    if (targetPid) {
        printf("TargetPid=%lu\n", targetPid);
        PrintProcess(targetPid);
    }
}

int wmain(int argc, wchar_t **argv)
{
    unsigned long targetPid = 0;

    for (int i = 1; i < argc; ++i) {
        if (wcscmp(argv[i], L"--pid") == 0) {
            if (++i >= argc || !ParsePid(argv[i], &targetPid)) {
                PrintUsage(argv[0]);
                return 2;
            }
        } else if (wcsncmp(argv[i], L"--pid=", 6) == 0) {
            if (!ParsePid(argv[i] + 6, &targetPid)) {
                PrintUsage(argv[0]);
                return 2;
            }
        } else {
            PrintUsage(argv[0]);
            return 2;
        }
    }

    if (!InitNt()) {
        return 1;
    }

    setlocale(LC_ALL, ".UTF-8");
    SetConsoleOutputCP(CP_UTF8);

    for (;;) {
        PrintState(targetPid);
        printf("\n");
        fflush(stdout);
        Sleep(1000);
    }
}
