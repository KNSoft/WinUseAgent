#include "pch.h"
#include "../CUA/Server.h"

typedef struct _LOCATE_REQUEST
{
    PCWSTR Path;
    LONG InputGeneration;
    HRESULT Status;
} LOCATE_REQUEST;

static
_Function_class_(USER_THREAD_START_ROUTINE)
NTSTATUS
NTAPI
LocateThread(_In_ PVOID Context)
{
    LOCATE_REQUEST* Request = (LOCATE_REQUEST*)Context;
    Request->Status = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    if (SUCCEEDED(Request->Status))
    {
        Request->Status = CuaControlPulse(Request->InputGeneration);
        if (SUCCEEDED(Request->Status))
        {
            Request->Status = Shell_LocateItem(Request->Path);
        }
        CoUninitialize();
    }
    return 0;
}

HRESULT
CuaLocate(
    _Inout_ CUA_COMMAND* Command)
{
    LOCATE_REQUEST Request;
    HRESULT Hr;
    HANDLE Thread;

    Request.Path = CuaString(&Command->Request->Parameters, CuaParamPath, L"");
    Request.InputGeneration = Command->InputGeneration;
    if (*Request.Path == UNICODE_NULL)
    {
        return CuaFail(Command, E_INVALIDARG, L"Path is required.");
    }
    // The released MLE 1.0.13-beta Locate helper uses a MAX_PATH buffer.
    if (wcslen(Request.Path) >= MAX_PATH)
    {
        return CuaFail(Command, HRESULT_FROM_WIN32(ERROR_FILENAME_EXCED_RANGE),
                       L"Locate requires a resolved path shorter than 260 characters with this MLE version.");
    }
    Hr = Err_NtStatusToHr(PS_CreateThread(NtCurrentProcess(), FALSE, LocateThread, &Request, &Thread, NULL));
    if (FAILED(Hr))
    {
        return Hr;
    }
    NtWaitForSingleObject(Thread, FALSE, NULL);
    NtClose(Thread);
    return Request.Status;
}
