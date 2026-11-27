#include "pch.h"
#include "Command.h"
#include <math.h>

const CUA_PARAMETER_INFO CuaParameterInfo[CuaParamCount] = {
    { L"handle", L"handle", CuaStringParameter, FALSE },
    { L"backend", L"backend", CuaStringParameter, TRUE },
    { L"uia", L"uia", CuaBooleanParameter, TRUE },
    { L"timeout_ms", L"timeoutms", CuaNumberParameter, TRUE },
    { L"max_nodes", L"maxnodes", CuaNumberParameter, FALSE },
    { L"outfile", L"outfile", CuaStringParameter, FALSE },
    { L"runtime_id", L"runtimeid", CuaStringParameter, FALSE },
    { L"x", L"x", CuaNumberParameter, FALSE },
    { L"y", L"y", CuaNumberParameter, FALSE },
    { L"to_x", L"tox", CuaNumberParameter, FALSE },
    { L"to_y", L"toy", CuaNumberParameter, FALSE },
    { L"button", L"button", CuaStringParameter, FALSE },
    { L"axis", L"axis", CuaStringParameter, FALSE },
    { L"delta", L"delta", CuaNumberParameter, FALSE },
    { L"duration_ms", L"durationms", CuaNumberParameter, FALSE },
    { L"keys", L"keys", CuaKeysParameter, FALSE },
    { L"text", L"text", CuaStringParameter, FALSE },
    { L"method", L"method", CuaStringParameter, FALSE },
    { L"path", L"path", CuaStringParameter, FALSE },
    { L"session", L"session", CuaStringParameter, TRUE },
    { L"width", L"width", CuaNumberParameter, FALSE },
    { L"height", L"height", CuaNumberParameter, FALSE },
    { L"show", L"show", CuaBooleanParameter, FALSE },
    { L"max_depth", L"maxdepth", CuaNumberParameter, FALSE },
    { L"role", L"role", CuaStringParameter, FALSE },
    { L"name_contains", L"namecontains", CuaStringParameter, FALSE },
    { L"only_interactive", L"onlyinteractive", CuaBooleanParameter, FALSE },
    { L"process", L"process", CuaStringParameter, FALSE },
    { L"root", L"root", CuaStringParameter, FALSE },
    { L"screenshot", L"screenshot", CuaBooleanParameter, TRUE },
    { L"file", L"file", CuaStringParameter, FALSE },
    { L"program", L"program", CuaStringParameter, FALSE },
    { L"level", L"level", CuaStringParameter, FALSE },
    { L"arguments", L"--", CuaStringParameter, FALSE },
    { L"automation_id", L"automationid", CuaStringParameter, FALSE },
    { L"control_type", L"controltype", CuaNumberParameter, FALSE },
    { L"name", L"name", CuaStringParameter, FALSE },
    { L"state", L"state", CuaStringParameter, FALSE },
    { L"wait_ms", L"waitms", CuaNumberParameter, FALSE },
    { L"title", L"title", CuaStringParameter, FALSE }
};

#define P(Name) CUA_PARAM_BIT(Name)
#define IMAGE (P(OutFile) | P(Screenshot))
#define TARGET (P(Handle) | IMAGE)
#define XY (P(X) | P(Y))
#define LOCATOR (P(RuntimeId) | P(AutomationId) | P(ControlType) | P(Name) | P(Root))
#define ELEMENT (P(Handle) | LOCATOR | P(WaitMs))
#define OBSERVE (TARGET | P(Uia) | P(Backend) | P(Timeout) | P(MaxNodes) | P(MaxDepth) | \
                 P(Role) | P(NameContains) | P(OnlyInteractive) | P(Process) | P(Root))
