#include "pch.h"
#include "Server.h"
#include <uiautomation.h>

typedef struct _UIA_REQUEST
{
    LONG References;
    HANDLE Completed;
    HWND Window;
    DWORD Process, Thread;
    UIA_OPTIONS Options;
    UIA_LOCATOR Locator;
    UIA_SAMPLE Sample;
    ULONGLONG Start;
    ULONG Operation;
    PWSTR Value;
    POINT Point;
    UIA_OBSERVATION Observation;
} UIA_REQUEST;

struct _UIA_CONTEXT
{
    LONG References;
    RTL_SRWLOCK Lock;
    HANDLE Wake;
    UIA_REQUEST* Pending;
    LOGICAL Stopping;
};

static
ULONG
Util_UIA_GetText(
    _In_ IUIAutomationElement* Element,
    _Out_writes_(BufferCch) PSTR Buffer,
    _In_ ULONG BufferCch);

static
VOID
ReleaseRequest(
    _In_ UIA_REQUEST* Request)
{
    if (InterlockedDecrement(&Request->References) == 0)
    {
        NtClose(Request->Completed);
        Mem_Free(Request->Observation.Elements);
        Mem_Free(Request->Value);
        Mem_Free(Request);
    }
}

static
VOID
ReleaseContext(
    _In_ UIA_CONTEXT* Context)
{
    if (InterlockedDecrement(&Context->References) == 0)
    {
        NtClose(Context->Wake);
        Mem_Free(Context);
    }
}

static
HRESULT
RunRequest(
    _Inout_ UIA_CONTEXT* Context,
    _Inout_ UIA_REQUEST* Request)
{
    NTSTATUS Status;
    HRESULT Hr = S_OK;
    ULONGLONG Elapsed;

    Request->Start = Time_StopWatchStart();
    RtlAcquireSRWLockExclusive(&Context->Lock);
    if (Context->Stopping != FALSE)
    {
        Hr = HRESULT_FROM_WIN32(ERROR_OPERATION_ABORTED);
    } else if (Context->Pending != NULL)
    {
        Hr = HRESULT_FROM_WIN32(ERROR_BUSY);
    } else
    {
        InterlockedIncrement(&Request->References);
        Context->Pending = Request;
        Status = NtSetEvent(Context->Wake, NULL);
        if (!NT_SUCCESS(Status))
        {
            Context->Pending = NULL;
            ReleaseRequest(Request);
            Hr = Err_NtStatusToHr(Status);
        }
    }
    RtlReleaseSRWLockExclusive(&Context->Lock);
    if (FAILED(Hr))
    {
        return Hr;
    }
    Elapsed = Time_StopWatchStop(Request->Start, 1000);
    if (Elapsed >= Request->Options.TimeoutMs)
    {
        return HRESULT_FROM_WIN32(ERROR_TIMEOUT);
    }
    Status = PS_WaitForObject(Request->Completed, Request->Options.TimeoutMs - (ULONG)Elapsed);
    return Status == STATUS_TIMEOUT ? HRESULT_FROM_WIN32(ERROR_TIMEOUT) : Err_NtStatusToHr(Status);
}

static
ULONG
RuntimeId(
    _In_ IUIAutomationElement* Element,
    _Out_writes_to_(WUA_UIA_MAX_RUNTIME_ID, return) LONG* Id)
{
    SAFEARRAY* Array = NULL;
    ULONG Count = 0;
    LONG Lower = 0, Upper = -1;
    if (SUCCEEDED(Element->lpVtbl->GetRuntimeId(Element, &Array)) && Array != NULL)
    {
        if (SafeArrayGetDim(Array) == 1 && SafeArrayGetElemsize(Array) == sizeof(LONG) &&
            SUCCEEDED(SafeArrayGetLBound(Array, 1, &Lower)) && SUCCEEDED(SafeArrayGetUBound(Array, 1, &Upper)) &&
            Upper >= Lower && (LONGLONG)Upper - Lower < WUA_UIA_MAX_RUNTIME_ID)
        {
            for (LONGLONG Position = Lower; Position <= Upper; ++Position)
            {
                LONG Index = (LONG)Position;
                if (FAILED(SafeArrayGetElement(Array, &Index, &Id[Count])))
                {
                    Count = 0;
                    break;
                }
                ++Count;
            }
        }
        SafeArrayDestroy(Array);
    }
    return Count;
}

ULONG
UiaFormatId(
    _In_reads_(Count) const LONG* Id,
    _In_ ULONG Count,
    _Out_writes_(Capacity) PWSTR Text,
    _In_ ULONG Capacity)
{
    ULONG Length = 0;
    for (ULONG Part = 0; Part < Count; ++Part)
    {
        ULONG Written = Str_PrintfExW(Text + Length, Capacity - Length, Part == 0 ? L"%ld" : L",%ld", Id[Part]);
        if (Written == 0)
        {
            return 0;
        }
        Length += Written;
    }
    return Length;
}

static
LOGICAL
ReadStringProperty(
    _In_ IUIAutomationElement* Element,
    _In_ PROPERTYID Property,
    _In_ LOGICAL Cached,
    _Out_writes_z_(Capacity) PWSTR Text,
    _In_ ULONG Capacity)
{
    VARIANT Value;
    LOGICAL Read = FALSE;
    Text[0] = UNICODE_NULL;
    VariantInit(&Value);
    HRESULT Hr = Cached != FALSE ? Element->lpVtbl->GetCachedPropertyValue(Element, Property, &Value) :
                                   Element->lpVtbl->GetCurrentPropertyValue(Element, Property, &Value);
    if (SUCCEEDED(Hr) && Value.vt == VT_BSTR && Value.bstrVal != NULL)
    {
        ULONG Size = SysStringLen(Value.bstrVal), Length = min(Size, Capacity - 1);
        if (Length != 0 && Length < Size && IS_HIGH_SURROGATE(Value.bstrVal[Length - 1]) != FALSE &&
            IS_LOW_SURROGATE(Value.bstrVal[Length]) != FALSE)
        {
            --Length;
        }
        RtlCopyMemory(Text, Value.bstrVal, Length * sizeof(WCHAR));
        Text[Length] = UNICODE_NULL;
        Read = TRUE;
    }
    VariantClear(&Value);
    return Read;
}

