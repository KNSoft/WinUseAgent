#include "pch.h"
#include "Server.h"
#include <rpc.h>

HRESULT
CuaLocator(
    _Inout_ CUA_COMMAND* Command,
    _Out_ UIA_LOCATOR* Locator)
{
    const CUA_PARAMETERS* Args = &Command->Request->Parameters;
    RtlZeroMemory(Locator, sizeof(*Locator));
    Locator->InputGeneration = Command->InputGeneration;
    if (CuaHas(Args, CuaParamRuntimeId))
    {
        return CuaParseRuntimeId(Command, CuaParamRuntimeId, Locator->Id, &Locator->IdCount);
    }
    Locator->ControlType = CuaNumber(Args, CuaParamControlType, 0);
    PCWSTR Match = CuaString(Args, Locator->ControlType != 0 ? CuaParamName : CuaParamAutomationId, L"");
    if (wcslen(Match) >= ARRAYSIZE(Locator->Match))
    {
        return CuaFail(Command, E_INVALIDARG, L"Locator strings are limited to 1024 UTF-16 units.");
    }
    Str_CopyW(Locator->Match, Match);
    return CuaHas(Args, CuaParamRoot) ? CuaParseRuntimeId(Command, CuaParamRoot, Locator->Root, &Locator->RootCount)
                                      : S_OK;
}

static
DWORD
Remaining(
    _In_ ULONGLONG Deadline)
{
    ULONGLONG Now = _Inline_GetTickCount64();
    return Deadline > Now ? (DWORD)(Deadline - Now) : 0;
}

static
HRESULT
Ambiguous(
    _Inout_ CUA_COMMAND* Command,
    _In_ const UIA_SAMPLE* Sample)
{
    WCHAR Message[512];
    Str_PrintfW(Message,
                L"Locator matched %ld elements (first runtime IDs: %.140ls; %.140ls). "
                L"Narrow the Root or use a RuntimeId. No input was sent.",
                Sample->Matches, Sample->Candidates[0], Sample->Candidates[1]);
    return CuaFail(Command, HRESULT_FROM_WIN32(ERROR_DUP_NAME), Message);
}

HRESULT
CuaElementAction(
    _Inout_ CUA_COMMAND* Command,
    _In_ const CUA_WINDOW* Window,
    _In_ const UIA_LOCATOR* Locator,
    _In_ UIA_ACTION Operation,
    _In_opt_ PCWSTR Value,
    _Out_opt_ POINT* Point)
{
    UIA_SAMPLE Sample;
    const CUA_PARAMETERS* Args = &Command->Request->Parameters;
    DWORD Budget = CuaNumber(Args, CuaParamWaitMs, WUA_UIA_DEFAULT_TIMEOUT_MS);
    ULONGLONG Deadline = _Inline_GetTickCount64() + Budget;
    HRESULT Hr;
    if (Locator->IdCount == 0 || CuaHas(Args, CuaParamWaitMs))
    {
        for (;;)
        {
            Hr = CuaCheckInput(Command);
            if (RpcServerTestCancel(NULL) == RPC_S_OK)
            {
                return HRESULT_FROM_WIN32(RPC_S_CALL_CANCELLED);
            }
            if (FAILED(Hr) || CuaSameWindow(Window) == FALSE)
            {
                return FAILED(Hr) ? Hr : HRESULT_FROM_WIN32(ERROR_INVALID_WINDOW_HANDLE);
            }
            if ((Budget = Remaining(Deadline)) == 0)
            {
                return CuaFail(Command, HRESULT_FROM_WIN32(ERROR_TIMEOUT), L"No unique ready target before timeout.");
            }
            Hr = UiaAct(Command->Server->Uia, Window->Handle, Locator, UiaActionProbe, NULL, Budget, NULL, &Sample);
            if (Hr == HRESULT_FROM_WIN32(ERROR_DUP_NAME))
            {
                return Ambiguous(Command, &Sample);
            }
            if (FAILED(Hr) && Hr != HRESULT_FROM_WIN32(ERROR_BUSY))
            {
                return Hr;
            }
            if (Hr == S_OK && Sample.Matches == 1 && Sample.Enabled &&
                (Operation != UiaActionClickPoint || Sample.Visible))
            {
                break;
            }
            PS_DelayExec(min(Remaining(Deadline), 100));
        }
    }
    if ((Budget = Remaining(Deadline)) == 0 || CuaSameWindow(Window) == FALSE)
    {
        return CuaFail(Command, HRESULT_FROM_WIN32(ERROR_RETRY), L"The window or deadline changed before input.");
    }
    // Resolve once more on the MTA. Only this call may submit input.
    if (RpcServerTestCancel(NULL) == RPC_S_OK)
    {
        return HRESULT_FROM_WIN32(RPC_S_CALL_CANCELLED);
    }
    Hr = UiaAct(Command->Server->Uia, Window->Handle, Locator, Operation, Value, Budget, Point, &Sample);
    if (Hr == HRESULT_FROM_WIN32(ERROR_DUP_NAME))
    {
        return Ambiguous(Command, &Sample);
    }
    if (FAILED(Hr) && FAILED(CuaCheckInput(Command)))
    {
        return Command->Error.Status;
    }
    return Hr;
}

