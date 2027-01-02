// (C) 2026 Noverse (nohuto)
// https://github.com/nohuto
// https://discord.noverse.dev

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>

typedef LONG NTSTATUS;
#include <d3dkmthk.h>

static void query_hwsch(const wchar_t *name)
{
    HDC hdc = CreateDCW(L"DISPLAY", name, NULL, NULL);
    if (!hdc)
        return;

    D3DKMT_OPENADAPTERFROMHDC open = { 0 };
    open.hDc = hdc;
    if (D3DKMTOpenAdapterFromHdc(&open) >= 0) {
        UINT caps29 = 0;
        UINT caps30 = 0;
        D3DKMT_QUERYADAPTERINFO info29 = { open.hAdapter, KMTQAITYPE_WDDM_2_9_CAPS, &caps29, sizeof(caps29) };
        D3DKMT_QUERYADAPTERINFO info30 = { open.hAdapter, KMTQAITYPE_WDDM_3_0_CAPS, &caps30, sizeof(caps30) };
        NTSTATUS st29 = D3DKMTQueryAdapterInfo(&info29);
        NTSTATUS st30 = D3DKMTQueryAdapterInfo(&info30);

        wprintf(L"%ls\n", name ? name : L"(primary)");
        printf("  AdapterLuid=%08lx:%08lx VidPnSourceId=%u hAdapter=%u\n",
            (ULONG)open.AdapterLuid.HighPart, open.AdapterLuid.LowPart, open.VidPnSourceId, open.hAdapter);
        if (st29 >= 0)
            printf("  WDDM_2_9 HWSCH DriverSupportState=%u Enabled=%u\n", caps29 & 3u, (caps29 >> 2) & 1u);
        else
            printf("  WDDM_2_9 status=0x%08lx\n", (ULONG)st29);

        if (st30 >= 0)
            printf("  WDDM_3_0 HWFLIPQUEUE DriverSupportState=%u Enabled=%u DisplayableSupported=%u\n",
                caps30 & 3u, (caps30 >> 2) & 1u, (caps30 >> 3) & 1u);
        else
            printf("  WDDM_3_0 status=0x%08lx\n", (ULONG)st30);

        D3DKMT_CLOSEADAPTER close = { open.hAdapter };
        D3DKMTCloseAdapter(&close);
    }

    DeleteDC(hdc);
}

int wmain(void)
{
    DISPLAY_DEVICEW dd = { 0 };
    dd.cb = sizeof(dd);
    for (DWORD i = 0; EnumDisplayDevicesW(NULL, i, &dd, 0); i++) {
        if (dd.StateFlags & DISPLAY_DEVICE_ACTIVE)
            query_hwsch(dd.DeviceName);
        ZeroMemory(&dd, sizeof(dd));
        dd.cb = sizeof(dd);
    }

    return 0;
}