static
LOGICAL
CachedBool(
    _In_ IUIAutomationElement* Element,
    _In_ PROPERTYID Property,
    _In_ LOGICAL Default)
{
    VARIANT Value;
    LOGICAL Result = Default;
    VariantInit(&Value);
    if (SUCCEEDED(Element->lpVtbl->GetCachedPropertyValue(Element, Property, &Value)) && Value.vt == VT_BOOL)
    {
        Result = Value.boolVal != VARIANT_FALSE;
    }
    VariantClear(&Value);
    return Result;
}

static
HRESULT
PrepareAutomation(
    _Inout_ IUIAutomation** Automation,
    _In_ DWORD TimeoutMs)
{
    IUIAutomation2* Version2 = NULL;
    HRESULT Hr;

    if (*Automation == NULL)
    {
        Hr = CoCreateInstance(&CLSID_CUIAutomation8, NULL, CLSCTX_INPROC_SERVER,
            &IID_IUIAutomation, (PVOID*)Automation);
        if (FAILED(Hr))
        {
            Hr = CoCreateInstance(&CLSID_CUIAutomation, NULL, CLSCTX_INPROC_SERVER,
                &IID_IUIAutomation, (PVOID*)Automation);
        }
        if (FAILED(Hr))
        {
            return Hr;
        }
    }
    Hr = (*Automation)->lpVtbl->QueryInterface(*Automation, &IID_IUIAutomation2, (PVOID*)&Version2);
    if (Hr == E_NOINTERFACE)
    {
        return S_OK;
    }
    if (FAILED(Hr))
    {
        return Hr;
    }
    Hr = Version2->lpVtbl->put_ConnectionTimeout(Version2, min(TimeoutMs, WUA_UIA_CONNECTION_TIMEOUT_MS));
    if (SUCCEEDED(Hr))
    {
        Hr = Version2->lpVtbl->put_TransactionTimeout(Version2, min(TimeoutMs, WUA_UIA_TRANSACTION_TIMEOUT_MS));
    }
    Version2->lpVtbl->Release(Version2);
    return Hr;
}

typedef struct _UIA_TRAVERSAL
{
    IUIAutomationTreeWalker* Walker;
    IUIAutomationCacheRequest* Cache;
    const UIA_OPTIONS* Options;
    UIA_OBSERVATION* Observation;
    ULONG Capacity;
    ULONGLONG Start;
} UIA_TRAVERSAL;

static
LOGICAL
BudgetReached(
    _Inout_ UIA_TRAVERSAL* Traversal)
{
    if (Time_StopWatchStop(Traversal->Start, 1000) >= Traversal->Options->TimeoutMs)
    {
        Traversal->Observation->TruncationReason = L"timeout";
    } else if (Traversal->Observation->Count >= Traversal->Capacity)
    {
        Traversal->Observation->TruncationReason = L"max_nodes";
    } else
    {
        return FALSE;
    }
    return TRUE;
}

static
VOID
Visit(
    _Inout_ UIA_TRAVERSAL* Traversal,
    _In_ IUIAutomationElement* Element,
    _In_ LONG Parent,
    _In_ ULONG Depth)
{
    UIA_OBSERVATION* Observation = Traversal->Observation;
    UIA_ELEMENT* Item;
    IUIAutomationElement* Child = NULL;
    IUIAutomationElement* Next = NULL;
    HRESULT Hr;
    LONG Index;
    if (BudgetReached(Traversal))
    {
        return;
    }
    Observation->ReachedDepth = max(Depth, Observation->ReachedDepth);
    Index = Observation->Count++;
    Item = &Observation->Elements[Index];
    RtlZeroMemory(Item, sizeof(*Item));
    Item->ParentIndex = Parent;
    Item->RuntimeIdCount = RuntimeId(Element, Item->RuntimeId);
    Item->Password = CachedBool(Element, UIA_IsPasswordPropertyId, TRUE);
    ReadStringProperty(Element, UIA_NamePropertyId, TRUE, Item->Name, ARRAYSIZE(Item->Name));
    ReadStringProperty(Element, UIA_LocalizedControlTypePropertyId, TRUE, Item->Role, ARRAYSIZE(Item->Role));
    ReadStringProperty(Element, UIA_AutomationIdPropertyId, TRUE, Item->AutomationId, ARRAYSIZE(Item->AutomationId));
    Item->Enabled = CachedBool(Element, UIA_IsEnabledPropertyId, FALSE);
    Item->Offscreen = CachedBool(Element, UIA_IsOffscreenPropertyId, TRUE);
    Item->Focused = CachedBool(Element, UIA_HasKeyboardFocusPropertyId, FALSE);
    Item->Focusable = CachedBool(Element, UIA_IsKeyboardFocusablePropertyId, FALSE);
    CONTROLTYPEID ControlType;
    if (SUCCEEDED(Element->lpVtbl->get_CachedControlType(Element, &ControlType)))
    {
        Item->ControlType = ControlType;
    }
    if (Item->ControlType == UIA_DocumentControlTypeId)
    {
        WCHAR Framework[32];
        ReadStringProperty(Element, UIA_FrameworkIdPropertyId, TRUE, Framework, ARRAYSIZE(Framework));
        Item->WebDocument = _wcsicmp(Framework, L"Chrome") == 0 || _wcsicmp(Framework, L"MicrosoftEdge") == 0 ||
                            _wcsicmp(Framework, L"Gecko") == 0 || _wcsicmp(Framework, L"Firefox") == 0;
    }
    Item->BoundsValid = SUCCEEDED(Element->lpVtbl->get_CachedBoundingRectangle(Element, &Item->Bounds));
    if (CachedBool(Element, UIA_IsInvokePatternAvailablePropertyId, FALSE) != FALSE)
    {
        Item->Patterns |= UiaPatternInvoke;
    }
    if (CachedBool(Element, UIA_IsValuePatternAvailablePropertyId, FALSE) != FALSE)
    {
        Item->Patterns |= UiaPatternValue;
    }
    if (CachedBool(Element, UIA_IsTogglePatternAvailablePropertyId, FALSE) != FALSE)
    {
        Item->Patterns |= UiaPatternToggle;
    }
    if (CachedBool(Element, UIA_IsSelectionItemPatternAvailablePropertyId, FALSE) != FALSE)
    {
        Item->Patterns |= UiaPatternSelectionItem;
    }
    if (Item->Password == FALSE && Time_StopWatchStop(Traversal->Start, 1000) < Traversal->Options->TimeoutMs)
    {
        // Do not even request provider values for password controls.
        Item->TextIsValue = ReadStringProperty(Element, UIA_ValueValuePropertyId, FALSE,
                                               Item->Text, ARRAYSIZE(Item->Text)) ||
                            ReadStringProperty(Element, UIA_LegacyIAccessibleValuePropertyId, FALSE,
                                               Item->Text, ARRAYSIZE(Item->Text));
        if (Item->TextIsValue == FALSE)
        {
            CHAR Text[2049];
            ULONG Length = Util_UIA_GetText(Element, Text, ARRAYSIZE(Text)), Written = 0;
            if (Length != 0 && NT_SUCCESS(RtlUTF8ToUnicodeN(Item->Text, sizeof(Item->Text) - sizeof(WCHAR),
                                                             &Written, Text, Length)))
            {
                Item->Text[Written / sizeof(WCHAR)] = UNICODE_NULL;
            }
        }
    }
    if (Item->Enabled != FALSE && Item->Offscreen == FALSE &&
        Time_StopWatchStop(Traversal->Start, 1000) < Traversal->Options->TimeoutMs)
    {
        BOOL Available = FALSE;
        Item->ClickablePointValid = SUCCEEDED(Element->lpVtbl->GetClickablePoint(Element,
            &Item->ClickablePoint, &Available)) && Available != FALSE;
    }
    if (Time_StopWatchStop(Traversal->Start, 1000) >= Traversal->Options->TimeoutMs)
    {
        Observation->TruncationReason = L"timeout";
        goto Exit;
    }
    Hr = Traversal->Walker->lpVtbl->GetFirstChildElementBuildCache(Traversal->Walker, Element, Traversal->Cache,
        &Child);
    if (FAILED(Hr))
    {
        Observation->Status = Hr;
        Observation->TruncationReason = L"uia_error";
        goto Exit;
    }
    if (Child != NULL && Depth >= Traversal->Options->MaxDepth)
    {
        if (Observation->TruncationReason == NULL)
        {
            Observation->TruncationReason = L"max_depth";
        }
        goto Exit;
    }
    while (Child != NULL)
    {
        if (BudgetReached(Traversal))
        {
            break;
        }
        Visit(Traversal, Child, Index, Depth + 1);
        if (Time_StopWatchStop(Traversal->Start, 1000) >= Traversal->Options->TimeoutMs)
        {
            Observation->TruncationReason = L"timeout";
            break;
        }
        Hr = Traversal->Walker->lpVtbl->GetNextSiblingElementBuildCache(Traversal->Walker, Child, Traversal->Cache,
            &Next);
        if (FAILED(Hr))
        {
            Observation->Status = Hr;
            Observation->TruncationReason = L"uia_error";
            break;
        }
        Child->lpVtbl->Release(Child);
        Child = Next;
        Next = NULL;
    }
Exit:
    if (Child != NULL)
    {
        Child->lpVtbl->Release(Child);
    }
    if (Next != NULL)
    {
        Next->lpVtbl->Release(Next);
    }
}

