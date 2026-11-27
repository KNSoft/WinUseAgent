#include "pch.h"
#include "Server.h"

#define NAMED_KEYS(X) X(CTRL, CONTROL) X(CONTROL, CONTROL) X(SHIFT, SHIFT) X(ALT, MENU) X(WIN, LWIN) \
    X(ENTER, RETURN) X(TAB, TAB) X(ESC, ESCAPE) X(ESCAPE, ESCAPE) X(SPACE, SPACE) X(BACKSPACE, BACK) \
    X(DELETE, DELETE) X(INSERT, INSERT) X(HOME, HOME) X(END, END) X(PAGEUP, PRIOR) X(PAGEDOWN, NEXT) \
    X(LEFT, LEFT) X(RIGHT, RIGHT) X(UP, UP) X(DOWN, DOWN)

#define KEY_TEXT(Name, Code) L" " L## #Name
const WCHAR CuaKeyNames[] = L"A-Z 0-9 F1-F24" NAMED_KEYS(KEY_TEXT);
#undef KEY_TEXT

HRESULT
CuaKeyCode(
    _Inout_ CUA_COMMAND* Command,
    _In_ PCWSTR Name,
    _Out_ PWORD Key)
{
#define KEY_ENTRY(Name, Code) { L## #Name, VK_##Code },
    static const struct { PCWSTR Name; WORD Code; } Keys[] = { NAMED_KEYS(KEY_ENTRY) };
#undef KEY_ENTRY
    *Key = 0;
    for (ULONG Index = 0; Index < ARRAYSIZE(Keys); ++Index)
    {
        if (_wcsicmp(Name, Keys[Index].Name) == 0)
        {
            *Key = Keys[Index].Code;
            return S_OK;
        }
    }
    WCHAR First = Str_UpperCharW(Name[0]);
    if (*Name != UNICODE_NULL && Name[1] == UNICODE_NULL &&
        ((First >= L'A' && First <= L'Z') || (First >= L'0' && First <= L'9')))
    {
        *Key = First;
        return S_OK;
    }
    for (ULONG Index = 1; Index <= 24; ++Index)
    {
        WCHAR Function[4];
        Str_PrintfExW(Function, ARRAYSIZE(Function), L"F%lu", Index);
        if (_wcsicmp(Name, Function) == 0)
        {
            *Key = (WORD)(VK_F1 + Index - 1);
            return S_OK;
        }
    }
    return CuaFail(Command, E_INVALIDARG, L"Unknown key name; use CUA Text for literal text.");
}

HRESULT
CuaParseKeys(
    _Inout_ CUA_COMMAND* Command,
    _Out_writes_(CUA_MAX_KEYS) WORD* Keys)
{
    const CUA_PARAMETERS* Parameters = &Command->Request->Parameters;
    HRESULT Hr;
    RtlZeroMemory(Keys, CUA_MAX_KEYS * sizeof(*Keys));
    if (Parameters->KeyCount == 0 || Parameters->KeyCount > CUA_MAX_KEYS)
    {
        return CuaFail(Command, E_INVALIDARG, L"Supply a chord of 1..8 unique key names.");
    }
    for (ULONG Index = 0; Index < Parameters->KeyCount; ++Index)
    {
        Hr = CuaKeyCode(Command, _Inline_WindowsGetStringRawBuffer(Parameters->Keys[Index], NULL), &Keys[Index]);
        if (FAILED(Hr))
        {
            goto Exit;
        }
        for (ULONG Previous = 0; Previous < Index; ++Previous)
        {
            if (Keys[Previous] == Keys[Index])
            {
                return CuaFail(Command, E_INVALIDARG, L"A chord cannot contain duplicate keys.");
            }
        }
    }
    Hr = S_OK;
Exit:
    return Hr;
}

HRESULT
CuaPressKeys(
    _Inout_ CUA_COMMAND* Command,
    _In_reads_(Count) const WORD* Keys,
    _In_ ULONG Count)
{
    INPUT Inputs[CUA_MAX_KEYS * 2] = { 0 };
    if (Count == 0 || Count > CUA_MAX_KEYS)
    {
        return E_INVALIDARG;
    }
    for (ULONG Index = 0; Index < Count; ++Index)
    {
        WORD Key = Keys[Index];
        if (GetAsyncKeyState(Key) < 0)
        {
            return CuaFail(Command, E_FAIL, L"A requested key is already held; release it before sending keys.");
        }
        Inputs[Index].type = INPUT_KEYBOARD;
        Inputs[Index].ki.wVk = Key;
        if (Key == VK_LWIN || Key == VK_RWIN || (Key >= VK_PRIOR && Key <= VK_DOWN) || Key == VK_INSERT ||
            Key == VK_DELETE)
        {
            Inputs[Index].ki.dwFlags = KEYEVENTF_EXTENDEDKEY;
        }
    }
    for (ULONG Index = 0; Index < Count; ++Index)
    {
        Inputs[Count + Index] = Inputs[Count - Index - 1];
        Inputs[Count + Index].ki.dwFlags |= KEYEVENTF_KEYUP;
    }
    return CuaSend(Command, Inputs, Count * 2);
}
