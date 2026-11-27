#pragma once

#include "Command.h"
#include "../../Utils/Capture.h"
#include "ChildSession.h"
#include "Uia.h"

typedef struct _CUA_WINDOW
{
    HWND Handle;
    DWORD Process, Thread;
} CUA_WINDOW;

typedef struct _CUA_OBSERVATION
{
    CUA_WINDOW Window, UiaWindow;
    HWND Foreground;
    LOGICAL UiaImageAligned;
    CAPTURED_FRAME Frame;
    UIA_ELEMENT* Elements;
    ULONG ElementCount;
} CUA_OBSERVATION;

typedef struct _CUA_INSPECT_OPTIONS
{
    HWND Handle;
    PCWSTR OutFile;
    LOGICAL Uia;
    CAPTURE_BACKEND Backend;
    UIA_OPTIONS UiaOptions;
} CUA_INSPECT_OPTIONS;
typedef struct _CUA_SERVER
{
    HANDLE Gate;
    DWORD SessionId;
    volatile LONG HeldButtons;
    LONG HeldGeneration;
    WCHAR Instance[CUA_GUID_CCH];
    CUA_SESSION_MANAGER* Sessions;
    UIA_CONTEXT* Uia;
} CUA_SERVER;

typedef struct _CUA_COMMAND
{
    CUA_SERVER* Server;
    CUA_REQUEST* Request;
    IJsonValueStatics* Factory;
    IJsonValueStatics2* NullFactory;
    IJsonValue *Result, *ClipboardError;
    CUA_ERROR Error;
    LONG InputGeneration;
} CUA_COMMAND;

EXTERN_C_START

VOID
CuaControlStart(
    _In_ CUA_SERVER* Server);
VOID
CuaControlStop(VOID);
VOID
CuaOverlayHide(VOID);
VOID
CuaOverlayClose(VOID);
HRESULT
CuaOverlayShow(VOID);
HRESULT
CuaOverlayUpdate(
    _In_ DWORD SincePulse);
LOGICAL
CuaOverlayWindow(
    _In_ HWND Window);
VOID
CuaControlUsed(VOID);
HRESULT
CuaControlRound(
    _Inout_ CUA_COMMAND* Command);
VOID
CuaReleaseButtons(
    _Inout_ CUA_SERVER* Server);
LONG
CuaInputGeneration(VOID);
HRESULT
CuaControlCheck(
    _In_ LONG Expected);
HRESULT
CuaControlPulse(
    _In_ LONG Expected);
HRESULT
CuaCheckInput(
    _Inout_ CUA_COMMAND* Command);
HRESULT
CuaControlStatus(
    _Inout_ CUA_COMMAND* Command);
HRESULT
CuaWindowList(
    _Outptr_result_buffer_(*Count) HWND** Windows,
    _Out_ PULONG Count);
UINT
CuaSendTagged(
    _Inout_updates_(Count) INPUT* Inputs,
    _In_ UINT Count);
HRESULT
CuaWaitFor(
    _Inout_ CUA_COMMAND* Command);
HRESULT
CuaApp(
    _Inout_ CUA_COMMAND* Command);
int
CuaOpenApp(
    _In_ PCWSTR Name);
HRESULT
CuaLocator(
    _Inout_ CUA_COMMAND* Command,
    _Out_ UIA_LOCATOR* Locator);
HRESULT
CuaElementAction(
    _Inout_ CUA_COMMAND* Command,
    _In_ const CUA_WINDOW* Window,
    _In_ const UIA_LOCATOR* Locator,
    _In_ UIA_ACTION Operation,
    _In_opt_ PCWSTR Value,
    _Out_opt_ POINT* Point);

HRESULT
CuaServerCreate(
    _Outptr_ CUA_SERVER** Server);
VOID
CuaServerDestroy(
    _In_opt_ CUA_SERVER* Server);
HRESULT
CuaExecute(
    _Inout_ CUA_SERVER* Server,
    _In_ CUA_REQUEST* Request,
    _Outptr_ IJsonValue** Reply);
_Post_satisfies_(return < 0)
HRESULT
CuaFail(
    _Inout_ CUA_COMMAND* Command,
    _In_ HRESULT Status,
    _In_ PCWSTR Message);
HRESULT
CuaInteger(
    _Inout_ CUA_COMMAND* Command,
    _In_ CUA_PARAMETER Parameter,
    _In_ LONG Default,
    _In_ LONG Minimum,
    _In_ LONG Maximum,
    _Out_ PLONG Value);
