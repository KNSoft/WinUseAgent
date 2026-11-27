#include "pch.h"
#include "../CUA/Server.h"
#include <shlobj.h>
#include <knownfolders.h>
#include <shlguid.h>
#include <propkey.h>

// Check the actual primary token, including UIAccess on Workers. Never run an application with the Worker token
// merely because obtaining an ordinary token failed.
static
HRESULT
Ordinary(
    _In_ HANDLE Token,
    _Out_ LOGICAL* Safe)
{
    HANDLE Check = NULL;
    PTOKEN_MANDATORY_LABEL Label = NULL;
    ULONG Ui, Size;
    NTSTATUS Status = NtQueryInformationToken(Token, TokenUIAccess, &Ui, sizeof(Ui), &Size);
    *Safe = FALSE;
    if (NT_SUCCESS(Status))
    {
        Status = PS_GetTokenInfo(Token, TokenIntegrityLevel, (void**)&Label);
    }
    if (NT_SUCCESS(Status))
    {
        Status = PS_DuplicateToken(Token, TokenImpersonation, &Check);
    }
    if (NT_SUCCESS(Status))
    {
        Status = PS_IsAdminToken(Check);
        if (Status == STATUS_NOT_ALL_ASSIGNED || Status == STATUS_ACCESS_DENIED)
        {
            *Safe = Ui == 0 && *RtlSubAuthoritySid(Label->Label.Sid, *RtlSubAuthorityCountSid(Label->Label.Sid) - 1) <=
                                   SECURITY_MANDATORY_MEDIUM_RID;
            Status = STATUS_SUCCESS;
        }
        NtClose(Check);
    }
    Mem_Free(Label);
    return Err_NtStatusToHr(Status);
}

static
HRESULT
LaunchToken(
    _Out_ HANDLE* Token)
{
    HANDLE Own = NULL;
    TOKEN_LINKED_TOKEN Linked = {0};
    TOKEN_ELEVATION_TYPE Type;
    SID Medium = SID_ML_MEDIUM;
    TOKEN_MANDATORY_LABEL Label = {{&Medium, SE_GROUP_INTEGRITY}};
    ULONG Size, Ui = 0;
    LOGICAL Safe;
    HRESULT Hr;
    *Token = NULL;
    Hr = Err_NtStatusToHr(NtOpenProcessToken(NtCurrentProcess(), TOKEN_QUERY | TOKEN_DUPLICATE, &Own));
    if (FAILED(Hr))
    {
        return Hr;
    }
    Hr = Ordinary(Own, &Safe);
    if (FAILED(Hr) || Safe)
    {
        goto Exit;
    }
    Hr = Err_NtStatusToHr(NtQueryInformationToken(Own, TokenElevationType, &Type, sizeof(Type), &Size));
    if (FAILED(Hr))
    {
        goto Exit;
    }
    if (Type == TokenElevationTypeFull)
    {
        Hr = Err_NtStatusToHr(NtQueryInformationToken(Own, TokenLinkedToken, &Linked, sizeof(Linked), &Size));
        if (SUCCEEDED(Hr))
        {
            Hr = Err_NtStatusToHr(PS_DuplicateToken(Linked.LinkedToken, TokenPrimary, Token));
        }
    } else
    {
        // Includes Sandbox logons with UAC disabled and no split token.
        Hr = Err_NtStatusToHr(PS_CreateRestrictedToken(FALSE, TRUE, Token));
    }
    if (SUCCEEDED(Hr))
    {
        ULONG CurrentUi;
        Hr = Err_NtStatusToHr(NtQueryInformationToken(*Token, TokenUIAccess, &CurrentUi, sizeof(CurrentUi), &Size));
        if (SUCCEEDED(Hr) && CurrentUi != 0)
        {
            Hr = Err_NtStatusToHr(NtSetInformationToken(*Token, TokenUIAccess, &Ui, sizeof(Ui)));
        }
        if (SUCCEEDED(Hr))
        {
            Hr = Err_NtStatusToHr(NtSetInformationToken(*Token, TokenIntegrityLevel, &Label, sizeof(Label)));
        }
        if (SUCCEEDED(Hr))
        {
            Hr = Ordinary(*Token, &Safe);
            if (SUCCEEDED(Hr) && Safe == FALSE)
            {
                Hr = E_ACCESSDENIED;
            }
        }
    }
Exit:
    if (Linked.LinkedToken != NULL)
    {
        NtClose(Linked.LinkedToken);
    }
    NtClose(Own);
    return Hr;
}

