// (C) 2026 Noverse (nohuto)
// https://github.com/nohuto
// https://discord.noverse.dev

#include <windows.h>
#include <aclapi.h>
#include <sddl.h>
#include <tlhelp32.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <wchar.h>
#include "riprobe.h"

#define WORKERS 16
#define LOAD_TIMEOUT_MS 3000
#define DUMP_TIMEOUT_MS 5000

typedef enum State {
    OK,
    DENIED,
    WOW64,
    LOAD_FAIL,
    LOAD_TIMEOUT,
    DUMP_FAIL,
    DUMP_TIMEOUT,
    FAIL
} State;

typedef struct Proc {
    DWORD pid;
    DWORD err;
    State state;
    char name[MAX_PATH];
    char result[48];
    char dump[RIPROBE_OUTPUT_MAX];
} Proc;

typedef struct Scan {
    Proc *items;
    LONG count;
    LONG next;
    DWORD skipped;
    uintptr_t dump_rva;
    wchar_t dir[MAX_PATH];
    wchar_t dll[MAX_PATH];
    wchar_t dll_name[MAX_PATH];
} Scan;

static int has(const char *s, const char *needle) {
    return s && strstr(s, needle) != NULL;
}

static void wait_before_close(void) {
    printf("\nPress Enter to close...");
    fflush(stdout);
    getchar();
}

static int exe_dir(wchar_t *out, DWORD out_len) {
    DWORD len = GetModuleFileNameW(NULL, out, out_len);
    if (!len || len >= out_len)
        return 0;
    while (len && out[len - 1] != L'\\' && out[len - 1] != L'/')
        --len;
    if (!len)
        return 0;
    out[len] = L'\0';
    return 1;
}

static int stage_dll(const wchar_t *src, Scan *scan) {
    wchar_t program_data[MAX_PATH];
    if (!GetEnvironmentVariableW(L"ProgramData", program_data, MAX_PATH))
        return 0;

    swprintf(scan->dir, MAX_PATH, L"%ls\\riflags", program_data);
    CreateDirectoryW(scan->dir, NULL);
    swprintf(scan->dll_name, MAX_PATH, L"riprobe_%lu_%lu.dll", (unsigned long)GetCurrentProcessId(), (unsigned long)GetTickCount());
    swprintf(scan->dll, MAX_PATH, L"%ls\\%ls", scan->dir, scan->dll_name);
    if (!CopyFileW(src, scan->dll, FALSE))
        return 0;

    PSECURITY_DESCRIPTOR sd = NULL;
    PACL dacl = NULL;
    BOOL present = FALSE, defaulted = FALSE;
    DWORD err = ERROR_INVALID_SECURITY_DESCR;
    if (ConvertStringSecurityDescriptorToSecurityDescriptorW(
            L"D:(A;;FRFX;;;AC)(A;;FRFX;;;S-1-15-2-2)", SDDL_REVISION_1, &sd, NULL) &&
        GetSecurityDescriptorDacl(sd, &present, &dacl, &defaulted))
        err = SetNamedSecurityInfoW(scan->dll, SE_FILE_OBJECT,
            DACL_SECURITY_INFORMATION | UNPROTECTED_DACL_SECURITY_INFORMATION, NULL, NULL, dacl, NULL);
    LocalFree(sd);
    return err == ERROR_SUCCESS;
}

static uintptr_t mod_base(DWORD pid, const wchar_t *name) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
    if (snap == INVALID_HANDLE_VALUE)
        return 0;

    uintptr_t base = 0;
    MODULEENTRY32W mod;
    ZeroMemory(&mod, sizeof(mod));
    mod.dwSize = sizeof(mod);
    if (Module32FirstW(snap, &mod)) {
        do {
            if (_wcsicmp(mod.szModule, name) == 0) {
                base = (uintptr_t)mod.modBaseAddr;
                break;
            }
        } while (Module32NextW(snap, &mod));
    }
    CloseHandle(snap);
    return base;
}

static int remote_free(HANDLE proc, DWORD pid, uintptr_t remote_mod) {
    uintptr_t local_k32 = (uintptr_t)GetModuleHandleW(L"kernel32.dll");
    uintptr_t local_free = (uintptr_t)GetProcAddress((HMODULE)local_k32, "FreeLibrary");
    uintptr_t remote_k32 = mod_base(pid, L"kernel32.dll");
    if (!local_k32 || !local_free || !remote_k32)
        return 0;

    HANDLE th = CreateRemoteThread(
        proc,
        NULL,
        0,
        (LPTHREAD_START_ROUTINE)(remote_k32 + (local_free - local_k32)),
        (void *)remote_mod,
        0,
        NULL);
    if (!th)
        return 0;
    WaitForSingleObject(th, 1000);
    CloseHandle(th);
    return 1;
}

