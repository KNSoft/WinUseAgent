#pragma once

#include "Tools/CUA/Command.h"

EXTERN_C_START

int McpMain(VOID);

int
McpHelp(
    _In_ int Argc,
    _In_reads_(Argc) wchar_t** Argv);

HRESULT
McpListTools(
    _In_ IJsonValueStatics* Factory,
    _In_ int HelpArgc,
    _In_reads_opt_(HelpArgc) wchar_t** HelpArgv,
    _Outptr_ IJsonValue** Result);

CUA_METHOD
McpFindTool(
    _In_ PCWSTR Name);

HRESULT
McpSetChild(
    _In_ IJsonObject* Parent,
    _In_ PCWSTR Name,
    _In_ PVOID Child);

EXTERN_C_END

// All temporary COM references in these builders have a single cleanup path.
#define MCP_TRY(Call)           \
    do                          \
    {                           \
        Hr = (Call);            \
        if (FAILED(Hr))         \
        {                       \
            goto Exit;          \
        }                       \
    } while (0)

#define MCP_RELEASE(Object)                 \
    do                                      \
    {                                       \
        if ((Object) != NULL)               \
        {                                   \
            (Object)->lpVtbl->Release(Object); \
        }                                   \
    } while (0)
