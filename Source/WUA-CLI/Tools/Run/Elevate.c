#include "pch.h"

_Ret_maybenull_
IJsonObject*
RunElevate(
    _In_ PCWSTR Program,
    _In_opt_ PCWSTR Arguments)
{
    IJsonObject* j;
    W32ERROR Error;

    if (Program == NULL || *Program == UNICODE_NULL)
    {
        return BuildErrorOutput(E_INVALIDARG, "Parameter \"Program\" is required.");
    }

    Error = Shell_Exec(Program, Arguments, L"runas", SW_SHOWNORMAL, NULL);
    if (Error == ERROR_SUCCESS)
    {
        j = BuildSuccessOutput(NULL);
    } else
    {
        j = BuildErrorOutput(HRESULT_FROM_WIN32(Error), "Shell_Exec failed with error %lu.", Error);
    }
    return j;
}