static
HRESULT
OpenItem(
    _In_ IShellItem* Item,
    _Out_ DWORD* Pid)
{
    IShellItem2* Properties = NULL;
    IApplicationActivationManager* Activate = NULL;
    PWSTR Target = NULL, Arguments = NULL, AppId = NULL, Line = NULL;
    PROCESS_INFORMATION Started = {0};
    HRESULT Hr = Item->lpVtbl->QueryInterface(Item, &IID_IShellItem2, (void**)&Properties);
    if (FAILED(Hr))
    {
        goto Exit;
    }
    Properties->lpVtbl->GetString(Properties, &PKEY_Link_TargetParsingPath, &Target);
    PCWSTR Ext = Target != NULL ? wcsrchr(Target, L'.') : NULL;
    if (Ext != NULL && Str_EqualIW(Ext, L".exe") && RtlDetermineDosPathNameType_U(Target) == RtlPathTypeDriveAbsolute)
    {
        Properties->lpVtbl->GetString(Properties, &PKEY_Link_Arguments, &Arguments);
        Hr = Err_NtStatusToHr(BuildCommandLineWithProgram(Target, Arguments, &Line));
        if (SUCCEEDED(Hr))
        {
            Hr = HRESULT_FROM_WIN32(PS_CreateProcess(NULL, Target, Line, FALSE, 0, NULL, NULL, &Started));
            if (SUCCEEDED(Hr))
            {
                *Pid = Started.dwProcessId;
                NtClose(Started.hThread);
                NtClose(Started.hProcess);
            }
        }
    } else if (SUCCEEDED(Properties->lpVtbl->GetString(Properties, &PKEY_AppUserModel_ID, &AppId)) && AppId != NULL &&
               wcschr(AppId, L'!') != NULL)
    {
        Hr = CoCreateInstance(&CLSID_ApplicationActivationManager, NULL, CLSCTX_LOCAL_SERVER,
                              &IID_IApplicationActivationManager, (void**)&Activate);
        if (SUCCEEDED(Hr))
        {
            Hr = Activate->lpVtbl->ActivateApplication(Activate, AppId, NULL, AO_NOERRORUI, Pid);
        }
    } else if (Target != NULL && wcsncmp(Target, L"::{", 3) == 0)
    {
        // Registered shell objects (e.g. Explorer or Control Panel) may reuse a window without returning a PID.
        Hr = HRESULT_FROM_WIN32(Shell_Exec(Target, NULL, L"open", SW_SHOWNORMAL, NULL));
    } else
    {
        Hr = HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
    }
Exit:
    if (Line != NULL)
    {
        PS_FreeCommandLineBuffer(Line);
    }
    CoTaskMemFree(AppId);
    CoTaskMemFree(Target);
    CoTaskMemFree(Arguments);
    if (Activate != NULL)
    {
        Activate->lpVtbl->Release(Activate);
    }
    if (Properties != NULL)
    {
        Properties->lpVtbl->Release(Properties);
    }
    return Hr;
}