static
HRESULT
FindRuntimeId(
    _In_ IUIAutomationTreeWalker* Walker,
    _In_ IUIAutomationElement* Element,
    _In_ const UIA_REQUEST* Request,
    _Inout_ PULONG Remaining,
    _In_ ULONG Depth,
    _Outptr_ IUIAutomationElement** Found);

static
HRESULT
ObserveInThread(
    _In_ IUIAutomation* Automation,
    _In_ const UIA_REQUEST* Request,
    _Out_ UIA_OBSERVATION* Observation)
{
    IUIAutomationCacheRequest* Cache = NULL;
    IUIAutomationElement* Root = NULL;
    IUIAutomationTreeWalker* Walker = NULL;
    UIA_TRAVERSAL Traversal;
    const PROPERTYID Properties[] = {
        UIA_NamePropertyId, UIA_LocalizedControlTypePropertyId, UIA_AutomationIdPropertyId,
        UIA_BoundingRectanglePropertyId, UIA_IsEnabledPropertyId,
        UIA_IsOffscreenPropertyId, UIA_IsPasswordPropertyId, UIA_HasKeyboardFocusPropertyId,
        UIA_IsInvokePatternAvailablePropertyId, UIA_IsValuePatternAvailablePropertyId,
        UIA_IsTogglePatternAvailablePropertyId, UIA_IsSelectionItemPatternAvailablePropertyId,
        UIA_ControlTypePropertyId, UIA_FrameworkIdPropertyId, UIA_IsKeyboardFocusablePropertyId
    };
    HRESULT Hr;
    RtlZeroMemory(Observation, sizeof(*Observation));
    Hr = Automation->lpVtbl->CreateCacheRequest(Automation, &Cache);
    if (FAILED(Hr))
    {
        goto Exit;
    }
    Hr = Cache->lpVtbl->put_TreeScope(Cache, TreeScope_Element);
    if (FAILED(Hr))
    {
        goto Exit;
    }
    for (ULONG Index = 0; Index < ARRAYSIZE(Properties); ++Index)
    {
        Hr = Cache->lpVtbl->AddProperty(Cache, Properties[Index]);
        if (FAILED(Hr))
        {
            goto Exit;
        }
    }
    Hr = Automation->lpVtbl->ElementFromHandleBuildCache(Automation, Request->Window, Cache, &Root);
    if (FAILED(Hr))
    {
        goto Exit;
    }
    if (Root == NULL)
    {
        Hr = UIA_E_ELEMENTNOTAVAILABLE;
        goto Exit;
    }
    Hr = Automation->lpVtbl->get_ControlViewWalker(Automation, &Walker);
    if (FAILED(Hr))
    {
        goto Exit;
    }
    if (Request->Options.RuntimeIdCount != 0)
    {
        IUIAutomationElement* Subtree = NULL;
        ULONG Remaining = 4096;
        Hr = FindRuntimeId(Walker, Root, Request, &Remaining, 0, &Subtree);
        if (FAILED(Hr))
        {
            goto Exit;
        }
        Root->lpVtbl->Release(Root);
        Root = NULL;
        Hr = Subtree->lpVtbl->BuildUpdatedCache(Subtree, Cache, &Root);
        Subtree->lpVtbl->Release(Subtree);
        if (FAILED(Hr))
        {
            goto Exit;
        }
    }
    Traversal.Walker = Walker;
    Traversal.Cache = Cache;
    Traversal.Options = &Request->Options;
    Traversal.Observation = Observation;
    Traversal.Capacity = Request->Options.MaxNodes;
    Traversal.Start = Request->Start;
    Observation->Elements = (UIA_ELEMENT*)Mem_Alloc(Traversal.Capacity * sizeof(UIA_ELEMENT));
    if (Observation->Elements == NULL)
    {
        Hr = E_OUTOFMEMORY;
        goto Exit;
    }
    Visit(&Traversal, Root, -1, 0);
    Hr = Observation->Status;
Exit:
    if (Walker != NULL)
    {
        Walker->lpVtbl->Release(Walker);
    }
    if (Root != NULL)
    {
        Root->lpVtbl->Release(Root);
    }
    if (Cache != NULL)
    {
        Cache->lpVtbl->Release(Cache);
    }
    Observation->Status = Hr;
    return Hr;
}