static const CUA_METHOD_INFO Methods[] = {
    { CuaMethodUnknown },
    { CuaMethodCapabilities, L"capabilities" },
    { CuaMethodInspect, L"inspect", L"CUA", L"Inspect", L"", OBSERVE, 0,
        L"Observe the desktop and foreground UIA, or a window by handle. For a deep page, inspect uia_truncation_reason." },
    { CuaMethodLocate, L"locate", L"Run", L"Locate", L"", P(Path), P(Path), L"Select a path in Explorer." },
    { CuaMethodActivate, L"activate", L"CUA", L"Window", L"Activate", TARGET, P(Handle), L"Activate a window." },
    { CuaMethodMinimize, L"minimize", L"CUA", L"Window", L"Minimize", TARGET, P(Handle), L"Minimize a window." },
    { CuaMethodMaximize, L"maximize", L"CUA", L"Window", L"Maximize", TARGET, P(Handle), L"Maximize a window." },
    { CuaMethodCloseWindow, L"close_window", L"CUA", L"Window", L"Close", TARGET, P(Handle),
        L"Request that a window close; check for a confirmation dialog." },
    { CuaMethodSessionEnableChildSession, L"session.enable_child_session", L"CUA", L"Session",
        L"EnableChildSession", 0, 0, L"Change machine settings for Windows child logon sessions; may prompt for UAC." },
    { CuaMethodSessionList, L"session.list", L"CUA", L"Session", L"List", 0, 0,
        L"List Windows logon sessions; session=Sandbox checks the explicitly created Windows Sandbox." },
    { CuaMethodSessionCreateChild, L"session.create_child", L"CUA", L"Session", L"CreateChild",
        P(Width) | P(Height) | P(Show), 0,
        L"Create or reuse a child desktop only to avoid interrupting the user. Returns its numeric session ID. "
        L"Single-instance apps may not run separately." },
    { CuaMethodSessionPreview, L"session.preview", L"CUA", L"Session", L"Preview", P(Session) | P(Show),
        P(Session) | P(Show), L"Show or hide the preview of an owned child desktop." },
    { CuaMethodSessionDestroy, L"session.destroy", L"CUA", L"Session", L"Destroy", P(Session), P(Session),
        L"End an owned child desktop or discard the explicitly created Windows Sandbox." },
    { CuaMethodClick, L"click", L"CUA", L"Mouse", L"Click", TARGET | XY | P(Button), XY,
        L"Click pixels from the latest screenshot of this same handle and session. Prefer element_click for a UIA target." },
    { CuaMethodDoubleClick, L"double_click", L"CUA", L"Mouse", L"DoubleClick", TARGET | XY | P(Button), XY,
        L"Double-click a screenshot point." },
    { CuaMethodMove, L"move", L"CUA", L"Mouse", L"Move", TARGET | XY, XY, L"Move to a screenshot point." },
    { CuaMethodScroll, L"scroll", L"CUA", L"Mouse", L"Wheel", TARGET | XY | P(Delta) | P(Axis), XY,
        L"Scroll at a screenshot point. Positive delta is up/right." },
    { CuaMethodDrag, L"drag", L"CUA", L"Mouse", L"Drag", TARGET | XY | P(Button) | P(ToX) | P(ToY) | P(Duration),
        XY | P(ToX) | P(ToY), L"Drag between two points in the same screenshot." },
    { CuaMethodDown, L"down", L"CUA", L"Mouse", L"Down", TARGET | XY | P(Button), XY,
        L"Hold a mouse button at a screenshot point; use drag for a complete gesture." },
    { CuaMethodUp, L"up", L"CUA", L"Mouse", L"Up", TARGET | XY | P(Button), XY, L"Release a mouse button." },
    { CuaMethodKeys, L"keys", L"CUA", L"Keys", L"", TARGET | P(Keys), P(Keys),
        L"Send a chord to current focus. An IME may consume Enter; prefer invoking the confirmation button." },
    { CuaMethodType, L"type", L"CUA", L"Text", L"", TARGET | P(Text) | P(TextMethod), P(Text),
        L"Enter literal text in the focused control, then check the returned observation." },
    { CuaMethodInvoke, L"invoke", L"CUA", L"Element", L"Invoke", ELEMENT | IMAGE, P(Handle),
        L"Invoke the observed element's UIA Invoke pattern." },
    { CuaMethodSetValue, L"set_value", L"CUA", L"Element", L"SetValue", ELEMENT | IMAGE | P(Text), P(Handle) | P(Text),
        L"Set the observed element's UIA Value directly. May bypass keyboard-driven edit behavior." },
    { CuaMethodToggle, L"toggle", L"CUA", L"Element", L"Toggle", ELEMENT | IMAGE, P(Handle), L"Toggle a UIA element." },
    { CuaMethodSelect, L"select", L"CUA", L"Element", L"Select", ELEMENT | IMAGE, P(Handle),
        L"Select a UIA SelectionItem, including offscreen items. Some controls scroll it into view." },
    { CuaMethodElementClick, L"element_click", L"CUA", L"Element", L"Click", ELEMENT | IMAGE, P(Handle),
        L"Click one live element by runtime_id, automation_id, or control_type and exact name. Never replay input." },
    { CuaMethodWaitFor, L"wait_for", L"CUA", L"WaitFor", L"", ELEMENT | P(State) | P(Text) | P(Title), P(State),
        L"Wait for a window (handle or exact title) or a unique element in a window. Returns the last sample." },
    { CuaMethodControlStatus, L"control_status", L"CUA", L"ControlStatus", L"", 0, 0,
        L"Read desktop control state: ready, active, stopped by Esc, or unavailable." },
    { CuaMethodControlBegin, L"control_begin", L"CUA", L"ControlBegin", L"", 0, 0,
        L"Begin a desktop control round. After the user stops with Esc, begin only on a new user request." },
    { CuaMethodControlEnd, L"control_end", L"CUA", L"ControlEnd", L"", 0, 0,
        L"Finish this desktop control round, release held input and dismiss its indicator. Never clears an Esc stop." },
    { CuaMethodAppList, L"app_list", L"App", L"List", L"", P(NameContains), 0,
        L"Discover installed Start menu applications by localized display name in this session." },
    { CuaMethodAppLaunch, L"app_launch", L"App", L"Launch", L"", P(Name) | P(Program) | P(Arguments), 0,
        L"Open an app by exact Start menu name or absolute executable path as an ordinary user in this session." },
    { CuaMethodFileRecycle, L"file_recycle", L"File", L"Recycle", L"", P(File), P(File),
        L"Move a file to the Recycle Bin." },
    { CuaMethodFileInspect, L"text_inspect", L"Text", L"Inspect", L"", P(File), P(File),
        L"Inspect a file's byte size, BOM and line endings." },
    { CuaMethodRunElevate, L"run_elevate", L"Run", L"Elevate", L"", P(Program) | P(Arguments), P(Program),
        L"Launch a program in the caller's session with Windows runas (UAC). Does not wait for its output." },
    { CuaMethodRunRestrict, L"run_restrict", L"Run", L"Restrict", L"", P(Program) | P(Level) | P(Arguments),
        P(Program) | P(Level), L"Launch a program with a restricted token in the caller's Windows session." },
    { CuaMethodSessionCreateSandbox, L"session.create_sandbox", L"CUA", L"Session", L"CreateSandbox", 0, 0,
        L"Create or reuse Windows Sandbox only when the task explicitly requires isolation. A fresh guest lacks "
        L"the user's installed apps, files and sign-ins. Returns when ready; then use session=Sandbox." }
};
_STATIC_ASSERT(ARRAYSIZE(Methods) == CuaMethodCount);
_STATIC_ASSERT(CuaParamCount <= 64);
#undef ELEMENT
#undef LOCATOR
#undef XY
#undef IMAGE
#undef TARGET
#undef OBSERVE
#undef P

