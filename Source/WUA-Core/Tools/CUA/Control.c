#include "pch.h"
#include "Server.h"

// One Worker per session. Observe activity only: no keys, characters or pointer positions are retained.
#define USER_IDLE_MS 2000
static volatile LONG LastActivity, Generation, Monitoring;
static ULONG_PTR InputTag;
static HANDLE MonitorThread, MonitorReady;
static ULONG MonitorTid;

static
VOID
Activity(VOID)
{
    InterlockedExchange(&LastActivity, (LONG)_Inline_GetTickCount64());
    InterlockedIncrement(&Generation);
}

static
LRESULT
CALLBACK
MouseActivity(
    _In_ int Code,
    _In_ WPARAM WParam,
    _In_ LPARAM LParam)
{
    if (Code == HC_ACTION)
    {
        const MSLLHOOKSTRUCT* Event = (const MSLLHOOKSTRUCT*)LParam;
        if ((Event->flags & LLMHF_INJECTED) == 0 || Event->dwExtraInfo != InputTag)
        {
            Activity();
        }
    }
    return CallNextHookEx(NULL, Code, WParam, LParam);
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
        const KBDLLHOOKSTRUCT* Event = (const KBDLLHOOKSTRUCT*)LParam;
        if ((Event->flags & LLKHF_INJECTED) == 0 || Event->dwExtraInfo != InputTag)
        {
            Activity();
        }
    }
    return CallNextHookEx(NULL, Code, WParam, LParam);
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
    LASTINPUTINFO Initial = { sizeof(Initial) };
    HHOOK Mouse = SetWindowsHookExW(WH_MOUSE_LL, MouseActivity, (HMODULE)&__ImageBase, 0);
    HHOOK Keys = SetWindowsHookExW(WH_KEYBOARD_LL, KeyActivity, (HMODULE)&__ImageBase, 0);
    PeekMessageW(&Message, NULL, 0, 0, PM_NOREMOVE);
    InterlockedExchange(&LastActivity,
                        GetLastInputInfo(&Initial) ? (LONG)Initial.dwTime : (LONG)_Inline_GetTickCount64());
    UINT_PTR Timer = Mouse != NULL && Keys != NULL ? SetTimer(NULL, 0, 150, NULL) : 0;
    if (Timer != 0)
    {
        InterlockedExchange(&Monitoring, TRUE);
    }
    NtSetEvent(MonitorReady, NULL);
    if (Monitoring != FALSE)
    {
        // Serialize cleanup with input. Never wait in a hook or suppress the user's event.
        while (GetMessageW(&Message, NULL, 0, 0) > 0)
        {
            if (Message.message == WM_TIMER && ReadAcquire(&Server->HeldButtons) != 0 &&
                PS_WaitForObject(Server->Gate, 0) == STATUS_WAIT_0)
            {
                if (Server->HeldGeneration != CuaInputGeneration())
                {
                    CuaReleaseButtons(Server);
                }
                NtReleaseMutant(Server->Gate, NULL);
            }
            DispatchMessageW(&Message);
        }
        KillTimer(NULL, Timer);
    }
    InterlockedExchange(&Monitoring, FALSE);
    if (Mouse != NULL)
    {
        UnhookWindowsHookEx(Mouse);
    }
    if (Keys != NULL)
    {
        UnhookWindowsHookEx(Keys);
    }
    return STATUS_SUCCESS;
}

VOID
CuaControlStart(
    _In_ CUA_SERVER* Server)
{
    GUID Tag;
    if (FAILED(CoCreateGuid(&Tag)) ||
        !NT_SUCCESS(NtCreateEvent(&MonitorReady, EVENT_ALL_ACCESS, NULL, NotificationEvent, FALSE)))
    {
        return;
    }
    // The window manager can narrow extra info to 32 bits on a mixed-bitness desktop.
    InputTag = Tag.Data1 | 1u;
    if (NT_SUCCESS(PS_CreateThread(NtCurrentProcess(), FALSE, Monitor, Server, &MonitorThread, &MonitorTid)))
    {
        NtWaitForSingleObject(MonitorReady, FALSE, NULL);
    }
    NtClose(MonitorReady);
}

VOID
CuaControlStop(
    VOID)
{
    if (MonitorThread != NULL)
    {
        PostThreadMessageW(MonitorTid, WM_QUIT, 0, 0);
        NtWaitForSingleObject(MonitorThread, FALSE, NULL);
        NtClose(MonitorThread);
        MonitorThread = NULL;
    }
}

LONG
CuaInputGeneration(
    VOID)
{
    return ReadAcquire(&Generation);
}

static
DWORD
PauseRemaining(
    VOID)
{
    DWORD Elapsed = (DWORD)_Inline_GetTickCount64() - (DWORD)ReadAcquire(&LastActivity);
    return Elapsed >= USER_IDLE_MS ? 0 : USER_IDLE_MS - Elapsed;
}

HRESULT
CuaControlCheck(
    _In_ LONG Expected)
{
    if (ReadAcquire(&Monitoring) == FALSE)
    {
        return HRESULT_FROM_WIN32(ERROR_NOT_READY);
    }
    return PauseRemaining() != 0 || Expected != CuaInputGeneration() ? HRESULT_FROM_WIN32(ERROR_BUSY) : S_OK;
}

HRESULT
CuaCheckInput(
    _Inout_ CUA_COMMAND* Command)
{
    HRESULT Hr = CuaControlCheck(Command->InputGeneration);
    return FAILED(Hr) ? CuaFail(Command, Hr,
                                Hr == HRESULT_FROM_WIN32(ERROR_BUSY)
                                    ? L"USER_CONTROL: user input paused this operation. Inspect before continuing."
                                    : L"Desktop activity monitoring is unavailable; input is paused.")
                      : S_OK;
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
    IJsonObject* Object = NULL;
    DWORD Remaining = PauseRemaining();
    PCWSTR State = ReadAcquire(&Monitoring) == FALSE ? L"unavailable" : Remaining != 0 ? L"user" : L"ready";
    HRESULT Hr = Data_JsonCreateObject(&Object);
    if (SUCCEEDED(Hr))
    {
        Hr = Data_JsonObjectSetString(Command->Factory, Object, L"state", State, (ULONG)wcslen(State));
        if (SUCCEEDED(Hr))
        {
            Hr = Data_JsonObjectSetNumber(Command->Factory, Object, L"remaining_ms", Remaining);
        }
        if (SUCCEEDED(Hr))
        {
            Hr = Object->lpVtbl->QueryInterface(Object, &IID_IJsonValue, (void**)&Command->Result);
        }
        Object->lpVtbl->Release(Object);
    }
    return Hr;
}