static void set_result(Proc *p) {
    if (p->state != OK) {
        switch (p->state) {
        case DENIED: strcpy_s(p->result, sizeof(p->result), "denied"); break;
        case WOW64: strcpy_s(p->result, sizeof(p->result), "wow64"); break;
        case LOAD_FAIL: strcpy_s(p->result, sizeof(p->result), "load_fail"); break;
        case LOAD_TIMEOUT: strcpy_s(p->result, sizeof(p->result), "load_timeout"); break;
        case DUMP_FAIL: strcpy_s(p->result, sizeof(p->result), "dump_fail"); break;
        case DUMP_TIMEOUT: strcpy_s(p->result, sizeof(p->result), "dump_timeout"); break;
        default: strcpy_s(p->result, sizeof(p->result), "failed"); break;
        }
        return;
    }

    if (has(p->dump, "forced=yes")) {
        strcpy_s(p->result, sizeof(p->result), "forced");
    } else if (has(p->dump, "mouse=yes")) {
        strcpy_s(p->result, sizeof(p->result), "mouse");
    } else if (has(p->dump, "raw_other=yes")) {
        strcpy_s(p->result, sizeof(p->result), "raw_other");
    } else if (has(p->dump, "none")) {
        strcpy_s(p->result, sizeof(p->result), "none");
    } else {
        strcpy_s(p->result, sizeof(p->result), "unknown");
    }
}

static State dump_remote(Proc *p, const Scan *scan, HANDLE proc, uintptr_t remote_dll) {
    void *remote_out = VirtualAllocEx(proc, NULL, RIPROBE_OUTPUT_MAX, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!remote_out) {
        p->err = GetLastError();
        return DUMP_FAIL;
    }

    HANDLE dump = CreateRemoteThread(
        proc,
        NULL,
        0,
        (LPTHREAD_START_ROUTINE)(remote_dll + scan->dump_rva),
        remote_out,
        0,
        NULL);
    if (!dump) {
        p->err = GetLastError();
        VirtualFreeEx(proc, remote_out, 0, MEM_RELEASE);
        return DUMP_FAIL;
    }

    if (WaitForSingleObject(dump, DUMP_TIMEOUT_MS) != WAIT_OBJECT_0) {
        p->err = WAIT_TIMEOUT;
        CloseHandle(dump);
        return DUMP_TIMEOUT;
    }

    DWORD exit_code = 1;
    GetExitCodeThread(dump, &exit_code);
    CloseHandle(dump);
    State state = exit_code == 0 && ReadProcessMemory(proc, remote_out, p->dump, sizeof(p->dump), NULL) ? OK : DUMP_FAIL;
    if (state != OK)
        p->err = exit_code ? exit_code : GetLastError();
    p->dump[sizeof(p->dump) - 1] = '\0';
    VirtualFreeEx(proc, remote_out, 0, MEM_RELEASE);
    remote_free(proc, p->pid, remote_dll);
    return state;
}

static State inspect(Proc *p, const Scan *scan) {
    HANDLE proc = OpenProcess(
        PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION |
        PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_VM_READ,
        FALSE,
        p->pid);
    if (!proc) {
        p->err = GetLastError();
        return p->err == ERROR_ACCESS_DENIED ? DENIED : FAIL;
    }

    USHORT process_machine = IMAGE_FILE_MACHINE_UNKNOWN;
    USHORT native_machine = IMAGE_FILE_MACHINE_UNKNOWN;
    if (IsWow64Process2(proc, &process_machine, &native_machine) && process_machine != IMAGE_FILE_MACHINE_UNKNOWN) {
        CloseHandle(proc);
        return WOW64;
    }

    SIZE_T dll_len = (wcslen(scan->dll) + 1) * sizeof(wchar_t);
    void *remote_path = VirtualAllocEx(proc, NULL, dll_len, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!remote_path || !WriteProcessMemory(proc, remote_path, scan->dll, dll_len, NULL)) {
        p->err = GetLastError();
        if (remote_path)
            VirtualFreeEx(proc, remote_path, 0, MEM_RELEASE);
        CloseHandle(proc);
        return FAIL;
    }

    LPTHREAD_START_ROUTINE load_library =
        (LPTHREAD_START_ROUTINE)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "LoadLibraryW");
    HANDLE load = CreateRemoteThread(proc, NULL, 0, load_library, remote_path, 0, NULL);
    if (!load) {
        p->err = GetLastError();
        VirtualFreeEx(proc, remote_path, 0, MEM_RELEASE);
        CloseHandle(proc);
        return FAIL;
    }

    if (WaitForSingleObject(load, LOAD_TIMEOUT_MS) != WAIT_OBJECT_0) {
        p->err = WAIT_TIMEOUT;
        CloseHandle(load);
        CloseHandle(proc);
        return LOAD_TIMEOUT;
    }
    VirtualFreeEx(proc, remote_path, 0, MEM_RELEASE);

    DWORD exit_code = 0;
    BOOL got_exit = GetExitCodeThread(load, &exit_code);
    if (!got_exit || !exit_code) {
        p->err = got_exit ? 0 : GetLastError();
        CloseHandle(load);
        CloseHandle(proc);
        return LOAD_FAIL;
    }
    CloseHandle(load);

    uintptr_t remote_dll = mod_base(p->pid, scan->dll_name);
    State state = remote_dll ? dump_remote(p, scan, proc, remote_dll) : LOAD_FAIL;
    CloseHandle(proc);
    return state;
}