// Enumerate AppsFolder to get localized Win32 and packaged application names. Name activation is done only
// inside the verified ordinary-user helper. Never synthesize a command from a display name.
static
HRESULT
Catalog(
    _In_ PCWSTR Name,
    _Inout_opt_ CUA_COMMAND* Command,
    _Out_opt_ DWORD* Pid)
{
    IShellItem *Folder = NULL, *Item = NULL, *Match = NULL;
    IEnumShellItems* Items = NULL;
    IJsonVector* List = NULL;
    IJsonValue* Value = NULL;
    PWSTR Display = NULL;
    ULONG Count = 0;
    HRESULT Hr = SHGetKnownFolderItem(&FOLDERID_AppsFolder, KF_FLAG_DEFAULT, NULL, &IID_IShellItem, (void**)&Folder);
    if (FAILED(Hr))
    {
        goto Exit;
    }
    Hr = Folder->lpVtbl->BindToHandler(Folder, NULL, &BHID_EnumItems, &IID_IEnumShellItems, (void**)&Items);
    if (FAILED(Hr))
    {
        goto Exit;
    }
    if (Command != NULL)
    {
        Hr = Data_JsonCreateArray(&List);
        if (FAILED(Hr))
        {
            goto Exit;
        }
    }
    while ((Hr = Items->lpVtbl->Next(Items, 1, &Item, NULL)) == S_OK)
    {
        Hr = Item->lpVtbl->GetDisplayName(Item, SIGDN_NORMALDISPLAY, &Display);
        if (FAILED(Hr))
        {
            goto Exit;
        }
        if (Command == NULL && Str_EqualIW(Display, Name))
        {
            if (Match != NULL)
            {
                Hr = HRESULT_FROM_WIN32(ERROR_DUP_NAME);
                goto Exit;
            }
            Item->lpVtbl->AddRef(Item);
            Match = Item;
        } else if (Command != NULL && (*Name == 0 || Str_StrIW(Display, Name) != NULL))
        {
            HSTRING_HEADER Header;
            HSTRING Text;
            if (++Count > 512)
            {
                Hr = HRESULT_FROM_WIN32(ERROR_MORE_DATA);
                goto Exit;
            }
            Hr = _Inline_WindowsCreateStringReference(Display, (UINT32)wcslen(Display), &Header, &Text);
            if (SUCCEEDED(Hr))
            {
                Hr = Command->Factory->lpVtbl->CreateStringValue(Command->Factory, Text, &Value);
            }
            if (SUCCEEDED(Hr))
            {
                Hr = List->lpVtbl->Append(List, Value);
            }
            if (FAILED(Hr))
            {
                goto Exit;
            }
            Value->lpVtbl->Release(Value);
            Value = NULL;
        }
        CoTaskMemFree(Display);
        Display = NULL;
        Item->lpVtbl->Release(Item);
        Item = NULL;
    }
    if (FAILED(Hr))
    {
        goto Exit;
    }
    if (List != NULL)
    {
        Hr = List->lpVtbl->QueryInterface(List, &IID_IJsonValue, (void**)&Command->Result);
    } else if (Match == NULL)
    {
        Hr = HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    } else
    {
        Hr = OpenItem(Match, Pid);
    }
Exit:
    CoTaskMemFree(Display);
    if (Value != NULL)
    {
        Value->lpVtbl->Release(Value);
    }
    if (List != NULL)
    {
        List->lpVtbl->Release(List);
    }
    if (Match != NULL)
    {
        Match->lpVtbl->Release(Match);
    }
    if (Item != NULL)
    {
        Item->lpVtbl->Release(Item);
    }
    if (Items != NULL)
    {
        Items->lpVtbl->Release(Items);
    }
    if (Folder != NULL)
    {
        Folder->lpVtbl->Release(Folder);
    }
    return Hr;
}

int
CuaOpenApp(
    _In_ PCWSTR Name)
{
    HANDLE Own = NULL;
    LOGICAL Safe;
    DWORD Pid = 0;
    HRESULT Hr = Err_NtStatusToHr(NtOpenProcessToken(NtCurrentProcess(), TOKEN_QUERY | TOKEN_DUPLICATE, &Own));
    if (SUCCEEDED(Hr))
    {
        Hr = Ordinary(Own, &Safe);
        NtClose(Own);
        if (SUCCEEDED(Hr) && !Safe)
        {
            Hr = E_ACCESSDENIED;
        }
    }
    if (SUCCEEDED(Hr))
    {
        Hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
        if (SUCCEEDED(Hr))
        {
            Hr = Catalog(Name, NULL, &Pid);
            CoUninitialize();
        }
    }
    return FAILED(Hr) ? Hr : (int)Pid;
}

