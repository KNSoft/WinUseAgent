#pragma once

#include "Command.h"

EXTERN_C_START

HRESULT
CuaSandboxCall(
    _Inout_ CUA_REQUEST* Request,
    _Outptr_ IJsonValue** Reply,
    _Out_ CUA_ERROR* Error);

int
CuaSandboxGuest(
    _In_ PCWSTR CallId);

EXTERN_C_END