_Ret_maybenull_
const CUA_METHOD_INFO*
CuaMethodInfo(
    _In_ CUA_METHOD Method)
{
    return Method > CuaMethodUnknown && Method < CuaMethodCount ? &Methods[Method] : NULL;
}

PCWSTR
CuaMethodName(
    _In_ CUA_METHOD Method)
{
    const CUA_METHOD_INFO* Info = CuaMethodInfo(Method);
    return Info != NULL ? Info->Name : L"";
}

CUA_METHOD
CuaFindMethod(
    _In_ PCWSTR Name)
{
    // Local-only tools have no Worker RPC method.
    for (ULONG Index = CuaMethodCapabilities; Index < CuaMethodFileRecycle; Index++)
    {
        if (wcscmp(Name, Methods[Index].Name) == 0)
        {
            return Methods[Index].Method;
        }
    }
    return CuaMethodUnknown;
}

CUA_METHOD
CuaFindCommand(
    _In_ PCWSTR Tool,
    _In_ PCWSTR Command,
    _In_ PCWSTR Operation)
{
    for (ULONG Index = 0; Index < ARRAYSIZE(Methods); Index++)
    {
        if (Methods[Index].Tool != NULL && _wcsicmp(Tool, Methods[Index].Tool) == 0 &&
            _wcsicmp(Command, Methods[Index].Command) == 0 && _wcsicmp(Operation, Methods[Index].Operation) == 0)
        {
            return Methods[Index].Method;
        }
    }
    return CuaMethodUnknown;
}

LOGICAL
CuaHas(
    _In_ const CUA_PARAMETERS* Parameters,
    _In_ CUA_PARAMETER Parameter)
{
    return (Parameters->Present & (1ull << Parameter)) != 0;
}

PCWSTR
CuaString(
    _In_ const CUA_PARAMETERS* Parameters,
    _In_ CUA_PARAMETER Parameter,
    _In_ PCWSTR Default)
{
    PCWSTR Text = CuaHas(Parameters, Parameter) != FALSE
                      ? _Inline_WindowsGetStringRawBuffer(Parameters->Values[Parameter].String, NULL)
                      : Default;
    return Text;
}

LONG
CuaNumber(
    _In_ const CUA_PARAMETERS* Parameters,
    _In_ CUA_PARAMETER Parameter,
    _In_ LONG Default)
{
    return CuaHas(Parameters, Parameter) != FALSE ? Parameters->Values[Parameter].Number : Default;
}

LOGICAL
CuaBoolean(
    _In_ const CUA_PARAMETERS* Parameters,
    _In_ CUA_PARAMETER Parameter,
    _In_ LOGICAL Default)
{
    return CuaHas(Parameters, Parameter) != FALSE ? Parameters->Values[Parameter].Boolean : Default;
}

HRESULT
CuaSetString(
    _Inout_ CUA_PARAMETERS* Parameters,
    _In_ CUA_PARAMETER Parameter,
    _In_ PCWSTR Value)
{
    HSTRING Text = NULL;
    HRESULT Hr = _Inline_WindowsCreateString(Value, (UINT32)wcslen(Value), &Text);
    if (SUCCEEDED(Hr))
    {
        if (CuaHas(Parameters, Parameter) != FALSE)
        {
            _Inline_WindowsDeleteString(Parameters->Values[Parameter].String);
        }
        Parameters->Values[Parameter].String = Text;
        Parameters->Present |= 1ull << Parameter;
    }
    return Hr;
}

