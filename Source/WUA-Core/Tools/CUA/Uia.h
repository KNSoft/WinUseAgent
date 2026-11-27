#pragma once

#define WUA_UIA_MAX_RUNTIME_ID 128
#define WUA_UIA_DEFAULT_TIMEOUT_MS 3000
#define WUA_UIA_DEFAULT_NODES 256
#define WUA_UIA_DEFAULT_DEPTH 32
#define WUA_UIA_MAX_NODES 1024
#define WUA_UIA_MAX_DEPTH 64
#define WUA_UIA_MAX_TIMEOUT_MS 30000
#define WUA_UIA_CONNECTION_TIMEOUT_MS 1000
#define WUA_UIA_TRANSACTION_TIMEOUT_MS 2000

typedef enum _UIA_PATTERN
{
    UiaPatternInvoke = 1,
    UiaPatternValue = 2,
    UiaPatternToggle = 4,
    UiaPatternSelectionItem = 8
} UIA_PATTERN;

typedef struct _UIA_OPTIONS
{
    ULONG MaxNodes;
    ULONG MaxDepth;
    DWORD TimeoutMs;
    ULONG RuntimeIdCount;
    LONG RuntimeId[WUA_UIA_MAX_RUNTIME_ID]; // Optional subtree root for Inspect; target for Element.
} UIA_OPTIONS;

typedef struct _UIA_ELEMENT
{
    LONG RuntimeId[WUA_UIA_MAX_RUNTIME_ID];
    ULONG RuntimeIdCount;
    WCHAR Name[1025];
    WCHAR Role[257];
    WCHAR AutomationId[1025];
    WCHAR Text[2049];
    RECT Bounds;
    POINT ClickablePoint;
    LONG ParentIndex;
    ULONG Patterns;
    LONG ControlType;
    LOGICAL Enabled;
    LOGICAL Offscreen;
    LOGICAL Password;
    LOGICAL Focused;
    LOGICAL Focusable, WebDocument, TextIsValue;
    LOGICAL BoundsValid;
    LOGICAL ClickablePointValid;
} UIA_ELEMENT;

typedef struct _UIA_OBSERVATION
{
    UIA_ELEMENT* Elements;
    ULONG Count;
    HRESULT Status;
    PCWSTR TruncationReason;
    ULONG ReachedDepth;
} UIA_OBSERVATION;

typedef enum _UIA_ACTION
{
    UiaActionInvoke = 1,
    UiaActionSetValue,
    UiaActionToggle,
    UiaActionSelect,
    UiaActionClickPoint,
    UiaActionProbe
} UIA_ACTION;

// Own all request data: a provider may outlive the caller's deadline.
typedef struct _UIA_LOCATOR
{
    LONG Id[WUA_UIA_MAX_RUNTIME_ID], Root[WUA_UIA_MAX_RUNTIME_ID];
    ULONG IdCount, RootCount;
    LONG ControlType; // Zero selects AutomationId; otherwise Match is the exact name.
    LONG InputGeneration;
    WCHAR Match[1025];
} UIA_LOCATOR;

typedef struct _UIA_SAMPLE
{
    LONG Matches; // -1 means the provider did not complete the query.
    LOGICAL Enabled, Visible, TextMatches, TextKnown;
    WCHAR Candidates[2][WUA_UIA_MAX_RUNTIME_ID * 12];
} UIA_SAMPLE;

typedef struct _UIA_CONTEXT UIA_CONTEXT;

EXTERN_C_START

ULONG
UiaFormatId(
    _In_reads_(Count) const LONG* Id,
    _In_ ULONG Count,
    _Out_writes_(Capacity) PWSTR Text,
    _In_ ULONG Capacity);

HRESULT
UiaCreate(
    _Outptr_ UIA_CONTEXT** Context);

// Call after all callers have returned. Does not wait for an unresponsive provider.
VOID
UiaDestroy(
    _In_ UIA_CONTEXT* Context);

// Free Observation->Elements with Mem_Free, including when partial data accompanies a failure.
HRESULT
UiaObserve(
    _Inout_ UIA_CONTEXT* Context,
    _In_ HWND Window,
    _In_ const UIA_OPTIONS* Options,
    _Out_ UIA_OBSERVATION* Observation);

HRESULT
UiaAct(
    _Inout_ UIA_CONTEXT* Context,
    _In_ HWND Window,
    _In_ const UIA_LOCATOR* Locator,
    _In_ UIA_ACTION Action,
    _In_opt_ PCWSTR Value,
    _In_ DWORD TimeoutMs,
    _Out_opt_ POINT* Point,
    _Out_ UIA_SAMPLE* Sample);

EXTERN_C_END
