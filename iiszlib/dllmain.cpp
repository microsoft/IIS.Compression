// Copyright (c) Microsoft Corporation. All rights reserved.
// Licensed under the MIT license.

#include "stdafx.h"

DECLARE_DEBUG_PRINT_OBJECT2("iiszlib", DEBUG_FLAGS_ERROR);

INT         g_intWindowBits = ZLIB_PARAMETER_UNSET;
INT         g_intMemLevel   = ZLIB_PARAMETER_UNSET;
INT         g_intFlushMode  = ZLIB_PARAMETER_UNSET;
BOOL        g_fEnableZlibDeflate = FALSE;
HANDLE      g_hEventLog     = NULL;
BOOL        g_fEventRaised  = FALSE;

BOOL        g_useDefaultAllocator = FALSE;

VOID LoadGlobalConfiguration(VOID);

//
// Allocator: iisalloc.dll is loaded lazily (never in DllMain) from the directory
// of this module via LoadLibrary/GetProcAddress, so a missing DLL does not
// prevent this module from loading. Falls back to the CRT heap.
//
typedef void* (__cdecl *PFN_MI_MALLOC)(size_t size);
typedef void  (__cdecl *PFN_MI_FREE)(void* p);

static INIT_ONCE     s_initOnce = INIT_ONCE_STATIC_INIT;
static PFN_MI_MALLOC s_pfnMalloc = NULL;
static PFN_MI_FREE   s_pfnFree = NULL;

static BOOL CALLBACK
InitAllocator(
    PINIT_ONCE  initOnce,
    PVOID       parameter,
    PVOID *     context
)
{
    UNREFERENCED_PARAMETER(initOnce);
    UNREFERENCED_PARAMETER(parameter);
    UNREFERENCED_PARAMETER(context);

    if (g_useDefaultAllocator)
    {
        return TRUE;
    }

    HMODULE hSelf = NULL;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                            GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&InitAllocator),
                            &hSelf))
    {
        return TRUE;
    }

    WCHAR path[MAX_PATH];
    DWORD cch = GetModuleFileNameW(hSelf, path, MAX_PATH);
    if (cch == 0 || cch >= MAX_PATH)
    {
        return TRUE;
    }

    while (cch > 0 && path[cch - 1] != L'\\')
    {
        cch--;
    }
    const WCHAR dllName[] = IISALLOC_DLL_NAME;
    if (cch + _countof(dllName) > MAX_PATH)
    {
        return TRUE;
    }
    memcpy(path + cch, dllName, sizeof(dllName));

    // Intentionally never unloaded: memory may outlive this module.
    HMODULE hMimalloc = LoadLibraryExW(path, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (hMimalloc == NULL)
    {
        return TRUE;
    }

    PFN_MI_MALLOC pfnMalloc = reinterpret_cast<PFN_MI_MALLOC>(GetProcAddress(hMimalloc, "mi_malloc"));
    PFN_MI_FREE   pfnFree = reinterpret_cast<PFN_MI_FREE>(GetProcAddress(hMimalloc, "mi_free"));
    if (pfnMalloc != NULL && pfnFree != NULL)
    {
        s_pfnMalloc = pfnMalloc;
        s_pfnFree = pfnFree;
    }
    return TRUE;
}

//
// Must be called (via InitCompression) before any allocation; resolves the allocator once.
//
VOID
IisInitAllocator(
    VOID
)
{
    InitOnceExecuteOnce(&s_initOnce, InitAllocator, NULL, NULL);
}

PVOID
IisAlloc(
    SIZE_T size
)
{
    return s_pfnMalloc != NULL ? s_pfnMalloc(size) : malloc(size);
}

VOID
IisFree(
    PVOID ptr
)
{
    if (ptr == NULL)
    {
        return;
    }
    if (s_pfnFree != NULL)
    {
        s_pfnFree(ptr);
    }
    else
    {
        free(ptr);
    }
}

PVOID
IisZlibAlloc(
    PVOID   opaque,
    UINT    items,
    UINT    size
)
{
    UNREFERENCED_PARAMETER(opaque);
    return IisAlloc(static_cast<SIZE_T>(items) * size);
}

VOID
IisZlibFree(
    PVOID   opaque,
    PVOID   address
)
{
    UNREFERENCED_PARAMETER(opaque);
    IisFree(address);
}

BOOL APIENTRY
DllMain(
    HMODULE hModule,
    DWORD   dwReason,
    LPVOID  lpReserved
)
{
	switch (dwReason)
	{
	case DLL_PROCESS_ATTACH:
        LoadGlobalConfiguration();
        CREATE_DEBUG_PRINT_OBJECT;
        break;
	case DLL_THREAD_ATTACH:
	case DLL_THREAD_DETACH:
	case DLL_PROCESS_DETACH:
		break;
	}
	return TRUE;
}

VOID
LoadGlobalConfiguration(
    VOID
)
{
    DWORD dwType = 0;
    DWORD dwData = 0;
    DWORD cbData = 0;
    HKEY  hKey;

    if (RegOpenKeyEx(HKEY_LOCAL_MACHINE,
                     L"SOFTWARE\\Microsoft\\IIS Extensions\\IIS Compression\\IISZlib\\Parameters",
                     0,
                     KEY_READ,
                     &hKey) == ERROR_SUCCESS)
    {
        cbData = sizeof(dwData);
        if (RegQueryValueEx(hKey,
                            L"WindowBits",
                            NULL,
                            &dwType,
                            (LPBYTE) &dwData,
                            &cbData) == ERROR_SUCCESS &&
            dwType == REG_DWORD)
        {
            g_intWindowBits = (INT) dwData;
        }

        cbData = sizeof(dwData);
        if (RegQueryValueEx(hKey,
                            L"MemLevel",
                            NULL,
                            &dwType,
                            (LPBYTE) &dwData,
                            &cbData) == ERROR_SUCCESS &&
            dwType == REG_DWORD)
        {
            g_intMemLevel = (INT) dwData;
        }

        cbData = sizeof(dwData);
        if (RegQueryValueEx(hKey,
                            L"FlushMode",
                            NULL,
                            &dwType,
                            (LPBYTE) &dwData,
                            &cbData) == ERROR_SUCCESS &&
            dwType == REG_DWORD)
        {
            g_intFlushMode = (INT) dwData;
        }

        cbData = sizeof(dwData);
        if (RegQueryValueEx(hKey,
                            L"EnableZlibDeflate",
                            NULL,
                            &dwType,
                            (LPBYTE) &dwData,
                            &cbData) == ERROR_SUCCESS &&
            dwType == REG_DWORD)
        {
            g_fEnableZlibDeflate = !!dwData;
        }

        cbData = sizeof(dwData);
        if (RegQueryValueEx(hKey,
                            L"UseDefaultAllocator",
                            NULL,
                            &dwType,
                            (LPBYTE) &dwData,
                            &cbData) == ERROR_SUCCESS &&
            dwType == REG_DWORD)
        {
            g_useDefaultAllocator = !!dwData;
        }

        cbData = sizeof(dwData);
        if (RegQueryValueEx(hKey,
                            L"DebugFlags",
                            NULL,
                            &dwType,
                            (LPBYTE) &dwData,
                            &cbData) == ERROR_SUCCESS &&
            dwType == REG_DWORD)
        {
            DEBUG_FLAGS_VAR = dwData;
        }

        RegCloseKey(hKey);
    }
}