static
HRESULT
FindRuntimeId(
    _In_ IUIAutomationTreeWalker* Walker,
    _In_ IUIAutomationElement* Element,
    _In_ const UIA_REQUEST* Request,
    _Inout_ PULONG Remaining,
    _In_ ULONG Depth,
    _Outptr_ IUIAutomationElement** Found)
{
    LONG Id[WUA_UIA_MAX_RUNTIME_ID];
    IUIAutomationElement* Child = NULL;
    IUIAutomationElement* Next = NULL;
    HRESULT Hr;
    *Found = NULL;
    if (Time_StopWatchStop(Request->Start, 1000) >= Request->Options.TimeoutMs)
    {
        return HRESULT_FROM_WIN32(ERROR_TIMEOUT);
    }
    if (*Remaining == 0)
    {
        return HRESULT_FROM_WIN32(ERROR_MORE_DATA);
    }
    --*Remaining;
    if (RuntimeId(Element, Id) == Request->Options.RuntimeIdCount &&
        RtlEqualMemory(Id, Request->Options.RuntimeId, Request->Options.RuntimeIdCount * sizeof(LONG)))
    {
        Element->lpVtbl->AddRef(Element);
        *Found = Element;
        return S_OK;
    }
    if (Depth >= WUA_UIA_MAX_DEPTH)
    {
        return UIA_E_ELEMENTNOTAVAILABLE;
    }
    if (Time_StopWatchStop(Request->Start, 1000) >= Request->Options.TimeoutMs)
    {
        return HRESULT_FROM_WIN32(ERROR_TIMEOUT);
    }
    Hr = Walker->lpVtbl->GetFirstChildElement(Walker, Element, &Child);
    if (FAILED(Hr))
    {
        goto Exit;
    }
    while (Child != NULL)
    {
        Hr = FindRuntimeId(Walker, Child, Request, Remaining, Depth + 1, Found);
        if (Hr != UIA_E_ELEMENTNOTAVAILABLE)
        {
            goto Exit;
        }
        if (Time_StopWatchStop(Request->Start, 1000) >= Request->Options.TimeoutMs)
        {
            Hr = HRESULT_FROM_WIN32(ERROR_TIMEOUT);
            goto Exit;
        }
        Hr = Walker->lpVtbl->GetNextSiblingElement(Walker, Child, &Next);
        if (FAILED(Hr))
        {
            goto Exit;
        }
        Child->lpVtbl->Release(Child);
        Child = Next;
        Next = NULL;
    }
    Hr = UIA_E_ELEMENTNOTAVAILABLE;
Exit:
    if (Child != NULL)
    {
        Child->lpVtbl->Release(Child);
    }
    if (Next != NULL)
    {
        Next->lpVtbl->Release(Next);
    }
    return Hr;
}

static
HRESULT
ResolveClickPoint(
    _In_ IUIAutomation* Automation,
    _In_ IUIAutomationTreeWalker* Walker,
    _In_ IUIAutomationElement* Element,
    _Inout_ UIA_REQUEST* Request)
{
    CAPTURED_FRAME Frame;
    RECT Bounds;
    POINT Clickable;
    IUIAutomationElement* Hit = NULL;
    BOOL Offscreen, Available, Same;
    HRESULT Hr = Element->lpVtbl->get_CurrentIsOffscreen(Element, &Offscreen);
    if (FAILED(Hr) || Offscreen != FALSE)
    {
        return FAILED(Hr) ? Hr : UIA_E_NOCLICKABLEPOINT;
    }
    Hr = MeasureFrame(Request->Window, &Frame);
    if (FAILED(Hr))
    {
        return Hr;
    }
    Hr = Element->lpVtbl->get_CurrentBoundingRectangle(Element, &Bounds);
    if (FAILED(Hr))
    {
        return Hr;
    }
    LOGICAL HasClickable = SUCCEEDED(Element->lpVtbl->GetClickablePoint(Element, &Clickable, &Available)) && Available;
    if (CuaElementPoint(&Bounds, HasClickable ? &Clickable : NULL, &Frame, &Request->Point) == FALSE)
    {
        return UIA_E_NOCLICKABLEPOINT;
    }
    // A rectangle center can belong to a sibling even inside the correct HWND.
    Hr = Automation->lpVtbl->ElementFromPoint(Automation, Request->Point, &Hit);
    while (SUCCEEDED(Hr) && Hit != NULL)
    {
        IUIAutomationElement* Parent = NULL;
        Hr = Automation->lpVtbl->CompareElements(Automation, Hit, Element, &Same);
        if (SUCCEEDED(Hr) && Same == FALSE)
        {
            Hr = Time_StopWatchStop(Request->Start, 1000) >= Request->Options.TimeoutMs
                ? HRESULT_FROM_WIN32(ERROR_TIMEOUT) : Walker->lpVtbl->GetParentElement(Walker, Hit, &Parent);
        }
        Hit->lpVtbl->Release(Hit);
        if (SUCCEEDED(Hr) && Same)
        {
            return S_OK;
        }
        Hit = Parent;
    }
    return FAILED(Hr) ? Hr : UIA_E_NOCLICKABLEPOINT;
}