VOID
CuaFreeParameters(
    _Inout_ CUA_PARAMETERS* Parameters)
{
    for (ULONG Index = 0; Index < CuaParamCount; ++Index)
    {
        if (CuaHas(Parameters, (CUA_PARAMETER)Index) != FALSE && CuaParameterInfo[Index].Type == CuaStringParameter)
        {
            _Inline_WindowsDeleteString(Parameters->Values[Index].String);
        }
    }
    for (ULONG Index = 0; Index < Parameters->KeyCount; ++Index)
    {
        _Inline_WindowsDeleteString(Parameters->Keys[Index]);
    }
    RtlZeroMemory(Parameters, sizeof(*Parameters));
}

VOID
CuaFreeRequest(
    _Inout_ CUA_REQUEST* Request)
{
    CuaFreeParameters(&Request->Parameters);
    RtlZeroMemory(Request, sizeof(*Request));
}

static
HRESULT
RequestError(
    _Out_ CUA_ERROR* Error,
    _In_ PCWSTR Message)
{
    RtlZeroMemory(Error, sizeof(*Error));
    Error->Status = E_INVALIDARG;
    Str_CopyW(Error->Message, Message);
    return Error->Status;
}

static
HRESULT
ReadString(
    _In_ IJsonValue* Value,
    _Out_ HSTRING* String)
{
    BOOL Embedded = FALSE;
    HRESULT Hr;

    *String = NULL;
    Hr = Value->lpVtbl->GetString(Value, String);
    if (SUCCEEDED(Hr))
    {
        Hr = _Inline_WindowsStringHasEmbeddedNull(*String, &Embedded);
    }
    if (SUCCEEDED(Hr) && Embedded != FALSE)
    {
        Hr = E_INVALIDARG;
    }
    if (FAILED(Hr))
    {
        _Inline_WindowsDeleteString(*String);
        *String = NULL;
    }
    return Hr;
}

static
HRESULT
CuaReadParameter(
    _In_ IJsonValue* Value,
    _In_ CUA_PARAMETER Parameter,
    _Inout_ CUA_PARAMETERS* Parameters)
{
    IJsonArray* Array = NULL;
    IJsonVector* Vector = NULL;
    IJsonValue* Key = NULL;
    DOUBLE Number;
    boolean Boolean;
    UINT32 Count;
    HRESULT Hr = S_OK;
    Parameters->Present |= 1ull << Parameter;
    switch (CuaParameterInfo[Parameter].Type)
    {
    case CuaStringParameter:
        return ReadString(Value, &Parameters->Values[Parameter].String);
    case CuaNumberParameter:
        Hr = Value->lpVtbl->GetNumber(Value, &Number);
        if (FAILED(Hr))
        {
            goto Exit;
        }
        if (isfinite(Number) == FALSE || floor(Number) != Number || Number < MINLONG32 || Number > MAXLONG32)
        {
            return E_INVALIDARG;
        }
        Parameters->Values[Parameter].Number = (LONG)Number;
        return S_OK;
    case CuaBooleanParameter:
        Hr = Value->lpVtbl->GetBoolean(Value, &Boolean);
        if (FAILED(Hr))
        {
            goto Exit;
        }
        Parameters->Values[Parameter].Boolean = Boolean != FALSE;
        return S_OK;
    case CuaKeysParameter:
        Hr = Value->lpVtbl->GetArray(Value, &Array);
        if (FAILED(Hr))
        {
            goto Exit;
        }
        Hr = Array->lpVtbl->QueryInterface(Array, &IID_IJsonVector, (PVOID*)&Vector);
        if (FAILED(Hr))
        {
            goto Exit;
        }
        Hr = Vector->lpVtbl->get_Size(Vector, &Count);
        if (FAILED(Hr))
        {
            goto Exit;
        }
        if (Count > CUA_MAX_KEYS)
        {
            Hr = E_INVALIDARG;
            goto Exit;
        }
        Parameters->KeyCount = Count;
        for (UINT32 Index = 0; Index < Count; ++Index)
        {
            Hr = Vector->lpVtbl->GetAt(Vector, Index, &Key);
            if (FAILED(Hr))
            {
                goto Exit;
            }
            Hr = ReadString(Key, &Parameters->Keys[Index]);
            if (FAILED(Hr))
            {
                goto Exit;
            }
            Key->lpVtbl->Release(Key);
            Key = NULL;
        }
        break;
    }
Exit:
    if (Key != NULL)
    {
        Key->lpVtbl->Release(Key);
    }
    if (Vector != NULL)
    {
        Vector->lpVtbl->Release(Vector);
    }
    if (Array != NULL)
    {
        Array->lpVtbl->Release(Array);
    }
    return Hr;
}

