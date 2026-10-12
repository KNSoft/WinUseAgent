#include "pch.h"

#define IBM_CCSID_UTF16 1200

static
_Success_(return != FALSE)
LOGICAL
QueryProductName(
    _In_ PVOID VersionInfo,
    _In_ WORD Language,
    _In_ WORD CodePage,
    _Out_writes_(BufferCch) PWSTR Buffer,
    _In_ ULONG BufferCch)
{
    UINT u;
    WCHAR szSubBlock[64];
    PWSTR pszProductName;

    if (Str_PrintfW(szSubBlock,
                    L"\\StringFileInfo\\%04x%04x\\ProductName",
                    Language,
                    CodePage) == 0)
    {
        return FALSE;
    }
    return VerQueryValueW(VersionInfo, szSubBlock, (PVOID*)(&pszProductName), &u) &&
        pszProductName != NULL &&
        u != 0 &&
        Str_CopyExW(Buffer, BufferCch, pszProductName) != 0;
}

_Success_(return != FALSE)
LOGICAL
Util_Proc_GetProductName(
    _In_ PCWSTR File,
    _Out_writes_(BufferCch) PWSTR Buffer,
    _In_ ULONG BufferCch)
{
    DWORD dw, Ignored;
    UINT u;
    PVOID pInfo = NULL;
    UNICODE_STRING Path;
    LOGICAL Result = FALSE;
    struct
    {
        WORD Language;
        WORD CodePage;
    } *pTranslation;
    ULONG i, uTranslationCount;
    WORD wLanguage;

    if (BufferCch == 0)
    {
        return FALSE;
    }
    if (!NT_SUCCESS(NT_Win32PathToNtPath(File, &Path)))
    {
        return FALSE;
    }
    Path.Buffer[1] = L'\\';
    dw = GetFileVersionInfoSizeExW(FILE_VER_GET_LOCALISED, Path.Buffer, &Ignored);
    if (dw == 0)
    {
        goto Exit;
    }
    pInfo = Mem_Alloc(dw);
    if (pInfo == NULL)
    {
        goto Exit;
    }
    if (!GetFileVersionInfoExW(FILE_VER_GET_LOCALISED | FILE_VER_GET_PREFETCHED, Path.Buffer, 0, dw, pInfo))
    {
        goto Exit;
    }
    if (!VerQueryValueW(pInfo, L"\\VarFileInfo\\Translation", (PVOID*)(&pTranslation), &u))
    {
        goto Exit;
    }
    uTranslationCount = u / sizeof(*pTranslation);
    wLanguage = GetUserDefaultUILanguage();
    for (i = 0; i < uTranslationCount; i++)
    {
        if (pTranslation[i].Language == wLanguage &&
            QueryProductName(pInfo, pTranslation[i].Language, pTranslation[i].CodePage, Buffer, BufferCch))
        {
            Result = TRUE;
            goto Exit;
        }
    }
    if (QueryProductName(pInfo,
                         MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
                         IBM_CCSID_UTF16,
                         Buffer,
                         BufferCch) ||
        QueryProductName(pInfo,
                         MAKELANGID(LANG_NEUTRAL, SUBLANG_NEUTRAL),
                         IBM_CCSID_UTF16,
                         Buffer,
                         BufferCch) ||
        (uTranslationCount != 0 &&
         QueryProductName(pInfo, pTranslation[0].Language, pTranslation[0].CodePage, Buffer, BufferCch)))
    {
        Result = TRUE;
    }

Exit:
    Mem_Free(pInfo);
    NT_FreeNtPath(&Path);
    return Result;
}