static
HRESULT
MatchTarget(
    _In_ IUIAutomation* Automation,
    _In_ IUIAutomationElement* Root,
    _Inout_ UIA_REQUEST* Request,
    _Outptr_result_maybenull_ IUIAutomationElement** Target)
{
    UIA_LOCATOR* Key = &Request->Locator;
    IUIAutomationCondition *First = NULL, *Type = NULL, *Both = NULL;
    IUIAutomationElementArray* Items = NULL;
    VARIANT Value = { 0 };
    int Count;
    HRESULT Hr;
    *Target = NULL;
    if (Key->IdCount != 0)
    {
        Value.vt = VT_ARRAY | VT_I4;
        Hr = Automation->lpVtbl->IntNativeArrayToSafeArray(Automation, (int*)Key->Id, Key->IdCount, &Value.parray);
        if (SUCCEEDED(Hr))
        {
            Hr = Automation->lpVtbl->CreatePropertyCondition(Automation, UIA_RuntimeIdPropertyId, Value, &First);
        }
    } else
    {
        Value.vt = VT_BSTR;
        Value.bstrVal = SysAllocString(Key->Match);
        Hr = Value.bstrVal == NULL ? E_OUTOFMEMORY : Automation->lpVtbl->CreatePropertyCondition(Automation,
            Key->ControlType != 0 ? UIA_NamePropertyId : UIA_AutomationIdPropertyId, Value, &First);
    }
    VariantClear(&Value);
    if (SUCCEEDED(Hr) && Key->ControlType != 0)
    {
        Value.vt = VT_I4;
        Value.lVal = Key->ControlType;
        Hr = Automation->lpVtbl->CreatePropertyCondition(Automation, UIA_ControlTypePropertyId, Value, &Type);
        if (SUCCEEDED(Hr))
        {
            Hr = Automation->lpVtbl->CreateAndCondition(Automation, First, Type, &Both);
        }
    }
    if (SUCCEEDED(Hr))
    {
        Hr = Root->lpVtbl->FindAll(Root, TreeScope_Subtree, Both != NULL ? Both : First, &Items);
    }
    if (SUCCEEDED(Hr))
    {
        Hr = Items != NULL ? Items->lpVtbl->get_Length(Items, &Count) : E_UNEXPECTED;
    }
    if (SUCCEEDED(Hr))
    {
        Request->Sample.Matches = Count;
        for (int Index = 0; Index < min(Count, 2); ++Index)
        {
            IUIAutomationElement* Item = NULL;
            Hr = Items->lpVtbl->GetElement(Items, Index, &Item);
            if (FAILED(Hr) || Item == NULL)
            {
                Hr = FAILED(Hr) ? Hr : UIA_E_ELEMENTNOTAVAILABLE;
                break;
            }
            LONG Id[WUA_UIA_MAX_RUNTIME_ID];
            ULONG Parts = RuntimeId(Item, Id);
            UiaFormatId(Id, Parts, Request->Sample.Candidates[Index], ARRAYSIZE(Request->Sample.Candidates[Index]));
            if (Count == 1)
            {
                *Target = Item;
            } else
            {
                Item->lpVtbl->Release(Item);
            }
        }
    }
    if (Items != NULL)
    {
        Items->lpVtbl->Release(Items);
    }
    if (Both != NULL)
    {
        Both->lpVtbl->Release(Both);
    }
    if (Type != NULL)
    {
        Type->lpVtbl->Release(Type);
    }
    if (First != NULL)
    {
        First->lpVtbl->Release(First);
    }
    return Hr;
}

static
HRESULT
ProbeText(
    _In_ IUIAutomationElement* Element,
    _Inout_ UIA_REQUEST* Request)
{
    BOOL Password = TRUE;
    BSTR Text = NULL;
    VARIANT Value;
    IUIAutomationTextPattern* Pattern = NULL;
    IUIAutomationTextRange* Range = NULL;
    HRESULT Hr = Element->lpVtbl->get_CurrentIsPassword(Element, &Password);
    if (FAILED(Hr) || Password != FALSE)
    {
        return FAILED(Hr) ? Hr : E_ACCESSDENIED;
    }
    UINT Length = (UINT)wcslen(Request->Value);
    VariantInit(&Value);
    Hr = Element->lpVtbl->GetCurrentPropertyValueEx(Element, UIA_ValueValuePropertyId, TRUE, &Value);
    if (SUCCEEDED(Hr) && Value.vt == VT_BSTR)
    {
        Text = Value.bstrVal;
        Value.vt = VT_EMPTY;
    } else if (SUCCEEDED(Hr))
    {
        Hr = Element->lpVtbl->GetCurrentPatternAs(Element, UIA_TextPatternId, &IID_IUIAutomationTextPattern,
                                                   (void**)&Pattern);
        if (SUCCEEDED(Hr) && Pattern != NULL)
        {
            Hr = Pattern->lpVtbl->get_DocumentRange(Pattern, &Range);
            if (SUCCEEDED(Hr))
            {
                Hr = Range != NULL ? Range->lpVtbl->GetText(Range, Length + 1, &Text) : E_UNEXPECTED;
            }
        } else if (Hr == UIA_E_NOTSUPPORTED || Hr == E_NOINTERFACE || SUCCEEDED(Hr))
        {
            // StaticText controls commonly expose their text as Name only.
            Hr = Element->lpVtbl->get_CurrentName(Element, &Text);
        }
    }
    if (SUCCEEDED(Hr))
    {
        Request->Sample.TextKnown = TRUE;
        Request->Sample.TextMatches = SysStringLen(Text) == Length &&
            (Length == 0 || RtlEqualMemory(Request->Value, Text, Length * sizeof(WCHAR)) != FALSE);
    }
    VariantClear(&Value);
    SysFreeString(Text);
    if (Range != NULL)
    {
        Range->lpVtbl->Release(Range);
    }
    if (Pattern != NULL)
    {
        Pattern->lpVtbl->Release(Pattern);
    }
    return Hr;
}

static
HRESULT
MayAct(
    _In_ const UIA_REQUEST* Request)
{
    return Time_StopWatchStop(Request->Start, 1000) >= Request->Options.TimeoutMs
        ? HRESULT_FROM_WIN32(ERROR_TIMEOUT) : CuaControlCheck(Request->Locator.InputGeneration);
}