HRESULT
CuaParseArguments(
    _In_ IJsonValue* Value,
    _Inout_ CUA_REQUEST* Request,
    _Inout_ CUA_ERROR* Error,
    _Out_opt_ CUA_ROUTE* Route)
{
    IJsonObject* Object = NULL;
    IJsonPairIterable* Iterable = NULL;
    IJsonPairIterator* Iterator = NULL;
    IJsonPair* Pair = NULL;
    IJsonValue* Item = NULL;
    HSTRING Key = NULL;
    boolean More;
    HRESULT Hr;
    if (Route != NULL)
    {
        *Route = (CUA_ROUTE){ MAXDWORD, FALSE };
    }
    Hr = Value->lpVtbl->GetObject(Value, &Object);
    if (FAILED(Hr))
    {
        goto Exit;
    }
    Hr = Object->lpVtbl->QueryInterface(Object, &IID_IJsonPairIterable, (PVOID*)&Iterable);
    if (FAILED(Hr))
    {
        goto Exit;
    }
    Hr = Iterable->lpVtbl->First(Iterable, &Iterator);
    if (FAILED(Hr))
    {
        goto Exit;
    }
    Hr = Iterator->lpVtbl->get_HasCurrent(Iterator, &More);
    if (FAILED(Hr))
    {
        goto Exit;
    }
    while (More != FALSE)
    {
        ULONG Index;
        Hr = Iterator->lpVtbl->get_Current(Iterator, &Pair);
        if (FAILED(Hr))
        {
            goto Exit;
        }
        Hr = Pair->lpVtbl->get_Key(Pair, &Key);
        if (FAILED(Hr))
        {
            goto Exit;
        }
        ULONG Length;
        PCWSTR Name = _Inline_WindowsGetStringRawBuffer(Key, &Length);
        for (Index = 0; Index < CuaParamCount; ++Index)
        {
            if (wcslen(CuaParameterInfo[Index].Name) == Length && wcscmp(Name, CuaParameterInfo[Index].Name) == 0)
            {
                break;
            }
        }
        if (Index == CuaParamCount || (Route != NULL && CuaParameterInfo[Index].Private &&
            Index != CuaParamScreenshot && Index != CuaParamSession))
        {
            Hr = RequestError(Error, L"Unknown command parameter. Use the tool's input schema or Help.");
            goto Exit;
        }
        Hr = Pair->lpVtbl->get_Value(Pair, &Item);
        if (FAILED(Hr))
        {
            goto Exit;
        }
        if (Index == CuaParamSession && Route != NULL)
        {
            DOUBLE Number;
            HSTRING Text = NULL;
            if (CuaAcceptsSession(Request->Method) == FALSE)
            {
                Hr = RequestError(Error, L"This tool does not accept Session.");
                goto Exit;
            }
            if (SUCCEEDED(Item->lpVtbl->GetNumber(Item, &Number)) && isfinite(Number) &&
                floor(Number) == Number && Number >= 0 && Number < MAXDWORD)
            {
                Route->SessionId = (DWORD)Number;
            } else if (SUCCEEDED(ReadString(Item, &Text)))
            {
                Route->Sandbox = wcscmp(_Inline_WindowsGetStringRawBuffer(Text, NULL), L"Sandbox") == 0;
                _Inline_WindowsDeleteString(Text);
            }
            if (Route->SessionId == MAXDWORD && Route->Sandbox == FALSE)
            {
                Hr = RequestError(Error, L"Session must be a numeric Windows logon session ID or \"Sandbox\".");
                goto Exit;
            }
        } else
        {
            Hr = CuaReadParameter(Item, (CUA_PARAMETER)Index, &Request->Parameters);
        }
        if (FAILED(Hr))
        {
            Error->Status = E_INVALIDARG;
            Str_PrintfW(Error->Message, L"Parameter %ls has an invalid JSON type or value.", Name);
            goto Exit;
        }
        _Inline_WindowsDeleteString(Key);
        Key = NULL;
        Item->lpVtbl->Release(Item);
        Item = NULL;
        Pair->lpVtbl->Release(Pair);
        Pair = NULL;
        Hr = Iterator->lpVtbl->MoveNext(Iterator, &More);
        if (FAILED(Hr))
        {
            goto Exit;
        }
    }
Exit:
    _Inline_WindowsDeleteString(Key);
    if (Item != NULL)
    {
        Item->lpVtbl->Release(Item);
    }
    if (Pair != NULL)
    {
        Pair->lpVtbl->Release(Pair);
    }
    if (Iterator != NULL)
    {
        Iterator->lpVtbl->Release(Iterator);
    }
    if (Iterable != NULL)
    {
        Iterable->lpVtbl->Release(Iterable);
    }
    if (Object != NULL)
    {
        Object->lpVtbl->Release(Object);
    }
    return Hr;
}

