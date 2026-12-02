// (C) 2026 Noverse (nohuto)
// https://github.com/nohuto
// https://discord.noverse.dev

#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "riprobe.h"

static void dump(char *out) {
    UINT count = 0;
    if (GetRegisteredRawInputDevices(NULL, &count, sizeof(RAWINPUTDEVICE)) == (UINT)-1) {
        snprintf(out, RIPROBE_OUTPUT_MAX, "error=%lu\n", GetLastError());
        return;
    }

    if (!count) {
        strcpy_s(out, RIPROBE_OUTPUT_MAX, "none\n");
        return;
    }

    RAWINPUTDEVICE *rid = (RAWINPUTDEVICE *)calloc(count, sizeof(*rid));
    if (!rid) {
        strcpy_s(out, RIPROBE_OUTPUT_MAX, "error=alloc\n");
        return;
    }

    if (GetRegisteredRawInputDevices(rid, &count, sizeof(*rid)) == (UINT)-1) {
        snprintf(out, RIPROBE_OUTPUT_MAX, "error=%lu\n", GetLastError());
        free(rid);
        return;
    }

    out[0] = '\0';
    for (UINT i = 0; i < count; ++i) {
        int mouse = rid[i].usUsagePage == 1 && rid[i].usUsage == 2;
        int forced = mouse && (rid[i].dwFlags & 0x8000) != 0;
        strncat_s(out, RIPROBE_OUTPUT_MAX, forced ? "forced=yes\n" : mouse ? "mouse=yes\n" : "raw_other=yes\n", _TRUNCATE);
    }
    free(rid);
}

__declspec(dllexport) DWORD WINAPI RawInputProbeDump(LPVOID out) {
    if (!out)
        return 1;
    dump((char *)out);
    return 0;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved) {
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH)
        DisableThreadLibraryCalls(instance);
    return TRUE;
}