static
HRESULT
ActInThread(
    _In_ IUIAutomation* Automation,
    _In_ HWND Window,
    _Inout_ UIA_REQUEST* Request)
{
    IUIAutomationElement* Root = NULL;
    IUIAutomationElement* Element = NULL;
    IUIAutomationTreeWalker* Walker = NULL;
    IUnknown* Pattern = NULL;
    ULONG Remaining = 4096;
    BOOL Enabled = FALSE;
    HRESULT Hr;
    Hr = Automation->lpVtbl->ElementFromHandle(Automation, Window, &Root);
    if (FAILED(Hr))
    {
        goto Exit;
    }
    if (Root == NULL)
    {
        Hr = UIA_E_ELEMENTNOTAVAILABLE;
        goto Exit;
    }
    Hr = Automation->lpVtbl->get_ControlViewWalker(Automation, &Walker);
    if (FAILED(Hr))
    {
        goto Exit;
    }
    if (Request->Options.RuntimeIdCount != 0)
    {
        IUIAutomationElement* Scope = NULL;
        Hr = FindRuntimeId(Walker, Root, Request, &Remaining, 0, &Scope);
        if (FAILED(Hr))
        {
            goto Exit; // Missing scope is unknown, not evidence that a descendant disappeared.
        }
        Root->lpVtbl->Release(Root);
        Root = Scope;
    }
    Hr = MatchTarget(Automation, Root, Request, &Element);
    if (FAILED(Hr))
    {
        goto Exit;
    }
    if (Element == NULL)
    {
        Hr = Request->Sample.Matches > 1 ? HRESULT_FROM_WIN32(ERROR_DUP_NAME) :
             Request->Operation == UiaActionProbe ? S_OK : HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
        goto Exit;
    }
    if (Time_StopWatchStop(Request->Start, 1000) >= Request->Options.TimeoutMs)
    {
        Hr = HRESULT_FROM_WIN32(ERROR_TIMEOUT);
        goto Exit;
    }
    Hr = Element->lpVtbl->get_CurrentIsEnabled(Element, &Enabled);
    if (FAILED(Hr))
    {
        goto Exit;
    }
    Request->Sample.Enabled = Enabled != FALSE;
    if (Request->Operation == UiaActionProbe)
    {
        BOOL Offscreen;
        Hr = Element->lpVtbl->get_CurrentIsOffscreen(Element, &Offscreen);
        if (SUCCEEDED(Hr))
        {
            Request->Sample.Visible = Offscreen == FALSE;
            if (Request->Value != NULL)
            {
                Hr = ProbeText(Element, Request);
            }
        }
        goto Exit;
    }
    if (Enabled == FALSE)
    {
        Hr = UIA_E_ELEMENTNOTENABLED;
        goto Exit;
    }
    if (Time_StopWatchStop(Request->Start, 1000) >= Request->Options.TimeoutMs)
    {
        Hr = HRESULT_FROM_WIN32(ERROR_TIMEOUT);
        goto Exit;
    }
    switch (Request->Operation)
    {
        case UiaActionClickPoint:
            Hr = ResolveClickPoint(Automation, Walker, Element, Request);
            break;
        case UiaActionInvoke:
            Hr = Element->lpVtbl->GetCurrentPatternAs(Element, UIA_InvokePatternId,
                &IID_IUIAutomationInvokePattern, (PVOID*)&Pattern);
            if (FAILED(Hr))
            {
                goto Exit;
            }
            Hr = MayAct(Request);
            if (FAILED(Hr))
            {
                goto Exit;
            }
            Hr = ((IUIAutomationInvokePattern*)Pattern)->lpVtbl->Invoke((IUIAutomationInvokePattern*)Pattern);
            break;
        case UiaActionSetValue:
        {
            BOOL ReadOnly = TRUE;
            IUIAutomationValuePattern* ValuePattern;
            BSTR Text;

            Hr = Element->lpVtbl->GetCurrentPatternAs(Element, UIA_ValuePatternId,
                &IID_IUIAutomationValuePattern, (PVOID*)&Pattern);
            if (FAILED(Hr))
            {
                goto Exit;
            }
            ValuePattern = (IUIAutomationValuePattern*)Pattern;
            if (Time_StopWatchStop(Request->Start, 1000) >= Request->Options.TimeoutMs)
            {
                Hr = HRESULT_FROM_WIN32(ERROR_TIMEOUT);
                goto Exit;
            }
            Hr = ValuePattern->lpVtbl->get_CurrentIsReadOnly(ValuePattern, &ReadOnly);
            if (FAILED(Hr))
            {
                goto Exit;
            }
            if (ReadOnly != FALSE)
            {
                Hr = E_ACCESSDENIED;
                goto Exit;
            }
            Text = SysAllocString(Request->Value);
            if (Text == NULL)
            {
                Hr = E_OUTOFMEMORY;
                goto Exit;
            }
            Hr = MayAct(Request);
            if (SUCCEEDED(Hr))
            {
                Hr = ValuePattern->lpVtbl->SetValue(ValuePattern, Text);
            }
            SysFreeString(Text);
            break;
        }
        case UiaActionToggle:
            Hr = Element->lpVtbl->GetCurrentPatternAs(Element, UIA_TogglePatternId,
                &IID_IUIAutomationTogglePattern, (PVOID*)&Pattern);
            if (FAILED(Hr))
            {
                goto Exit;
            }
            Hr = MayAct(Request);
            if (FAILED(Hr))
            {
                goto Exit;
            }
            Hr = ((IUIAutomationTogglePattern*)Pattern)->lpVtbl->Toggle((IUIAutomationTogglePattern*)Pattern);
            break;
        case UiaActionSelect:
            Hr = Element->lpVtbl->GetCurrentPatternAs(Element, UIA_SelectionItemPatternId,
                &IID_IUIAutomationSelectionItemPattern, (PVOID*)&Pattern);
            if (FAILED(Hr))
            {
                goto Exit;
            }
            Hr = MayAct(Request);
            if (FAILED(Hr))
            {
                goto Exit;
            }
            Hr = ((IUIAutomationSelectionItemPattern*)Pattern)->lpVtbl->Select(
                (IUIAutomationSelectionItemPattern*)Pattern);
            break;
        default:
            Hr = E_INVALIDARG;
            goto Exit;
    }
Exit:
    if (Pattern != NULL)
    {
        Pattern->lpVtbl->Release(Pattern);
    }
    if (Walker != NULL)
    {
        Walker->lpVtbl->Release(Walker);
    }
    if (Element != NULL)
    {
        Element->lpVtbl->Release(Element);
    }
    if (Root != NULL)
    {
        Root->lpVtbl->Release(Root);
    }
    return Hr;
}