HRESULT
CuaParseRequest(
    _In_ IJsonValue* Wire,
    _Out_ CUA_REQUEST* Request,
    _Out_ CUA_ERROR* Error)
{
    IJsonObject* Object = NULL;
    IJsonPairIterable* Iterable = NULL;
    IJsonPairIterator* Iterator = NULL;
    IJsonPair* Pair = NULL;
    IJsonValue* Value = NULL;
    HSTRING Key = NULL;
    HSTRING String = NULL;
    boolean More;
    LOGICAL HasParameters = FALSE;
    HRESULT Hr;
    RtlZeroMemory(Request, sizeof(*Request));
    RtlZeroMemory(Error, sizeof(*Error));
    Hr = Wire->lpVtbl->GetObject(Wire, &Object);
    if (FAILED(Hr))
    {
        goto Exit;
    }
    Hr = Object->lpVtbl->QueryInterface(Object, &IID_IJsonPairIterable, (PVOID*)&Iterable);
    if (FAILED(Hr))
    {
        goto Exit;
    }
    Hr = Iterable->lpVtbl->First(Iterable, &Iterator);
    if (FAILED(Hr))
    {
        goto Exit;
    }
    Hr = Iterator->lpVtbl->get_HasCurrent(Iterator, &More);
    if (FAILED(Hr))
    {
        goto Exit;
    }
    while (More != FALSE)
    {
        Hr = Iterator->lpVtbl->get_Current(Iterator, &Pair);
        if (FAILED(Hr))
        {
            goto Exit;
        }
        Hr = Pair->lpVtbl->get_Key(Pair, &Key);
        if (FAILED(Hr))
        {
            goto Exit;
        }
        Hr = Pair->lpVtbl->get_Value(Pair, &Value);
        if (FAILED(Hr))
        {
            goto Exit;
        }
        PCWSTR Name = _Inline_WindowsGetStringRawBuffer(Key, NULL);
        if (wcscmp(Name, L"params") == 0)
        {
            Hr = CuaParseArguments(Value, Request, Error, NULL);
            HasParameters = SUCCEEDED(Hr);
            if (FAILED(Hr))
            {
                goto Exit;
            }
        } else if (wcscmp(Name, L"method") == 0)
        {
            Hr = ReadString(Value, &String);
            if (FAILED(Hr))
            {
                goto Exit;
            }
            Request->Method = CuaFindMethod(_Inline_WindowsGetStringRawBuffer(String, NULL));
        } else
        {
            Hr = RequestError(Error, L"Unknown request field.");
            goto Exit;
        }
        _Inline_WindowsDeleteString(String);
        String = NULL;
        _Inline_WindowsDeleteString(Key);
        Key = NULL;
        Value->lpVtbl->Release(Value);
        Value = NULL;
        Pair->lpVtbl->Release(Pair);
        Pair = NULL;
        Hr = Iterator->lpVtbl->MoveNext(Iterator, &More);
        if (FAILED(Hr))
        {
            goto Exit;
        }
    }
    if (Request->Method == CuaMethodUnknown || HasParameters == FALSE)
    {
        Hr = RequestError(Error, L"Specify a known method and a params object.");
    }
Exit:
    _Inline_WindowsDeleteString(String);
    _Inline_WindowsDeleteString(Key);
    if (Value != NULL)
    {
        Value->lpVtbl->Release(Value);
    }
    if (Pair != NULL)
    {
        Pair->lpVtbl->Release(Pair);
    }
    if (Iterator != NULL)
    {
        Iterator->lpVtbl->Release(Iterator);
    }
    if (Iterable != NULL)
    {
        Iterable->lpVtbl->Release(Iterable);
    }
    if (Object != NULL)
    {
        Object->lpVtbl->Release(Object);
    }
    if (FAILED(Hr) && SUCCEEDED(Error->Status))
    {
        RequestError(Error, L"The request has an invalid type or value.");
    }
    return Hr;
}

