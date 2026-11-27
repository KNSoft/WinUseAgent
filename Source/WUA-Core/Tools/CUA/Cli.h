#pragma once

#include "Command.h"

EXTERN_C_START

HRESULT
WuaCall(
    _Inout_ CUA_REQUEST* Request,
    _In_ const CUA_ROUTE* Route,
    _Outptr_ IJsonValue** Reply);

LOGICAL
WuaReplyOk(
    _In_ IJsonValue* Reply);

_Success_(return != FALSE)
LOGICAL
WuaTryInternalRole(
    _In_ int Argc,
    _In_reads_(Argc) wchar_t** Argv,
    _Out_ int* Status);

int
WuaCliMain(
    _In_ int Argc,
    _In_reads_(Argc) wchar_t** Argv,
    _In_ PCWSTR Tool);

EXTERN_C_END