static
_Function_class_(USER_THREAD_START_ROUTINE)
NTSTATUS
NTAPI
UiaThread(
    _In_ PVOID Parameter)
{
    UIA_CONTEXT* Context = (UIA_CONTEXT*)Parameter;
    UIA_REQUEST* Request;
    IUIAutomation* Automation = NULL;
    HRESULT Init = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    HRESULT Hr;
    NTSTATUS Status;
    DWORD Process, Thread;
    LOGICAL Stop;

    for (;;)
    {
        Status = NtWaitForSingleObject(Context->Wake, FALSE, NULL);
        RtlAcquireSRWLockExclusive(&Context->Lock);
        Stop = Context->Stopping != FALSE || !NT_SUCCESS(Status);
        Context->Stopping = Stop;
        Request = Context->Pending;
        RtlReleaseSRWLockExclusive(&Context->Lock);
        if (Request == NULL)
        {
            if (Stop != FALSE)
            {
                break;
            }
            continue;
        }
        Hr = HRESULT_FROM_WIN32(ERROR_OPERATION_ABORTED);
        if (Stop != FALSE)
        {
            goto Complete;
        }
        Thread = GetWindowThreadProcessId(Request->Window, &Process);
        if (Thread != Request->Thread || Process != Request->Process || !IsWindow(Request->Window))
        {
            Hr = UIA_E_ELEMENTNOTAVAILABLE;
            goto Complete;
        }
        if (Time_StopWatchStop(Request->Start, 1000) >= Request->Options.TimeoutMs)
        {
            Hr = HRESULT_FROM_WIN32(ERROR_TIMEOUT);
            goto Complete;
        }
        if (FAILED(Init))
        {
            Init = CoInitializeEx(NULL, COINIT_MULTITHREADED);
        }
        Hr = Init;
        if (FAILED(Hr))
        {
            goto Complete;
        }
        if (Time_StopWatchStop(Request->Start, 1000) >= Request->Options.TimeoutMs)
        {
            Hr = HRESULT_FROM_WIN32(ERROR_TIMEOUT);
            goto Complete;
        }
        Hr = PrepareAutomation(&Automation, Request->Options.TimeoutMs);
        if (FAILED(Hr))
        {
            goto Complete;
        }
        if (Time_StopWatchStop(Request->Start, 1000) >= Request->Options.TimeoutMs)
        {
            Hr = HRESULT_FROM_WIN32(ERROR_TIMEOUT);
        } else if (Request->Operation == 0)
        {
            Hr = ObserveInThread(Automation, Request, &Request->Observation);
        } else
        {
            Hr = ActInThread(Automation, Request->Window, Request);
        }
Complete:
        Request->Observation.Status = Hr;
        RtlAcquireSRWLockExclusive(&Context->Lock);
        Context->Pending = NULL;
        RtlReleaseSRWLockExclusive(&Context->Lock);
        NtSetEvent(Request->Completed, NULL);
        ReleaseRequest(Request);
        if (Stop != FALSE)
        {
            break;
        }
    }
    if (Automation != NULL)
    {
        Automation->lpVtbl->Release(Automation);
    }
    if (SUCCEEDED(Init))
    {
        CoUninitialize();
    }
    ReleaseContext(Context);
    return STATUS_SUCCESS;
}

HRESULT
UiaCreate(
    _Outptr_ UIA_CONTEXT** Context)
{
    UIA_CONTEXT* Value;
    HRESULT Hr;

    *Context = NULL;
    Value = (UIA_CONTEXT*)Mem_Alloc(sizeof(*Value));
    if (Value == NULL)
    {
        return E_OUTOFMEMORY;
    }
    RtlZeroMemory(Value, sizeof(*Value));
    RtlInitializeSRWLock(&Value->Lock);
    Hr = Err_NtStatusToHr(NtCreateEvent(&Value->Wake, EVENT_ALL_ACCESS, NULL, SynchronizationEvent, FALSE));
    if (FAILED(Hr))
    {
        Mem_Free(Value);
        return Hr;
    }
    Value->References = 2;
    Hr = Err_NtStatusToHr(PS_CreateThread(NtCurrentProcess(), FALSE, UiaThread, Value, NULL, NULL));
    if (FAILED(Hr))
    {
        Value->References = 1;
        ReleaseContext(Value);
        return Hr;
    }
    *Context = Value;
    return S_OK;
}

VOID
UiaDestroy(
    _In_ UIA_CONTEXT* Context)
{
    RtlAcquireSRWLockExclusive(&Context->Lock);
    Context->Stopping = TRUE;
    NtSetEvent(Context->Wake, NULL);
    RtlReleaseSRWLockExclusive(&Context->Lock);
    // A blocked provider retains the thread's reference until it returns or this process exits.
    ReleaseContext(Context);
}

static
HRESULT
NewRequest(
    _In_ HWND Window,
    _In_ const UIA_OPTIONS* Options,
    _Outptr_ UIA_REQUEST** Request)
{
    UIA_REQUEST* Value;
    HRESULT Hr;

    *Request = NULL;
    if (Options->MaxNodes == 0 || Options->MaxNodes > WUA_UIA_MAX_NODES || Options->MaxDepth > WUA_UIA_MAX_DEPTH ||
        Options->TimeoutMs == 0 || Options->TimeoutMs > WUA_UIA_MAX_TIMEOUT_MS)
    {
        return E_INVALIDARG;
    }
    Value = (UIA_REQUEST*)Mem_Alloc(sizeof(*Value));
    if (Value == NULL)
    {
        return E_OUTOFMEMORY;
    }
    RtlZeroMemory(Value, sizeof(*Value));
    Value->Window = Window;
    Value->Options = *Options;
    Value->Thread = GetWindowThreadProcessId(Window, &Value->Process);
    if (Value->Thread == 0 || !IsWindow(Window))
    {
        Mem_Free(Value);
        return UIA_E_ELEMENTNOTAVAILABLE;
    }
    Hr = Err_NtStatusToHr(NtCreateEvent(&Value->Completed, EVENT_ALL_ACCESS, NULL, NotificationEvent, FALSE));
    if (FAILED(Hr))
    {
        Mem_Free(Value);
        return Hr;
    }
    Value->References = 1;
    *Request = Value;
    return S_OK;
}