static DWORD WINAPI worker(void *arg) {
    Scan *scan = (Scan *)arg;
    for (;;) {
        LONG i = InterlockedIncrement(&scan->next) - 1;
        if (i >= scan->count)
            return 0;
        Proc *p = &scan->items[i];
        p->state = inspect(p, scan);
        set_result(p);
    }
}

static int list_procs(Scan *scan) {
    DWORD session = 0;
    if (!ProcessIdToSessionId(GetCurrentProcessId(), &session))
        return 0;

    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE)
        return 0;

    DWORD cap = 256;
    DWORD count = 0;
    Proc *items = (Proc *)calloc(cap, sizeof(*items));
    PROCESSENTRY32W pe;
    ZeroMemory(&pe, sizeof(pe));
    pe.dwSize = sizeof(pe);

    if (items && Process32FirstW(snap, &pe)) {
        do {
            DWORD proc_session = 0;
            if (pe.th32ProcessID == 0)
                continue;
            if (!ProcessIdToSessionId(pe.th32ProcessID, &proc_session) || proc_session != session) {
                ++scan->skipped;
                continue;
            }
            if (count == cap) {
                cap *= 2;
                Proc *next = (Proc *)realloc(items, cap * sizeof(*items));
                if (!next) {
                    free(items);
                    CloseHandle(snap);
                    return 0;
                }
                items = next;
                ZeroMemory(items + count, (cap - count) * sizeof(*items));
            }
            items[count].pid = pe.th32ProcessID;
            WideCharToMultiByte(CP_UTF8, 0, pe.szExeFile, -1, items[count].name, sizeof(items[count].name), NULL, NULL);
            ++count;
        } while (Process32NextW(snap, &pe));
    }

    CloseHandle(snap);
    scan->items = items;
    scan->count = (LONG)count;
    return items != NULL;
}

static int cmp_proc(const void *a, const void *b) {
    const Proc *pa = (const Proc *)a;
    const Proc *pb = (const Proc *)b;
    int by_name = _stricmp(pa->name, pb->name);
    if (by_name)
        return by_name;
    return (pa->pid > pb->pid) - (pa->pid < pb->pid);
}

static int prepare(Scan *scan) {
    wchar_t src[MAX_PATH];
    ZeroMemory(scan, sizeof(*scan));

    if (!exe_dir(src, MAX_PATH) || wcscat_s(src, MAX_PATH, L"riprobe.dll") != 0 || !stage_dll(src, scan))
        return 0;

    HMODULE local_dll = LoadLibraryW(scan->dll);
    FARPROC local_dump = local_dll ? GetProcAddress(local_dll, "RawInputProbeDump") : NULL;
    scan->dump_rva = local_dump ? (uintptr_t)local_dump - (uintptr_t)local_dll : 0;
    if (local_dll)
        FreeLibrary(local_dll);
    return scan->dump_rva != 0;
}

static void cleanup(const Scan *scan) {
    if (!DeleteFileW(scan->dll))
        MoveFileExW(scan->dll, NULL, MOVEFILE_DELAY_UNTIL_REBOOT);
    RemoveDirectoryW(scan->dir);
}

static void print_one(const Proc *p) {
    printf("%-6lu %-28s %s", (unsigned long)p->pid, p->name, p->result);
    if (p->state != OK && p->err)
        printf(" (%lu)", (unsigned long)p->err);
    printf("\n");
}

static int run_scan(void) {
    Scan scan;
    if (!prepare(&scan) || !list_procs(&scan)) {
        printf("setup failed\n");
        if (scan.dll[0])
            cleanup(&scan);
        return 2;
    }

    DWORD threads = WORKERS;
    if (threads > (DWORD)scan.count)
        threads = (DWORD)scan.count;

    HANDLE *pool = (HANDLE *)calloc(threads, sizeof(*pool));
    if (!pool) {
        printf("setup failed\n");
        cleanup(&scan);
        return 2;
    }
    DWORD started = 0;
    while (started < threads && (pool[started] = CreateThread(NULL, 0, worker, &scan, 0, NULL)) != NULL)
        ++started;
    if (!started) {
        printf("setup failed\n");
        free(pool);
        cleanup(&scan);
        return 2;
    }
    WaitForMultipleObjects(started, pool, TRUE, INFINITE);
    for (DWORD i = 0; i < started; ++i)
        CloseHandle(pool[i]);
    free(pool);

    qsort(scan.items, scan.count, sizeof(scan.items[0]), cmp_proc);

    printf("PID    Process                      Result\n");
    printf("-----  ---------------------------  ------------------------------\n");
    for (LONG i = 0; i < scan.count; ++i) {
        print_one(&scan.items[i]);
    }
    printf("\n%lu processes outside this session skipped\n", (unsigned long)scan.skipped);
    free(scan.items);
    cleanup(&scan);
    return 0;
}

int main(void) {
    SetConsoleOutputCP(CP_UTF8);
    int rc = run_scan();
    wait_before_close();
    return rc;
}
