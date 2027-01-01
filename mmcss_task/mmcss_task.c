// (C) 2026 Noverse (nohuto)
// https://github.com/nohuto
// https://discord.noverse.dev

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <avrt.h>
#include <stdio.h>
#include <stdlib.h>

typedef struct {
    LONG exit_status;
    PVOID teb_base_address;
    HANDLE unique_process;
    HANDLE unique_thread;
    ULONG_PTR affinity_mask;
    LONG priority;
    LONG base_priority;
} thread_basic_information;

typedef LONG (NTAPI *nt_query_information_thread_fn)(HANDLE, ULONG, PVOID, ULONG, PULONG);

static void print_priority(nt_query_information_thread_fn query)
{
    thread_basic_information info = { 0 };
    LONG status = query(GetCurrentThread(), 0, &info, sizeof(info), NULL);

    if (status < 0) {
        printf("NtQueryInformationThread failed: 0x%08lX\n", (unsigned long)status);
    } else {
        printf("Priority: %ld (base %ld)\n", info.priority, info.base_priority);
    }
    fflush(stdout);
}

int main(int argc, char **argv)
{
    DWORD task_index = 0;
    HANDLE avrt_handle;
    wchar_t task_name[128] = L"Audio";
    int set_relative = 0;
    int relative_priority = 0;
    volatile unsigned long long spin = 0;

    if (argc > 3 || (argc >= 2 && argv[1][0] == '-')) {
        fprintf(stderr, "Usage: mmcss_task [task_name] [relative_priority -2 to 2]\n");
        return 2;
    }

    if (argc >= 2) {
        int written = MultiByteToWideChar(CP_ACP, 0, argv[1], -1, task_name, (int)(sizeof(task_name) / sizeof(task_name[0])));
        if (written <= 0 || written >= (int)(sizeof(task_name) / sizeof(task_name[0]))) {
            fprintf(stderr, "Invalid task_name\n");
            return 2;
        }
    }

    if (argc == 3) {
        char *end = NULL;
        long parsed = strtol(argv[2], &end, 10);
        if (!end || *end != '\0' || parsed < -2 || parsed > 2) {
            fprintf(stderr, "Invalid relative_priority\n");
            return 2;
        }
        set_relative = 1;
        relative_priority = (int)parsed;
    }

    avrt_handle = AvSetMmThreadCharacteristicsW(task_name, &task_index);
    if (!avrt_handle) {
        fprintf(stderr, "AvSetMmThreadCharacteristicsW failed: %lu\n", GetLastError());
        return 1;
    }

    if (set_relative) {
        if (!AvSetMmThreadPriority(avrt_handle, (AVRT_PRIORITY)relative_priority)) {
            fprintf(stderr, "AvSetMmThreadPriority(%d) failed: %lu\n", relative_priority, GetLastError());
            AvRevertMmThreadCharacteristics(avrt_handle);
            return 1;
        }
    }

    nt_query_information_thread_fn query =
        (nt_query_information_thread_fn)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationThread");
    if (!query) {
        fprintf(stderr, "GetProcAddress(NtQueryInformationThread) failed: %lu\n", GetLastError());
        AvRevertMmThreadCharacteristics(avrt_handle);
        return 1;
    }

    wprintf(L"Task: %ls\n", task_name);
    printf("Task index: %lu\n", task_index);
    if (set_relative) {
        printf("Relative priority: %d\n", relative_priority);
    }
    print_priority(query);

    SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED);

    ULONGLONG next_print = GetTickCount64() + 1000;
    for (;;) {
        spin++;
        if ((spin & 0xFFFFFF) == 0) {
            Sleep(0);
            if (GetTickCount64() >= next_print) {
                print_priority(query);
                next_print += 1000;
            }
        }
    }
}