typedef struct _WINDOW_SEARCH
{
    PCWSTR Title;
    HWND Found;
    LONG Count;
} WINDOW_SEARCH;

static
HRESULT
FindWindowTitle(
    _Inout_ WINDOW_SEARCH* Search,
    _In_ ULONGLONG Deadline)
{
    HWND* Windows;
    ULONG Count;
    WCHAR Title[1025];
    HRESULT Hr = CuaWindowList(&Windows, &Count);
    if (FAILED(Hr))
    {
        return Hr;
    }
    for (ULONG Index = 0; Index < Count && Windows[Index] != HWND_BOTTOM; ++Index)
    {
        if (Remaining(Deadline) == 0)
        {
            Hr = HRESULT_FROM_WIN32(ERROR_TIMEOUT);
            break;
        }
        if (IsWindowVisible(Windows[Index]) && UI_GetWindowTextW(Windows[Index], Title) > 0 &&
            wcscmp(Title, Search->Title) == 0)
        {
            Search->Found = Windows[Index];
            ++Search->Count;
        }
    }
    Mem_Free(Windows);
    return Hr;
}

HRESULT
CuaWaitFor(
    _Inout_ CUA_COMMAND* Command)
{
    const CUA_PARAMETERS* Args = &Command->Request->Parameters;
    PCWSTR State = CuaString(Args, CuaParamState, L"");
    WINDOW_SEARCH Search = {CuaString(Args, CuaParamTitle, NULL)};
    LOGICAL Element =
        CuaHas(Args, CuaParamRuntimeId) || CuaHas(Args, CuaParamAutomationId) || CuaHas(Args, CuaParamControlType);
    LOGICAL Absent = Str_EqualIW(State, L"absent"), Matched = FALSE;
    CUA_WINDOW Window = {0};
    UIA_LOCATOR Locator;
    UIA_SAMPLE Sample = {-1};
    IJsonObject* Result = NULL;
    ULONGLONG Deadline = _Inline_GetTickCount64() + CuaNumber(Args, CuaParamWaitMs, 5000);
    DWORD Left;
    HRESULT Last = HRESULT_FROM_WIN32(ERROR_TIMEOUT), Hr;
    ULONG Handle = 0;
    if (Search.Title == NULL && (!Str_HexToUIntW(CuaString(Args, CuaParamHandle, L""), &Handle) || Handle == 0))
    {
        return CuaFail(Command, E_INVALIDARG, L"WaitFor requires a nonzero hexadecimal Handle or an exact Title.");
    }
    if (Search.Title != NULL && wcslen(Search.Title) >= 1024)
    {
        return CuaFail(Command, E_INVALIDARG, L"Window titles must be shorter than 1024 UTF-16 units.");
    }
    if (Element && (FAILED(Hr = CuaLocator(Command, &Locator)) || FAILED(Hr = CuaTargetWindow(Command, &Window))))
    {
        return Hr;
    }
    while ((Left = Remaining(Deadline)) != 0)
    {
        if (RpcServerTestCancel(NULL) == RPC_S_OK)
        {
            return HRESULT_FROM_WIN32(RPC_S_CALL_CANCELLED);
        }
        if (Element)
        {
            if (CuaSameWindow(&Window) == FALSE)
            {
                Last = HRESULT_FROM_WIN32(ERROR_INVALID_WINDOW_HANDLE);
                Sample.Matches = -1;
                break;
            }
            Search.Found = Window.Handle;
            UIA_SAMPLE Attempt;
            Last = UiaAct(Command->Server->Uia, Window.Handle, &Locator, UiaActionProbe,
                          CuaString(Args, CuaParamText, NULL), min(Left, WUA_UIA_DEFAULT_TIMEOUT_MS), NULL, &Attempt);
            if (Last == S_OK || Last == HRESULT_FROM_WIN32(ERROR_DUP_NAME))
            {
                Sample = Attempt;
            }
        } else
        {
            Search.Count = 0;
            Search.Found = NULL;
            if (Search.Title != NULL)
            {
                Last = FindWindowTitle(&Search, Deadline);
                if (FAILED(Last))
                {
                    Sample.Matches = -1;
                    break;
                }
            } else if (IsWindow((HWND)UI_32ToHandle(Handle)) && CuaOverlayWindow((HWND)UI_32ToHandle(Handle)) == FALSE)
            {
                if (NtUserGetAncestor((HWND)UI_32ToHandle(Handle), GA_ROOT) != (HWND)UI_32ToHandle(Handle))
                {
                    return CuaFail(Command, E_INVALIDARG, L"Window Handle must identify a top-level window.");
                }
                Search.Count = 1;
                Search.Found = (HWND)UI_32ToHandle(Handle);
            }
            Sample.Matches = Search.Count;
            Sample.Visible = Search.Found != NULL && IsWindowVisible(Search.Found);
            Sample.Enabled = Search.Found != NULL && IsWindowEnabled(Search.Found);
            Last = Search.Count > 1 ? HRESULT_FROM_WIN32(ERROR_DUP_NAME) : S_OK;
        }
        if (Last == HRESULT_FROM_WIN32(ERROR_DUP_NAME) || Last == E_ACCESSDENIED)
        {
            break;
        }
        Matched = Last == S_OK &&
                  (Absent ? Sample.Matches == 0
                          : Sample.Matches == 1 &&
                                (Str_EqualIW(State, L"present") || (Str_EqualIW(State, L"visible") && Sample.Visible) ||
                                 (Str_EqualIW(State, L"enabled") && Sample.Enabled) ||
                                 (Str_EqualIW(State, L"text") && Sample.TextKnown && Sample.TextMatches)));
        if (Matched)
        {
            break;
        }
        PS_DelayExec(min(Remaining(Deadline), 100));
    }
    Hr = Data_JsonCreateObject(&Result);
    if (SUCCEEDED(Hr))
    {
        Hr = Data_JsonObjectSetBoolean(Command->Factory, Result, L"matched", Matched);
    }
    if (SUCCEEDED(Hr))
    {
        Hr = Data_JsonObjectSetNumber(Command->Factory, Result, L"matches", Sample.Matches);
    }
    if (SUCCEEDED(Hr))
    {
        Hr = Data_JsonObjectSetNumber(Command->Factory, Result, L"last_probe_status", Last);
    }
    if (SUCCEEDED(Hr) && Search.Found != NULL && (Element || Sample.Matches == 1))
    {
        Hr = CuaSetWindowHandle(Command->Factory, Result, L"window_handle", Search.Found);
    }
    if (SUCCEEDED(Hr) && Sample.Matches == 1)
    {
        Hr = Data_JsonObjectSetBoolean(Command->Factory, Result, L"enabled", Sample.Enabled);
        if (SUCCEEDED(Hr))
        {
            Hr = Data_JsonObjectSetBoolean(Command->Factory, Result, L"visible", Sample.Visible);
        }
        if (SUCCEEDED(Hr) && Sample.TextKnown)
        {
            Hr = Data_JsonObjectSetBoolean(Command->Factory, Result, L"text_matches", Sample.TextMatches);
        }
        if (SUCCEEDED(Hr) && Element)
        {
            Hr = Data_JsonObjectSetString(Command->Factory, Result, L"runtime_id", Sample.Candidates[0],
                                          (ULONG)wcslen(Sample.Candidates[0]));
        }
    }
    if (SUCCEEDED(Hr))
    {
        Hr = Result->lpVtbl->QueryInterface(Result, &IID_IJsonValue, (void**)&Command->Result);
    }
    if (Result != NULL)
    {
        Result->lpVtbl->Release(Result);
    }
    if (FAILED(Hr) || Matched)
    {
        return Hr;
    }
    if (Last == HRESULT_FROM_WIN32(ERROR_DUP_NAME))
    {
        return Element ? Ambiguous(Command, &Sample) : CuaFail(Command, Last, L"Multiple windows match this title.");
    }
    if (Last == E_ACCESSDENIED)
    {
        return CuaFail(Command, Last, L"Text from this control is not readable.");
    }
    return CuaFail(Command, HRESULT_FROM_WIN32(ERROR_TIMEOUT), L"Condition not confirmed; see the last sample.");
}