HRESULT
CuaApp(
    _Inout_ CUA_COMMAND* Command)
{
    CUA_PARAMETERS* Args = &Command->Request->Parameters;
    PCWSTR Name = CuaString(Args, CuaParamName, NULL), Program = CuaString(Args, CuaParamProgram, L"");
    PCWSTR Disposition = L"activation_submitted";
    HANDLE Token = NULL;
    PROCESS_INFORMATION Started = {0};
    STARTUPINFOW Startup = {sizeof(Startup)};
    PWSTR Line = NULL;
    DWORD Pid = 0;
    ULONG WindowCount = 0;
    HWND* Before = NULL;
    LARGE_INTEGER Begin;
    IJsonObject* Result = NULL;
    HRESULT Hr;
    if (Command->Request->Method == CuaMethodAppList)
    {
        Hr = Catalog(CuaString(Args, CuaParamNameContains, L""), Command, NULL);
        return Hr == HRESULT_FROM_WIN32(ERROR_MORE_DATA)
                   ? CuaFail(Command, Hr, L"More than 512 applications match; narrow NameContains.")
                   : Hr;
    }
    if (Name != NULL)
    {
        Program = NtCurrentPeb()->ProcessParameters->ImagePathName.Buffer;
        PCWSTR Argv[] = {Program, L"CUA", L"OpenApp", Name};
        Hr = Err_NtStatusToHr(PS_ArgvToCommandLineW(ARRAYSIZE(Argv), Argv, &Line));
    } else
    {
        Hr = Err_NtStatusToHr(BuildCommandLineWithProgram(Program, CuaString(Args, CuaParamArguments, NULL), &Line));
    }
    if (FAILED(Hr))
    {
        goto Exit;
    }
    Hr = LaunchToken(&Token);
    if (FAILED(Hr))
    {
        CuaFail(Command, Hr, L"An ordinary user token was unavailable. App Launch did not submit the application.");
        goto Exit;
    }
    // A newly launched process need not own a new window (single-instance activation).
    CuaWindowList(&Before, &WindowCount);
    Hr = CuaInputDesktop(Command);
    if (FAILED(Hr))
    {
        goto Exit;
    }
    Startup.lpDesktop = L"winsta0\\default";
    NtQuerySystemTime(&Begin);
    Hr = CuaControlPulse(Command->InputGeneration);
    if (FAILED(Hr))
    {
        goto Exit;
    }
    Hr = HRESULT_FROM_WIN32(PS_CreateProcess(Token, Program, Line, FALSE, 0, NULL, &Startup, &Started));
    if (FAILED(Hr))
    {
        goto Exit;
    }
    if (Name != NULL)
    {
        NTSTATUS Wait = PS_WaitForObject(Started.hProcess, 10000);
        PROCESS_BASIC_INFORMATION Basic;
        if (Wait != STATUS_WAIT_0)
        {
            NtTerminateProcess(Started.hProcess, STATUS_CANCELLED);
            Hr = CuaFail(Command, HRESULT_FROM_WIN32(ERROR_TIMEOUT),
                         L"Activation unconfirmed; inspect before retrying.");
            goto Exit;
        }
        Hr = Err_NtStatusToHr(
            NtQueryInformationProcess(Started.hProcess, ProcessBasicInformation, &Basic, sizeof(Basic), NULL));
        if (FAILED(Hr))
        {
            goto Exit;
        }
        NTSTATUS Code = Basic.ExitStatus;
        if (FAILED((HRESULT)Code))
        {
            Hr = CuaFail(Command, Code,
                         Code == HRESULT_FROM_WIN32(ERROR_DUP_NAME)
                             ? L"App name is ambiguous; specify its absolute executable path."
                             : L"Unable to open this registered name. Use App List to check available applications.");
            goto Exit;
        }
        Pid = (DWORD)Code;
        HANDLE Process = NULL;
        KERNEL_USER_TIMES Times;
        if (Pid != 0 && NT_SUCCESS(PS_OpenProcess(&Process, PROCESS_QUERY_LIMITED_INFORMATION, Pid)))
        {
            if (NT_SUCCESS(NtQueryInformationProcess(Process, ProcessTimes, &Times, sizeof(Times), NULL)))
            {
                Disposition = Times.CreateTime.QuadPart < Begin.QuadPart ? L"existing_process" : L"new_process";
            }
            NtClose(Process);
        }
    } else
    {
        Pid = Started.dwProcessId;
        Disposition = L"new_process";
    }
    Hr = Data_JsonCreateObject(&Result);
    if (SUCCEEDED(Hr))
    {
        Hr =
            Data_JsonObjectSetString(Command->Factory, Result, L"disposition", Disposition, (ULONG)wcslen(Disposition));
    }
    if (SUCCEEDED(Hr) && Pid != 0)
    {
        Hr = Data_JsonObjectSetNumber(Command->Factory, Result, L"pid", Pid);
    }
    if (SUCCEEDED(Hr) && Pid != 0 && Before != NULL)
    {
        HWND Foreground = NtUserGetForegroundWindow();
        DWORD Owner = 0;
        if (Foreground != NULL && GetWindowThreadProcessId(Foreground, &Owner) != 0 && Owner == Pid)
        {
            LOGICAL Existing = FALSE;
            for (ULONG Index = 0; Index < WindowCount; ++Index)
            {
                if (Before[Index] == Foreground)
                {
                    Existing = TRUE;
                    break;
                }
            }
            Hr = CuaSetWindowHandle(Command->Factory, Result, L"window_handle", Foreground);
            if (SUCCEEDED(Hr))
            {
                Hr = Data_JsonObjectSetBoolean(Command->Factory, Result, L"window_preexisting", Existing);
            }
        }
    }
    if (SUCCEEDED(Hr))
    {
        Hr = Result->lpVtbl->QueryInterface(Result, &IID_IJsonValue, (void**)&Command->Result);
    }
Exit:
    Mem_Free(Before);
    if (Result != NULL)
    {
        Result->lpVtbl->Release(Result);
    }
    if (Started.hThread != NULL)
    {
        NtClose(Started.hThread);
    }
    if (Started.hProcess != NULL)
    {
        NtClose(Started.hProcess);
    }
    if (Line != NULL)
    {
        PS_FreeCommandLineBuffer(Line);
    }
    if (Token != NULL)
    {
        NtClose(Token);
    }
    return Hr;
}
