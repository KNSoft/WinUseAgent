#include "pch.h"
#include "Server.h"

#define ROUND_IDLE_MS 60000
enum { ControlUnavailable, ControlReady, ControlActive, ControlStopped };
static volatile LONG State, Generation, LastUse, LastPulse;
static ULONG_PTR InputTag;
static HANDLE Thread, Request, Answer;
static ULONG ThreadId;
// Requests are serialized by the Worker's action gate. Only the message thread changes round state.
static CUA_METHOD Method;
static LONG ExpectedGeneration;
static HRESULT AnswerStatus;
static LOGICAL EscDown, ConsumeEsc;

static
VOID
EndRound(
    _In_ LONG NextState)
{
    InterlockedExchange(&State, NextState);
    InterlockedIncrement(&Generation);
}

static
LRESULT
CALLBACK
KeyActivity(
    _In_ int Code,
    _In_ WPARAM WParam,
    _In_ LPARAM LParam)
{
    if (Code == HC_ACTION)
    {
        const KBDLLHOOKSTRUCT* Key = (const KBDLLHOOKSTRUCT*)LParam;
        if (Key->vkCode == VK_ESCAPE && ((Key->flags & LLKHF_INJECTED) == 0 || Key->dwExtraInfo != InputTag))
        {
            if ((Key->flags & LLKHF_UP) != 0)
            {
                EscDown = FALSE;
                if (ConsumeEsc != FALSE)
                {
                    ConsumeEsc = FALSE;
                    return 1;
                }
            } else
            {
                if (EscDown == FALSE && State == ControlActive)
                {
                    EndRound(ControlStopped);
                    ConsumeEsc = TRUE;
                    PostThreadMessageW(ThreadId, WM_NULL, 0, 0); // Hide and release outside the hook.
                }
                EscDown = TRUE;
                if (ConsumeEsc != FALSE)
                {
                    return 1; // Consume the entire press, including auto-repeat and the matching key-up.
                }
            }
        }
    }
    return CallNextHookEx(NULL, Code, WParam, LParam);
}

static
HRESULT
ChangeRound(VOID)
{
    if (Generation != ExpectedGeneration)
    {
        return HRESULT_FROM_WIN32(ERROR_CANCELLED);
    }
    if (Method == CuaMethodControlEnd)
    {
        if (State != ControlStopped && State != ControlUnavailable)
        {
            EndRound(ControlReady);
        }
        CuaOverlayHide();
        return S_OK;
    }
    if (State == ControlStopped && (Method != CuaMethodControlBegin || ConsumeEsc != FALSE))
    {
        return HRESULT_FROM_WIN32(ERROR_CANCELLED);
    }
    CuaControlUsed();
    if (State != ControlActive)
    {
        if (State == ControlStopped)
        {
            InterlockedIncrement(&Generation); // Invalidate calls received while stopped, too.
        }
        InterlockedExchange(&LastPulse, (LONG)((DWORD)_Inline_GetTickCount64() - 1000));
        InterlockedExchange(&State, ControlActive);
        HRESULT Hr = CuaOverlayShow();
        if (FAILED(Hr) && State == ControlActive)
        {
            EndRound(ControlUnavailable);
        }
        if (State != ControlActive)
        {
            CuaOverlayHide();
            return State == ControlStopped ? HRESULT_FROM_WIN32(ERROR_CANCELLED) : HRESULT_FROM_WIN32(ERROR_NOT_READY);
        }
    }
    return S_OK;
}