HRESULT
CuaValidateParameters(
    _In_ const CUA_REQUEST* Request,
    _Out_ CUA_ERROR* Error)
{
    const CUA_METHOD_INFO* Info = CuaMethodInfo(Request->Method);

    RtlZeroMemory(Error, sizeof(*Error));
    if (Info == NULL)
    {
        return RequestError(Error, L"Unknown command. See Tools/CUA/README.md.");
    }
    ULONGLONG Extra = Request->Parameters.Present & ~Info->Parameters;
    ULONGLONG Missing = Info->Required & ~Request->Parameters.Present;
    for (ULONG Index = 0; (Extra | Missing) != 0 && Index < CuaParamCount; ++Index)
    {
        if (((Extra | Missing) & (1ull << Index)) != 0)
        {
            Error->Status = E_INVALIDARG;
            Str_PrintfW(Error->Message, L"Parameter %ls %ls.", CuaParameterInfo[Index].Name,
                (Extra & (1ull << Index)) != 0 ? L"is not accepted by this command" : L"is required");
            return Error->Status;
        }
    }
    if (CuaBoolean(&Request->Parameters, CuaParamScreenshot, FALSE) != FALSE &&
        CuaHas(&Request->Parameters, CuaParamOutFile))
    {
        return RequestError(Error, L"Choose screenshot for an inline image or outfile to save a PNG.");
    }
    const CUA_PARAMETERS* Args = &Request->Parameters;
    LOGICAL Element = Request->Method >= CuaMethodInvoke && Request->Method <= CuaMethodElementClick;
    LOGICAL Wait = Request->Method == CuaMethodWaitFor;
    LOGICAL Id = CuaHas(Args, CuaParamRuntimeId), Automation = CuaHas(Args, CuaParamAutomationId);
    LOGICAL Type = CuaHas(Args, CuaParamControlType), Name = CuaHas(Args, CuaParamName);
    if (Element || Wait)
    {
        if (CuaNumber(Args, CuaParamWaitMs, 1) < 1 || CuaNumber(Args, CuaParamWaitMs, 1) > 15000)
        {
            return RequestError(Error, L"WaitMs must be in 1..15000.");
        }
        if (Wait && wcslen(CuaString(Args, CuaParamText, L"")) > 16384)
        {
            return RequestError(Error, L"WaitFor Text is limited to 16384 UTF-16 units.");
        }
        if (Element || Id || Automation || Type || Name || CuaHas(Args, CuaParamRoot))
        {
            if (CuaHas(Args, CuaParamHandle) == FALSE || Id + Automation + Type != 1 || Type != Name ||
                (Id && CuaHas(Args, CuaParamRoot)) || CuaHas(Args, CuaParamTitle) ||
                (Automation && *CuaString(Args, CuaParamAutomationId, L"") == 0) ||
                (Type && CuaNumber(Args, CuaParamControlType, 0) <= 0))
            {
                return RequestError(Error, L"Use a window Handle and exactly one locator: RuntimeId, AutomationId, "
                                            L"or ControlType + exact Name. Root scopes a semantic locator.");
            }
        } else if (CuaHas(Args, CuaParamHandle) == CuaHas(Args, CuaParamTitle) ||
                   (CuaHas(Args, CuaParamTitle) && *CuaString(Args, CuaParamTitle, L"") == 0))
        {
            return RequestError(Error, L"Window waits need exactly one nonzero Handle or nonempty exact Title.");
        }
        if (Wait)
        {
            PCWSTR State = CuaString(Args, CuaParamState, L"");
            LOGICAL Text = Str_EqualIW(State, L"text");
            if ((Text && !(Id || Automation || Type)) || Text != CuaHas(Args, CuaParamText) ||
                !(Text || Str_EqualIW(State, L"present") || Str_EqualIW(State, L"absent") ||
                  Str_EqualIW(State, L"visible") || Str_EqualIW(State, L"enabled")))
            {
                return RequestError(Error, L"State must be present, absent, visible, enabled, or text "
                                            L"(requires an element locator and exact Text).");
            }
        }
    } else if (Request->Method == CuaMethodAppLaunch)
    {
        PCWSTR Program = CuaString(Args, CuaParamProgram, L"");
        PCWSTR DrivePath = wcsncmp(Program, L"\\\\?\\", 4) == 0 ? Program + 4 : Program;
        PCWSTR Extension = wcsrchr(DrivePath, L'.');
        if (Name == CuaHas(Args, CuaParamProgram) ||
            (Name && (*CuaString(Args, CuaParamName, L"") == 0 || CuaHas(Args, CuaParamArguments))) ||
            (!Name && (RtlDetermineDosPathNameType_U(DrivePath) != RtlPathTypeDriveAbsolute ||
                       Extension == NULL || Str_EqualIW(Extension, L".exe") == FALSE)))
        {
            return RequestError(Error, L"Specify an exact app Name or an absolute drive path to an .exe Program; "
                                        L"arguments require Program.");
        }
    }
    return S_OK;
}

HRESULT
CuaNewId(
    _Out_writes_(CUA_GUID_CCH) PWSTR Id)
{
    GUID Guid;
    WCHAR Text[39];
    HRESULT Hr;

    Id[0] = UNICODE_NULL;
    Hr = CoCreateGuid(&Guid);
    if (FAILED(Hr))
    {
        return Hr;
    }
    if (Str_FromGUIDUpperW(Text, ARRAYSIZE(Text), &Guid) == 0)
    {
        return E_FAIL;
    }
    RtlCopyMemory(Id, Text + 1, 36 * sizeof(WCHAR));
    Id[36] = UNICODE_NULL;
    return S_OK;
}