HRESULT
CuaInputDesktop(
    _Inout_ CUA_COMMAND* Command);
HRESULT
CuaOutputPath(
    _Inout_ CUA_COMMAND* Command,
    _Outptr_ PCWSTR* Path);
LOGICAL
CuaSameWindow(
    _In_ const CUA_WINDOW* Window);
HRESULT
CuaClientBounds(
    _In_ HWND Window,
    _Out_ RECT* Bounds);
HRESULT
CuaQueryWindow(
    _In_ HWND Handle,
    _Out_ CUA_WINDOW* Window);
HRESULT
CuaTargetWindow(
    _Inout_ CUA_COMMAND* Command,
    _Out_ CUA_WINDOW* Window);
HRESULT
CuaSetWindowHandle(
    _In_ IJsonValueStatics* Factory,
    _In_ IJsonObject* Object,
    _In_ PCWSTR Name,
    _In_opt_ HWND Handle);
HRESULT
CuaPrepareWindow(
    _Inout_ CUA_COMMAND* Command,
    _In_ const CUA_WINDOW* Window,
    _In_ LOGICAL RequireForeground);
LOGICAL
CuaHitTarget(
    _In_ HWND Window,
    _In_ POINT Point);
LOGICAL
CuaElementPoint(
    _In_ const RECT* Bounds,
    _In_opt_ const POINT* Clickable,
    _In_ const CAPTURED_FRAME* Frame,
    _Out_ POINT* Point);
HRESULT
CuaSetRectangle(
    _In_ IJsonValueStatics* Factory,
    _In_ IJsonObject* Object,
    _In_ PCWSTR Name,
    _In_ const RECT* Bounds);
HRESULT
CuaBuildWindowInfo(
    _Inout_ CUA_COMMAND* Command,
    _In_ const CUA_WINDOW* Window,
    _In_opt_ const CAPTURED_FRAME* Frame,
    _Outptr_ IJsonValue** Value);
HRESULT
CuaInspect(
    _Inout_ CUA_COMMAND* Command);
HRESULT
CuaObserve(
    _Inout_ CUA_COMMAND* Command,
    _In_ const CUA_INSPECT_OPTIONS* Options);
HRESULT
CuaLocate(
    _Inout_ CUA_COMMAND* Command);
HRESULT
CuaOperate(
    _Inout_ CUA_COMMAND* Command);
HRESULT
CuaSessionOperation(
    _Inout_ CUA_COMMAND* Command);
HRESULT
CuaParseRuntimeId(
    _Inout_ CUA_COMMAND* Command,
    _In_ CUA_PARAMETER Parameter,
    _Out_writes_to_(WUA_UIA_MAX_RUNTIME_ID, *Count) LONG* RuntimeId,
    _Out_ PULONG Count);
HRESULT
CuaAction(
    _Inout_ CUA_COMMAND* Command);
HRESULT
CuaAfterAction(
    _Inout_ CUA_COMMAND* Command,
    _In_opt_ HWND Handle);
HRESULT
CuaMouseMove(
    _Inout_ CUA_COMMAND* Command,
    _In_ POINT Point,
    _Out_ INPUT* Input);
HRESULT
CuaSend(
    _Inout_ CUA_COMMAND* Command,
    _Inout_updates_(Count) INPUT* Inputs,
    _In_ UINT Count);
HRESULT
CuaKeyCode(
    _Inout_ CUA_COMMAND* Command,
    _In_ PCWSTR Name,
    _Out_ PWORD Key);
HRESULT
CuaPressKeys(
    _Inout_ CUA_COMMAND* Command,
    _In_reads_(Count) const WORD* Keys,
    _In_ ULONG Count);
HRESULT
CuaValidateText(
    _Inout_ CUA_COMMAND* Command,
    _In_ PCWSTR Text,
    _In_ PCWSTR Method);
HRESULT
CuaParseKeys(
    _Inout_ CUA_COMMAND* Command,
    _Out_writes_(CUA_MAX_KEYS) WORD* Keys);
HRESULT
CuaTypeText(
    _Inout_ CUA_COMMAND* Command,
    _In_ PCWSTR Text,
    _In_ PCWSTR Method,
    _In_ HWND Expected,
    _In_ HWND ExpectedFocus);

EXTERN_C_END