HRESULT
UiaObserve(
    _Inout_ UIA_CONTEXT* Context,
    _In_ HWND Window,
    _In_ const UIA_OPTIONS* Options,
    _Out_ UIA_OBSERVATION* Observation)
{
    UIA_REQUEST* Request = NULL;
    HRESULT Hr;

    RtlZeroMemory(Observation, sizeof(*Observation));
    Hr = NewRequest(Window, Options, &Request);
    if (FAILED(Hr))
    {
        goto Exit;
    }
    Hr = RunRequest(Context, Request);
    if (SUCCEEDED(Hr))
    {
        *Observation = Request->Observation;
        Request->Observation.Elements = NULL;
        Hr = Observation->Status;
    }
Exit:
    if (Request != NULL)
    {
        ReleaseRequest(Request);
    }
    Observation->Status = Hr;
    return Hr;
}

HRESULT
UiaAct(
    _Inout_ UIA_CONTEXT* Context,
    _In_ HWND Window,
    _In_ const UIA_LOCATOR* Locator,
    _In_ UIA_ACTION Action,
    _In_opt_ PCWSTR Value,
    _In_ DWORD TimeoutMs,
    _Out_opt_ POINT* Point,
    _Out_ UIA_SAMPLE* Sample)
{
    UIA_OPTIONS Options = { WUA_UIA_DEFAULT_NODES, WUA_UIA_DEFAULT_DEPTH, TimeoutMs };
    UIA_REQUEST* Request = NULL;
    SIZE_T Length = Value != NULL ? wcslen(Value) : 0;
    HRESULT Hr = E_INVALIDARG;
    RtlZeroMemory(Sample, sizeof(*Sample));
    Sample->Matches = -1;

    if (Length > 16384 || (Action == UiaActionSetValue && Value == NULL))
    {
        goto Exit;
    }
    Hr = NewRequest(Window, &Options, &Request);
    if (FAILED(Hr))
    {
        goto Exit;
    }
    Request->Operation = Action;
    Request->Locator = *Locator;
    Request->Sample.Matches = -1;
    Request->Options.RuntimeIdCount = Locator->RootCount;
    RtlCopyMemory(Request->Options.RuntimeId, Locator->Root, Locator->RootCount * sizeof(LONG));
    if (Value != NULL)
    {
        Request->Value = (PWSTR)Mem_Alloc((Length + 1) * sizeof(WCHAR));
        if (Request->Value == NULL)
        {
            Hr = E_OUTOFMEMORY;
            goto Exit;
        }
        RtlCopyMemory(Request->Value, Value, (Length + 1) * sizeof(WCHAR));
    }
    Hr = RunRequest(Context, Request);
    if (SUCCEEDED(Hr))
    {
        Hr = Request->Observation.Status;
        *Sample = Request->Sample;
        if (SUCCEEDED(Hr) && Point != NULL)
        {
            *Point = Request->Point;
        }
    }
Exit:
    if (Request != NULL)
    {
        ReleaseRequest(Request);
    }
    return Hr;
}

static
_Success_(return > 0)
ULONG
Util_UIA_GetTextFromTextRange(
    _In_ IUIAutomationTextRange * TextRange,
    _Out_writes_(BufferCch) PSTR Buffer,
    _In_ ULONG BufferCch)
{
    BSTR Text;
    ULONG BytesWritten;

    BytesWritten = 0;
    if (SUCCEEDED(TextRange->lpVtbl->GetText(TextRange, BufferCch, &Text)) && Text != NULL)
    {
        RtlUnicodeToUTF8N(Buffer, BufferCch - 1, &BytesWritten, Text, SysStringLen(Text) * sizeof(WCHAR));
        SysFreeString(Text);
        Buffer[BytesWritten] = ANSI_NULL;
    }
    return BytesWritten;
}

static
_Success_(return > 0)
ULONG
Util_UIA_GetTextFromDocumentPattern(
    _In_ IUIAutomationElement * Element,
    _In_ PATTERNID PatternId,
    _Out_writes_(BufferCch) PSTR Buffer,
    _In_ ULONG BufferCch)
{
    IUIAutomationTextPattern* TextPattern;
    IUIAutomationTextRange* DocumentRange;
    ULONG BytesWritten;

    BytesWritten = 0;
    if (SUCCEEDED(Element->lpVtbl->GetCurrentPatternAs(Element, PatternId, &IID_IUIAutomationTextPattern,
        (PVOID*)&TextPattern)))
    {
        if (SUCCEEDED(TextPattern->lpVtbl->get_DocumentRange(TextPattern, &DocumentRange)))
        {
            BytesWritten = Util_UIA_GetTextFromTextRange(DocumentRange, Buffer, BufferCch);
            DocumentRange->lpVtbl->Release(DocumentRange);
        }
        TextPattern->lpVtbl->Release(TextPattern);
    }
    return BytesWritten;
}

static
ULONG
Util_UIA_GetText(
    _In_ IUIAutomationElement * Element,
    _Out_writes_(BufferCch) PSTR Buffer,
    _In_ ULONG BufferCch)
{
    IUIAutomationTextChildPattern* TextChildPattern;
    IUIAutomationTextRange* TextRange;
    ULONG BytesWritten;

    if (BufferCch == 0)
    {
        return 0;
    }

    /* Try UIA_TextPatternId */
    BytesWritten = Util_UIA_GetTextFromDocumentPattern(Element, UIA_TextPatternId, Buffer, BufferCch);
    if (BytesWritten > 0)
    {
        return BytesWritten;
    }

    /* Try UIA_TextPattern2Id */
    BytesWritten = Util_UIA_GetTextFromDocumentPattern(Element, UIA_TextPattern2Id, Buffer, BufferCch);
    if (BytesWritten > 0)
    {
        return BytesWritten;
    }

    /* Try UIA_TextChildPatternId */
    if (SUCCEEDED(Element->lpVtbl->GetCurrentPatternAs(Element, UIA_TextChildPatternId,
        &IID_IUIAutomationTextChildPattern, (PVOID*)&TextChildPattern)))
    {
        if (SUCCEEDED(TextChildPattern->lpVtbl->get_TextRange(TextChildPattern, &TextRange)))
        {
            BytesWritten = Util_UIA_GetTextFromTextRange(TextRange, Buffer, BufferCch);
            TextRange->lpVtbl->Release(TextRange);
        } else
        {
            BytesWritten = 0;
        }
        TextChildPattern->lpVtbl->Release(TextChildPattern);
        if (BytesWritten > 0)
        {
            return BytesWritten;
        }
    }

    return 0;
}