HRESULT
CuaBuildRequest(
    _In_ const CUA_REQUEST* Request,
    _Outptr_ IJsonValue** Wire)
{
    IJsonObject* Root = NULL;
    IJsonObject* Parameters = NULL;
    IJsonVector* Keys = NULL;
    IJsonValue* Value = NULL;
    IJsonValue* Item = NULL;
    IJsonValueStatics* Factory = NULL;
    const CUA_PARAMETERS* Args = &Request->Parameters;
    HRESULT Hr;
    *Wire = NULL;
    Hr = Data_JsonGetValueFactory(&Factory);
    if (FAILED(Hr))
    {
        goto Exit;
    }
    Hr = Data_JsonCreateObject(&Root);
    if (FAILED(Hr))
    {
        goto Exit;
    }
    Hr = Data_JsonCreateObject(&Parameters);
    if (FAILED(Hr))
    {
        goto Exit;
    }
    PCWSTR Method = CuaMethodName(Request->Method);
    Hr = Data_JsonObjectSetString(Factory, Root, L"method", Method, (ULONG)wcslen(Method));
    if (FAILED(Hr))
    {
        goto Exit;
    }
    for (ULONG Index = 0; Index < CuaParamCount; ++Index)
    {
        if (CuaHas(Args, (CUA_PARAMETER)Index) == FALSE)
        {
            continue;
        }
        PCWSTR Name = CuaParameterInfo[Index].Name;
        switch (CuaParameterInfo[Index].Type)
        {
        case CuaStringParameter:
        {
            ULONG Length;
            PCWSTR Text = _Inline_WindowsGetStringRawBuffer(Args->Values[Index].String, &Length);
            Hr = Data_JsonObjectSetString(Factory, Parameters, Name, Text, Length);
            if (FAILED(Hr))
            {
                goto Exit;
            }
            break;
        }
        case CuaNumberParameter:
            Hr = Data_JsonObjectSetNumber(Factory, Parameters, Name, Args->Values[Index].Number);
            if (FAILED(Hr))
            {
                goto Exit;
            }
            break;
        case CuaBooleanParameter:
            Hr = Data_JsonObjectSetBoolean(Factory, Parameters, Name, Args->Values[Index].Boolean);
            if (FAILED(Hr))
            {
                goto Exit;
            }
            break;
        case CuaKeysParameter:
            Hr = Data_JsonCreateArray(&Keys);
            if (FAILED(Hr))
            {
                goto Exit;
            }
            for (ULONG Key = 0; Key < Args->KeyCount; ++Key)
            {
                Hr = Factory->lpVtbl->CreateStringValue(Factory, Args->Keys[Key], &Item);
                if (FAILED(Hr))
                {
                    goto Exit;
                }
                Hr = Keys->lpVtbl->Append(Keys, Item);
                if (FAILED(Hr))
                {
                    goto Exit;
                }
                Item->lpVtbl->Release(Item);
                Item = NULL;
            }
            Hr = Keys->lpVtbl->QueryInterface(Keys, &IID_IJsonValue, (PVOID*)&Value);
            if (FAILED(Hr))
            {
                goto Exit;
            }
            Hr = Data_JsonObjectSetValue(Parameters, Name, Value);
            if (FAILED(Hr))
            {
                goto Exit;
            }
            Value->lpVtbl->Release(Value);
            Value = NULL;
            break;
        }
    }
    Hr = Parameters->lpVtbl->QueryInterface(Parameters, &IID_IJsonValue, (PVOID*)&Value);
    if (FAILED(Hr))
    {
        goto Exit;
    }
    Hr = Data_JsonObjectSetValue(Root, L"params", Value);
    if (FAILED(Hr))
    {
        goto Exit;
    }
    Hr = Root->lpVtbl->QueryInterface(Root, &IID_IJsonValue, (PVOID*)Wire);
Exit:
    if (Item != NULL)
    {
        Item->lpVtbl->Release(Item);
    }
    if (Value != NULL)
    {
        Value->lpVtbl->Release(Value);
    }
    if (Keys != NULL)
    {
        Keys->lpVtbl->Release(Keys);
    }
    if (Parameters != NULL)
    {
        Parameters->lpVtbl->Release(Parameters);
    }
    if (Root != NULL)
    {
        Root->lpVtbl->Release(Root);
    }
    if (Factory != NULL)
    {
        Factory->lpVtbl->Release(Factory);
    }
    return Hr;
}

HRESULT
CuaBuildReply(
    _In_opt_ IJsonValue* Result,
    _In_opt_ const CUA_ERROR* Error,
    _Outptr_ IJsonValue** Reply)
{
    IJsonObject* Object;
    CHAR Message[sizeof(((CUA_ERROR*)0)->Message) / sizeof(WCHAR) * 3 + 1];
    HRESULT Hr;

    *Reply = NULL;
    if (Error != NULL)
    {
        Str_W2U(Message, Error->Message);
        Object = BuildErrorOutput(Error->Status, "%s", Message);
    } else
    {
        if (Result != NULL)
        {
            Result->lpVtbl->AddRef(Result);
        }
        Object = BuildSuccessOutput((IUnknown*)Result);
    }
    if (Object == NULL)
    {
        return E_OUTOFMEMORY;
    }
    if (Error != NULL && Result != NULL)
    {
        Hr = Data_JsonObjectSetValue(Object, L"result", Result);
        if (FAILED(Hr))
        {
            goto Exit;
        }
    }
    Hr = Object->lpVtbl->QueryInterface(Object, &IID_IJsonValue, (PVOID*)Reply);
Exit:
    Object->lpVtbl->Release(Object);
    return Hr;
}