static
_Function_class_(USER_THREAD_START_ROUTINE)
NTSTATUS
NTAPI
Monitor(
    _In_ PVOID Parameter)
{
    CUA_SERVER* Server = (CUA_SERVER*)Parameter;
    MSG Message;
    DWORD Timeout = INFINITE;
    HHOOK Hook = SetWindowsHookExW(WH_KEYBOARD_LL, KeyActivity, (HMODULE)&__ImageBase, 0);
    PeekMessageW(&Message, NULL, 0, 0, PM_NOREMOVE);
    if (Hook != NULL)
    {
        EscDown = GetAsyncKeyState(VK_ESCAPE) < 0;
        InterlockedExchange(&State, ControlReady);
    }
    NtSetEvent(Answer, NULL);
    while (Hook != NULL)
    {
        DWORD Wait = MsgWaitForMultipleObjectsEx(1, &Request, Timeout, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        if (Wait == WAIT_FAILED)
        {
            break;
        }
        while (PeekMessageW(&Message, NULL, 0, 0, PM_REMOVE))
        {
            if (Message.message == WM_QUIT)
            {
                goto Exit;
            }
            DispatchMessageW(&Message);
        }
        if (Wait == WAIT_OBJECT_0)
        {
            AnswerStatus = ChangeRound();
            NtSetEvent(Answer, NULL);
        }
        DWORD Now = (DWORD)_Inline_GetTickCount64();
        DWORD SincePulse = Now - (DWORD)ReadAcquire(&LastPulse);
        if (State == ControlActive && FAILED(CuaOverlayUpdate(SincePulse)) && State == ControlActive)
        {
            EndRound(ControlUnavailable);
        }
        LOGICAL Expired = State == ControlActive && Now - (DWORD)ReadAcquire(&LastUse) >= ROUND_IDLE_MS;
        if ((Expired != FALSE || ReadAcquire(&Server->HeldButtons) != 0) &&
            PS_WaitForObject(Server->Gate, 0) == STATUS_WAIT_0)
        {
            if (Expired != FALSE && State == ControlActive &&
                (DWORD)_Inline_GetTickCount64() - (DWORD)ReadAcquire(&LastUse) >= ROUND_IDLE_MS)
            {
                EndRound(ControlReady);
            }
            if (Server->HeldGeneration != CuaInputGeneration())
            {
                CuaReleaseButtons(Server);
            }
            NtReleaseMutant(Server->Gate, NULL);
        }
        if (State != ControlActive)
        {
            CuaOverlayHide();
        }
        Timeout = State == ControlActive ? (SincePulse < 600 ? 25 : 1000) :
                  ReadAcquire(&Server->HeldButtons) != 0 ? 50 : INFINITE;
    }
Exit:
    EndRound(ControlUnavailable);
    if (Hook != NULL)
    {
        UnhookWindowsHookEx(Hook);
    }
    CuaOverlayClose();
    return STATUS_SUCCESS;
}

VOID
CuaControlStart(
    _In_ CUA_SERVER* Server)
{
    GUID Tag;
    if (FAILED(CoCreateGuid(&Tag)) ||
        !NT_SUCCESS(NtCreateEvent(&Request, EVENT_ALL_ACCESS, NULL, SynchronizationEvent, FALSE)) ||
        !NT_SUCCESS(NtCreateEvent(&Answer, EVENT_ALL_ACCESS, NULL, SynchronizationEvent, FALSE)))
    {
        return;
    }
    // The window manager can narrow extra info to 32 bits on a mixed-bitness desktop.
    InputTag = Tag.Data1 | 1u;
    if (NT_SUCCESS(PS_CreateThread(NtCurrentProcess(), FALSE, Monitor, Server, &Thread, &ThreadId)))
    {
        NtWaitForSingleObject(Answer, FALSE, NULL);
    }
}

VOID
CuaControlStop(VOID)
{
    if (Thread != NULL)
    {
        PostThreadMessageW(ThreadId, WM_QUIT, 0, 0);
        NtWaitForSingleObject(Thread, FALSE, NULL);
        NtClose(Thread);
        Thread = NULL;
    }
    if (Request != NULL)
    {
        NtClose(Request);
        Request = NULL;
    }
    if (Answer != NULL)
    {
        NtClose(Answer);
        Answer = NULL;
    }
}

VOID
CuaControlUsed(VOID)
{
    InterlockedExchange(&LastUse, (LONG)_Inline_GetTickCount64());
}

LONG
CuaInputGeneration(VOID)
{
    return ReadAcquire(&Generation);
}

HRESULT
CuaControlCheck(
    _In_ LONG Expected)
{
    LONG Current = ReadAcquire(&State);
    return Current == ControlUnavailable ? HRESULT_FROM_WIN32(ERROR_NOT_READY) :
           Current == ControlStopped || CuaInputGeneration() != Expected ? HRESULT_FROM_WIN32(ERROR_CANCELLED) : S_OK;
}

HRESULT
CuaControlPulse(
    _In_ LONG Expected)
{
    HRESULT Hr = CuaControlCheck(Expected);
    if (SUCCEEDED(Hr))
    {
        DWORD Now = (DWORD)_Inline_GetTickCount64();
        DWORD Previous = (DWORD)InterlockedExchange(&LastPulse, (LONG)Now);
        if (Now - Previous >= 25)
        {
            PostThreadMessageW(ThreadId, WM_NULL, 0, 0);
        }
    }
    return Hr;
}

static
HRESULT
ControlError(
    _Inout_ CUA_COMMAND* Command,
    _In_ HRESULT Hr)
{
    return FAILED(Hr) ? CuaFail(Command, Hr, Hr == HRESULT_FROM_WIN32(ERROR_CANCELLED) ?
        L"USER_CONTROL: this control round ended. Submitted input may have taken effect. "
        L"Do not retry. Begin a new round only at the user's request." :
        L"The Esc monitor or capture-excluded indicator is unavailable; desktop control did not start.") : S_OK;
}

HRESULT
CuaCheckInput(
    _Inout_ CUA_COMMAND* Command)
{
    return ControlError(Command, CuaControlCheck(Command->InputGeneration));
}

HRESULT
CuaControlRound(
    _Inout_ CUA_COMMAND* Command)
{
    CUA_METHOD Action = Command->Request->Method;
    if (ReadAcquire(&State) == ControlActive && Action != CuaMethodControlEnd)
    {
        CuaControlUsed();
        return CuaCheckInput(Command);
    }
    if (Thread == NULL)
    {
        return ControlError(Command, HRESULT_FROM_WIN32(ERROR_NOT_READY));
    }
    // The action gate is held until the reply. Do not put addresses in window/thread messages.
    HANDLE Handles[] = { Thread, Answer };
    Method = Action;
    ExpectedGeneration = Command->InputGeneration;
    NtSetEvent(Request, NULL);
    return ControlError(Command, NtWaitForMultipleObjects(ARRAYSIZE(Handles), Handles, WaitAny, FALSE, NULL) ==
        STATUS_WAIT_1 ? AnswerStatus : HRESULT_FROM_WIN32(ERROR_NOT_READY));
}

UINT
CuaSendTagged(
    _Inout_updates_(Count) INPUT* Inputs,
    _In_ UINT Count)
{
    for (UINT Index = 0; Index < Count; ++Index)
    {
        if (Inputs[Index].type == INPUT_MOUSE)
        {
            Inputs[Index].mi.dwExtraInfo = InputTag;
        } else
        {
            Inputs[Index].ki.dwExtraInfo = InputTag;
        }
    }
    return NtUserSendInput(Count, Inputs, sizeof(INPUT));
}

HRESULT
CuaControlStatus(
    _Inout_ CUA_COMMAND* Command)
{
    const PCWSTR States[] = { L"unavailable", L"ready", L"active", L"stopped" };
    PCWSTR Name = States[ReadAcquire(&State)];
    IJsonObject* Object = NULL;
    HRESULT Hr = Data_JsonCreateObject(&Object);
    if (SUCCEEDED(Hr))
    {
        Hr = Data_JsonObjectSetString(Command->Factory, Object, L"state", Name, (ULONG)wcslen(Name));
        if (SUCCEEDED(Hr))
        {
            Hr = Object->lpVtbl->QueryInterface(Object, &IID_IJsonValue, (void**)&Command->Result);
        }
        Object->lpVtbl->Release(Object);
    }
    return Hr;
}
