#include "pch.h"
#include "Sandbox.h"
#include "Cli.h"
#include "Transport.h"
#include "RpcClient.g.h"
#include <shlobj.h>
#include <knownfolders.h>
#include <pathcch.h>

#pragma comment(lib, "pathcch.lib")

#define GUEST_IN L"C:\\WuaIn\\"
#define GUEST_OUT L"C:\\WuaOut\\"
#define STAGED_STUB L"WUA-Host.exe"
#define GUEST_STUB GUEST_IN STAGED_STUB
#define GUEST_SLOT_CCH (ARRAYSIZE(GUEST_OUT L".json") + CUA_GUID_CCH)
#define SYNC_FILE (FILE_NON_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT)
#define WSB_TRY(Call)           \
    do                          \
    {                           \
        Hr = (Call);            \
        if (FAILED(Hr))         \
        {                       \
            goto Exit;          \
        }                       \
    } while (0)

typedef struct _SANDBOX_RECORD
{
    GUID Id;
    DWORD Ready;
} SANDBOX_RECORD;

typedef struct _SANDBOX
{
    HANDLE Owner;
    SANDBOX_RECORD Record;
    WCHAR Id[CUA_GUID_CCH];
    PCWSTR Local;
    PWSTR Wsb, Input, Output, Exe, Core;
} SANDBOX;

// wsb.exe returns its own exit status. In particular, successful "exec" does not mean the guest action succeeded.
static
HRESULT
Wsb(
    _In_ const SANDBOX* Box,
    _In_reads_(Count) PCWSTR* Argv,
    _In_ ULONG Count,
    _In_ DWORD TimeoutMs,
    _In_opt_ HANDLE Output)
{
    STARTUPINFOEXW Startup = { sizeof(STARTUPINFOW) };
    PROCESS_INFORMATION Process;
    PROCESS_BASIC_INFORMATION Basic;
    NTSTATUS Status;
    PWSTR Line = NULL;
    HANDLE Inherited = NULL;
    SIZE_T AttributeSize = 0;
    LOGICAL Initialized = FALSE;
    HRESULT Hr;
    Argv[0] = Box->Wsb;
    Status = PS_ArgvToCommandLineW(Count, Argv, &Line);
    if (!NT_SUCCESS(Status))
    {
        return Err_NtStatusToHr(Status);
    }
    Startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    if (Output != NULL)
    {
        WSB_TRY(Err_NtStatusToHr(NtDuplicateObject(NtCurrentProcess(), Output, NtCurrentProcess(), &Inherited,
                                                   0, OBJ_INHERIT, DUPLICATE_SAME_ACCESS)));
        Startup.StartupInfo.hStdOutput = Inherited;
        Startup.StartupInfo.cb = sizeof(Startup);
        InitializeProcThreadAttributeList(NULL, 1, 0, &AttributeSize);
        Startup.lpAttributeList = (LPPROC_THREAD_ATTRIBUTE_LIST)Mem_Alloc(AttributeSize);
        if (Startup.lpAttributeList == NULL)
        {
            Hr = E_OUTOFMEMORY;
            goto Exit;
        }
        Initialized = InitializeProcThreadAttributeList(Startup.lpAttributeList, 1, 0, &AttributeSize);
        if (Initialized == FALSE || UpdateProcThreadAttribute(Startup.lpAttributeList, 0,
            PROC_THREAD_ATTRIBUTE_HANDLE_LIST, &Inherited, sizeof(Inherited), NULL, NULL) == FALSE)
        {
            Hr = HRESULT_FROM_WIN32(Err_GetLastError());
            goto Exit;
        }
    }
    Hr = HRESULT_FROM_WIN32(PS_CreateProcess(NULL, Box->Wsb, Line, Output != NULL,
        CREATE_NO_WINDOW | (Output != NULL ? EXTENDED_STARTUPINFO_PRESENT : 0), NULL, &Startup.StartupInfo, &Process));
    if (FAILED(Hr))
    {
        goto Exit;
    }
    NtClose(Process.hThread);
    Status = PS_WaitForObject(Process.hProcess, TimeoutMs);
    if (Status == STATUS_WAIT_0)
    {
        Status = NtQueryInformationProcess(Process.hProcess, ProcessBasicInformation, &Basic, sizeof(Basic), NULL);
        Hr = NT_SUCCESS(Status) ? HRESULT_FROM_WIN32(Basic.ExitStatus) : Err_NtStatusToHr(Status);
    } else
    {
        // Ending the CLI wait cannot undo an already submitted WSB operation.
        NtTerminateProcess(Process.hProcess, STATUS_CANCELLED);
        Hr = Status == STATUS_TIMEOUT ? HRESULT_FROM_WIN32(ERROR_TIMEOUT) : Err_NtStatusToHr(Status);
    }
    NtClose(Process.hProcess);
Exit:
    if (Initialized != FALSE)
    {
        DeleteProcThreadAttributeList(Startup.lpAttributeList);
    }
    Mem_Free(Startup.lpAttributeList);
    if (Inherited != NULL)
    {
        NtClose(Inherited);
    }
    PS_FreeCommandLineBuffer(Line);
    return Hr;
}

static
HRESULT
WriteRecord(
    _In_ const SANDBOX* Box)
{
    LARGE_INTEGER Offset = { 0 };
    ULONG Written;
    NTSTATUS Status = IO_WriteFile(Box->Owner, &Offset, (PVOID)&Box->Record, sizeof(Box->Record), &Written);
    return !NT_SUCCESS(Status) ? Err_NtStatusToHr(Status) :
        Written == sizeof(Box->Record) ? S_OK : HRESULT_FROM_WIN32(ERROR_WRITE_FAULT);
}

static
HRESULT
StagePaths(
    _Inout_ SANDBOX* Box)
{
    WCHAR Name[80];
    RPC_WSTR Id = NULL;
    HRESULT Hr = HRESULT_FROM_WIN32(UuidToStringW(&Box->Record.Id, &Id));
    if (FAILED(Hr))
    {
        return Hr;
    }
    Str_CopyW(Box->Id, Id);
    RpcStringFreeW(&Id);
    Str_PrintfW(Name, L"WUA.Sandbox.%ls.in", Box->Id);
    WSB_TRY(PathAllocCombine(Box->Local, Name, PATHCCH_ALLOW_LONG_PATHS, &Box->Input));
    Str_PrintfW(Name, L"WUA.Sandbox.%ls.out", Box->Id);
    WSB_TRY(PathAllocCombine(Box->Local, Name, PATHCCH_ALLOW_LONG_PATHS, &Box->Output));
    WSB_TRY(PathAllocCombine(Box->Input, STAGED_STUB, PATHCCH_ALLOW_LONG_PATHS, &Box->Exe));
    Hr = PathAllocCombine(Box->Input, L"WUA-Core.dll", PATHCCH_ALLOW_LONG_PATHS, &Box->Core);
Exit:
    return Hr;
}

static
VOID
FreeStage(
    _Inout_ SANDBOX* Box,
    _In_ LOGICAL Remove)
{
    if (Remove != FALSE)
    {
        // Never recursively traverse content supplied by the guest.
        IO_DeleteWin32File(Box->Exe);
        IO_DeleteWin32File(Box->Core);
        RemoveDirectoryW(Box->Input);
        RemoveDirectoryW(Box->Output);
    }
    LocalFree(Box->Exe);
    LocalFree(Box->Core);
    LocalFree(Box->Input);
    LocalFree(Box->Output);
    Box->Exe = Box->Core = Box->Input = Box->Output = NULL;
}

static
HRESULT
CopyGuestImage(
    _In_ HANDLE Image,
    _In_ PCWSTR Path)
{
    static const BYTE Signature[] = { 0x89, 'P', 'N', 'G', 13, 10, 26, 10 };
    IO_FILE_MAP Map;
    HANDLE File;
    ULONG Written;
    NTSTATUS Status = IO_MapReadOnlyFile(Image, &Map);
    if (!NT_SUCCESS(Status))
    {
        return Err_NtStatusToHr(Status);
    }
    HRESULT Hr = HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
    if (Map.FileSize >= sizeof(Signature) && Map.FileSize <= 128 * 1024 * 1024 &&
        RtlEqualMemory(Map.BaseAddress, Signature, sizeof(Signature)) != FALSE)
    {
        Status = IO_CreateWin32File(&File, Path, FILE_WRITE_DATA | SYNCHRONIZE, FILE_SHARE_READ,
                                    FILE_OVERWRITE_IF, SYNC_FILE);
        if (NT_SUCCESS(Status))
        {
            Status = IO_WriteFile(File, NULL, Map.BaseAddress, (ULONG)Map.FileSize, &Written);
            NtClose(File);
            if (NT_SUCCESS(Status) && Written != Map.FileSize)
            {
                Status = STATUS_DEVICE_DATA_ERROR;
            }
        }
        Hr = Err_NtStatusToHr(Status);
    }
    IO_UnmapFile(&Map);
    return Hr;
}

static
HRESULT
DeliverImage(
    _In_ HANDLE Image,
    _In_ PCWSTR Path,
    _In_ CUA_METHOD Method,
    _Inout_ IJsonValue** Reply)
{
    HSTRING_HEADER Header;
    HSTRING Name;
    IJsonObject *Envelope = NULL, *Result = NULL;
    IJsonValue *Value = NULL, *ImageError = NULL;
    ULONGLONG Size;
    CUA_ERROR Error = { 0 };
    HRESULT Hr;
    WSB_TRY(_Inline_WindowsCreateStringReference(L"result", 6, &Header, &Name));
    WSB_TRY((*Reply)->lpVtbl->GetObject(*Reply, &Envelope));
    if (FAILED(Envelope->lpVtbl->GetNamedObject(Envelope, Name, &Result)))
    {
        goto Exit; // The guest rejected the command before it could observe.
    }
    WSB_TRY(_Inline_WindowsCreateStringReference(L"image_error", 11, &Header, &Name));
    if (SUCCEEDED(Result->lpVtbl->GetNamedValue(Result, Name, &Value)))
    {
        goto Exit; // Keep the actual guest capture error.
    }
    Error.Status = Err_NtStatusToHr(IO_GetFileSize(Image, &Size));
    if (SUCCEEDED(Error.Status) && Size == 0)
    {
        WSB_TRY(_Inline_WindowsCreateStringReference(L"observation_error", 17, &Header, &Name));
        if (WuaReplyOk(*Reply) == FALSE || SUCCEEDED(Result->lpVtbl->GetNamedValue(Result, Name, &Value)))
        {
            goto Exit;
        }
        Error.Status = HRESULT_FROM_WIN32(ERROR_NO_DATA);
    }
    if (SUCCEEDED(Error.Status))
    {
        Error.Status = Size > 128 * 1024 * 1024 ? HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE) : CopyGuestImage(Image, Path);
    }
    if (FAILED(Error.Status))
    {
        Str_CopyW(Error.Message, L"The sandbox PNG could not be saved to the caller's OutFile.");
        WSB_TRY(CuaBuildReply(NULL, &Error, &ImageError));
        WSB_TRY(Data_JsonObjectSetValue(Result, L"image_error", ImageError));
        if (Method == CuaMethodInspect && WuaReplyOk(*Reply))
        {
            WSB_TRY(Result->lpVtbl->QueryInterface(Result, &IID_IJsonValue, (PVOID*)&Value));
            (*Reply)->lpVtbl->Release(*Reply);
            *Reply = NULL;
            Hr = CuaBuildReply(Value, &Error, Reply);
        }
    }
Exit:
    if (ImageError != NULL)
    {
        ImageError->lpVtbl->Release(ImageError);
    }
    if (Value != NULL)
    {
        Value->lpVtbl->Release(Value);
    }
    if (Result != NULL)
    {
        Result->lpVtbl->Release(Result);
    }
    if (Envelope != NULL)
    {
        Envelope->lpVtbl->Release(Envelope);
    }
    return Hr;
}

// Precreate each slot and hold its handle. Never follow a guest-supplied reply path, even when saving OutFile.
static
HRESULT
OpenSlot(
    _In_ PCWSTR Directory,
    _In_ PCWSTR Id,
    _In_ PCWSTR Extension,
    _In_ ACCESS_MASK Access,
    _Out_ PHANDLE File)
{
    WCHAR Name[CUA_GUID_CCH + 8];
    PWSTR Path = NULL;
    Str_PrintfW(Name, L"%ls.%ls", Id, Extension);
    HRESULT Hr = PathAllocCombine(Directory, Name, PATHCCH_ALLOW_LONG_PATHS, &Path);
    if (SUCCEEDED(Hr))
    {
        Hr = Err_NtStatusToHr(IO_CreateWin32File(File, Path, Access | DELETE | SYNCHRONIZE,
            FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_CREATE, SYNC_FILE | FILE_DELETE_ON_CLOSE | FILE_OPEN_REPARSE_POINT));
        LocalFree(Path);
    }
    return Hr;
}

static
HRESULT
ReadJsonSlot(
    _In_ HANDLE File,
    _In_ ULONG Limit,
    _Outptr_ IJsonValue** Value)
{
    // Read a bounded snapshot from the original handle; the guest can continue to modify a mapped file.
    LARGE_INTEGER Start = { 0 };
    ULONGLONG Size;
    ULONG Read;
    PSTR Bytes = NULL;
    HRESULT Hr;
    *Value = NULL;
    WSB_TRY(Err_NtStatusToHr(IO_GetFileSize(File, &Size)));
    if (Size == 0 || Size > Limit)
    {
        return HRESULT_FROM_WIN32(Size == 0 ? ERROR_NO_DATA : ERROR_FILE_TOO_LARGE);
    }
    Bytes = (PSTR)Mem_Alloc((SIZE_T)Size);
    if (Bytes == NULL)
    {
        return E_OUTOFMEMORY;
    }
    WSB_TRY(Err_NtStatusToHr(IO_ReadFile(File, &Start, Bytes, (ULONG)Size, &Read)));
    Hr = Read == Size ? Data_JsonParseUtf8(Bytes, Read, Value) : HRESULT_FROM_WIN32(ERROR_READ_FAULT);
Exit:
    Mem_Free(Bytes);
    return Hr;
}

static
HRESULT
Exchange(
    _In_ const SANDBOX* Box,
    _In_ const CUA_REQUEST* Request,
    _In_ DWORD TimeoutMs,
    _Outptr_ IJsonValue** Reply)
{
    WCHAR Id[CUA_GUID_CCH], Command[ARRAYSIZE(GUEST_STUB L" CUA SandboxCall ") + CUA_GUID_CCH];
    WCHAR GuestPng[GUEST_SLOT_CCH];
    PCWSTR Args[] = { NULL, L"exec", L"--id", Box->Id, L"-r", L"ExistingLogin", L"-c", Command, L"--raw" };
    HANDLE Slots[3] = { NULL };
    CUA_REQUEST Guest = *Request; // Borrow parameters; replace only the guest output path.
    HSTRING_HEADER Header;
    IJsonValue* Wire = NULL;
    HRESULT Hr;
    *Reply = NULL;
    WSB_TRY(CuaNewId(Id));
    WSB_TRY(OpenSlot(Box->Input, Id, L"json", FILE_WRITE_DATA, &Slots[0]));
    WSB_TRY(OpenSlot(Box->Output, Id, L"json", FILE_GENERIC_READ, &Slots[1]));
    if (CuaHas(&Guest.Parameters, CuaParamOutFile))
    {
        WSB_TRY(OpenSlot(Box->Output, Id, L"png", FILE_GENERIC_READ, &Slots[2]));
        ULONG Length = Str_PrintfW(GuestPng, GUEST_OUT L"%ls.png", Id);
        WSB_TRY(_Inline_WindowsCreateStringReference(GuestPng, Length, &Header,
            &Guest.Parameters.Values[CuaParamOutFile].String));
    }
    WSB_TRY(CuaBuildRequest(&Guest, &Wire));
    WSB_TRY(Util_WriteJson(Wire, Slots[0]));
    Str_PrintfW(Command, GUEST_STUB L" CUA SandboxCall %ls", Id);
    WSB_TRY(Wsb(Box, Args, ARRAYSIZE(Args), TimeoutMs, NULL));
    WSB_TRY(ReadJsonSlot(Slots[1], CUA_RPC_MAX_REPLY_BYTES, Reply));
    if (Slots[2] != NULL)
    {
        Hr = DeliverImage(Slots[2], CuaString(&Request->Parameters, CuaParamOutFile, L""), Request->Method, Reply);
    }
Exit:
    if (Wire != NULL)
    {
        Wire->lpVtbl->Release(Wire);
    }
    for (ULONG Index = 0; Index < ARRAYSIZE(Slots); ++Index)
    {
        if (Slots[Index] != NULL)
        {
            NtClose(Slots[Index]);
        }
    }
    if (FAILED(Hr) && *Reply != NULL)
    {
        (*Reply)->lpVtbl->Release(*Reply);
        *Reply = NULL;
    }
    return Hr;
}

int
CuaSandboxGuest(
    _In_ PCWSTR CallId)
{
    UUID Guid;
    WCHAR Input[GUEST_SLOT_CCH], Output[GUEST_SLOT_CCH];
    HANDLE File;
    PBYTE Request = NULL, Reply = NULL;
    ULONG Length, ReplySize, Written;
    HRESULT Hr;
    if (UuidFromStringW((RPC_WSTR)CallId, &Guid) != RPC_S_OK || wcslen(CallId) != CUA_GUID_CCH - 1)
    {
        return E_INVALIDARG;
    }
    Str_PrintfW(Input, GUEST_IN L"%ls.json", CallId);
    Str_PrintfW(Output, GUEST_OUT L"%ls.json", CallId);
    WSB_TRY(Err_NtStatusToHr(IO_ReadWin32FileToBuffer(Input, (PVOID*)&Request, &Length)));
    WSB_TRY(CuaCallServerRaw(NtCurrentPeb()->SessionId, Request, Length, 30000, &Reply, &ReplySize, NULL));
    WSB_TRY(Err_NtStatusToHr(IO_OpenWin32File(&File, Output, FILE_WRITE_DATA | SYNCHRONIZE,
                                             FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE)));
    Hr = Err_NtStatusToHr(IO_WriteFile(File, NULL, Reply, ReplySize, &Written));
    NtClose(File);
    if (SUCCEEDED(Hr) && Written != ReplySize)
    {
        Hr = HRESULT_FROM_WIN32(ERROR_WRITE_FAULT);
    }
Exit:
    Mem_Free(Reply);
    Mem_Free(Request);
    return Hr;
}

static
HRESULT
Probe(
    _In_ const SANDBOX* Box,
    _In_ DWORD TimeoutMs)
{
    const CUA_REQUEST Capabilities = { CuaMethodCapabilities };
    IJsonValue* Reply = NULL;
    IJsonObject *Root = NULL, *Result = NULL;
    HSTRING_HEADER Header;
    HSTRING Name;
    boolean Ready;
    HRESULT Hr;
    WSB_TRY(Exchange(Box, &Capabilities, TimeoutMs, &Reply));
    WSB_TRY(Reply->lpVtbl->GetObject(Reply, &Root));
    WSB_TRY(_Inline_WindowsCreateStringReference(L"result", 6, &Header, &Name));
    WSB_TRY(Root->lpVtbl->GetNamedObject(Root, Name, &Result));
    WSB_TRY(_Inline_WindowsCreateStringReference(L"desktop_ready", 13, &Header, &Name));
    WSB_TRY(Result->lpVtbl->GetNamedBoolean(Result, Name, &Ready));
    Hr = Ready != FALSE ? S_OK : HRESULT_FROM_WIN32(ERROR_NOT_READY);
Exit:
    if (Result != NULL)
    {
        Result->lpVtbl->Release(Result);
    }
    if (Root != NULL)
    {
        Root->lpVtbl->Release(Root);
    }
    if (Reply != NULL)
    {
        Reply->lpVtbl->Release(Reply);
    }
    return Hr;
}

static
HRESULT
Listed(
    _In_ const SANDBOX* Box)
{
    // During teardown, exec can report ERROR_INVALID_STATE long after WSB has removed the guest from its list.
    PCWSTR Args[] = { NULL, L"list", L"--raw" };
    WCHAR Slot[CUA_GUID_CCH];
    HANDLE File = NULL;
    IJsonValue* Wire = NULL;
    IJsonObject *Root = NULL, *Item = NULL;
    IJsonArray* Array = NULL;
    IJsonVector* Vector = NULL;
    HSTRING_HEADER Header;
    HSTRING Name, Id = NULL;
    UINT32 Count;
    HRESULT Hr;
    WSB_TRY(CuaNewId(Slot));
    WSB_TRY(OpenSlot(Box->Local, Slot, L"list", FILE_GENERIC_READ | FILE_WRITE_DATA, &File));
    WSB_TRY(Wsb(Box, Args, ARRAYSIZE(Args), 10000, File));
    WSB_TRY(ReadJsonSlot(File, CUA_RPC_MAX_REQUEST_BYTES, &Wire));
    WSB_TRY(Wire->lpVtbl->GetObject(Wire, &Root));
    WSB_TRY(_Inline_WindowsCreateStringReference(L"WindowsSandboxEnvironments",
        ARRAYSIZE(L"WindowsSandboxEnvironments") - 1, &Header, &Name));
    WSB_TRY(Root->lpVtbl->GetNamedArray(Root, Name, &Array));
    WSB_TRY(Array->lpVtbl->QueryInterface(Array, &IID_IJsonVector, (PVOID*)&Vector));
    WSB_TRY(Vector->lpVtbl->get_Size(Vector, &Count));
    WSB_TRY(_Inline_WindowsCreateStringReference(L"Id", 2, &Header, &Name));
    for (UINT32 Index = 0; Index < Count; ++Index)
    {
        WSB_TRY(Array->lpVtbl->GetObjectAt(Array, Index, &Item));
        WSB_TRY(Item->lpVtbl->GetNamedString(Item, Name, &Id));
        if (Str_EqualIW(_Inline_WindowsGetStringRawBuffer(Id, NULL), Box->Id) != FALSE)
        {
            goto Exit;
        }
        _Inline_WindowsDeleteString(Id);
        Id = NULL;
        Item->lpVtbl->Release(Item);
        Item = NULL;
    }
    Hr = S_FALSE;
Exit:
    _Inline_WindowsDeleteString(Id);
    if (Item != NULL)
    {
        Item->lpVtbl->Release(Item);
    }
    if (Vector != NULL)
    {
        Vector->lpVtbl->Release(Vector);
    }
    if (Array != NULL)
    {
        Array->lpVtbl->Release(Array);
    }
    if (Root != NULL)
    {
        Root->lpVtbl->Release(Root);
    }
    if (Wire != NULL)
    {
        Wire->lpVtbl->Release(Wire);
    }
    if (File != NULL)
    {
        NtClose(File);
    }
    return Hr;
}

static
HRESULT
Stop(
    _In_ const SANDBOX* Box)
{
    PCWSTR Args[] = { NULL, L"stop", L"--id", Box->Id, L"--raw" };
    HRESULT Hr = Wsb(Box, Args, ARRAYSIZE(Args), 30000, NULL);
    return FAILED(Hr) && Listed(Box) == S_FALSE ? S_OK : Hr;
}

static
HRESULT
Start(
    _Inout_ SANDBOX* Box,
    _Out_ CUA_ERROR* Error)
{
    PCWSTR StartArgs[] = { NULL, L"start", L"--id", Box->Id, L"--config",
        L"<Configuration><ClipboardRedirection>Disable</ClipboardRedirection><LogonCommand>"
        L"<Command>" GUEST_STUB L" CUA Server</Command></LogonCommand></Configuration>", L"--raw" };
    PCWSTR Share[] = { NULL, L"share", L"--id", Box->Id, L"-f", NULL, L"-s", L"C:\\WuaIn", L"--raw", L"--allow-write" };
    PCWSTR Connect[] = { NULL, L"connect", L"--id", Box->Id, L"--raw" };
    PCWSTR Step = L"prepare the sandbox exchange folders";
    PLDR_DATA_TABLE_ENTRY Core;
    LOGICAL Started = FALSE;
    HRESULT Hr;
    Box->Record.Ready = FALSE;
    WSB_TRY(CoCreateGuid(&Box->Record.Id));
    WSB_TRY(StagePaths(Box));
    // Use the loaded DLL and the stub that invoked it, including when staging from an MCP-only installation.
    WSB_TRY(Err_NtStatusToHr(LdrFindEntryForAddress(&__ImageBase, &Core)));
    if (CreateDirectoryW(Box->Input, NULL) == FALSE || CreateDirectoryW(Box->Output, NULL) == FALSE ||
        CopyFileW(NtCurrentPeb()->ProcessParameters->ImagePathName.Buffer, Box->Exe, TRUE) == FALSE ||
        CopyFileW(Core->FullDllName.Buffer, Box->Core, TRUE) == FALSE)
    {
        Hr = HRESULT_FROM_WIN32(Err_GetLastError());
        goto Exit;
    }
    WSB_TRY(WriteRecord(Box));
    Step = L"start Windows Sandbox (requires Windows Sandbox and its wsb.exe app alias)";
    Hr = Wsb(Box, StartArgs, ARRAYSIZE(StartArgs), 90000, NULL);
    Started = SUCCEEDED(Hr) || Hr == HRESULT_FROM_WIN32(ERROR_TIMEOUT);
    if (FAILED(Hr))
    {
        goto Exit;
    }
    Step = L"share the WUA exchange folders";
    Share[5] = Box->Input;
    WSB_TRY(Wsb(Box, Share, ARRAYSIZE(Share) - 1, 30000, NULL));
    Share[5] = Box->Output;
    Share[7] = L"C:\\WuaOut";
    WSB_TRY(Wsb(Box, Share, ARRAYSIZE(Share), 30000, NULL));
    Step = L"connect the sandbox desktop";
    WSB_TRY(Wsb(Box, Connect, ARRAYSIZE(Connect), 30000, NULL));
    Step = L"reach the sandbox desktop and its guest Worker";
    ULONGLONG Deadline = _Inline_GetTickCount64() + 60000;
    for (;;)
    {
        ULONGLONG Now = _Inline_GetTickCount64();
        if (Now >= Deadline)
        {
            Hr = HRESULT_FROM_WIN32(ERROR_TIMEOUT);
            goto Exit;
        }
        Hr = Probe(Box, (DWORD)min(Deadline - Now, 10000));
        if (SUCCEEDED(Hr))
        {
            break;
        }
        PS_DelayExec(250);
    }
    Box->Record.Ready = TRUE;
    Step = L"record the ready sandbox";
    Hr = WriteRecord(Box);
Exit:
    if (FAILED(Hr))
    {
        Error->Status = Hr;
        if (Started != FALSE && FAILED(Stop(Box)))
        {
            Str_PrintfW(Error->Message, L"Could not %ls. Stop was unconfirmed; use Session Destroy Session=Sandbox.", Step);
        } else
        {
            if (Box->Core != NULL)
            {
                FreeStage(Box, TRUE);
            }
            IO_DisposeFile(Box->Owner);
            Str_PrintfW(Error->Message, L"Could not %ls. No sandbox is ready.", Step);
        }
    }
    return Hr;
}

HRESULT
CuaSandboxCall(
    _Inout_ CUA_REQUEST* Request,
    _Outptr_ IJsonValue** Reply,
    _Out_ CUA_ERROR* Error)
{
    SANDBOX Box = { 0 };
    LOGICAL Create = Request->Method == CuaMethodSessionCreateSandbox;
    PWSTR Local = NULL, OwnerPath = NULL;
    WCHAR OwnerName[64];
    ULONGLONG Size;
    ULONG Read;
    PCSTR Json;
    IJsonValue* Value = NULL;
    NTSTATUS Status;
    HRESULT Hr;
    *Reply = NULL;
    WSB_TRY(SHGetKnownFolderPath(&FOLDERID_LocalAppData, KF_FLAG_DONT_VERIFY, NULL, &Local));
    Box.Local = Local;
    Str_PrintfW(OwnerName, L"WUA.Sandbox.%lu.id", NtCurrentPeb()->SessionId);
    WSB_TRY(PathAllocCombine(Local, OwnerName, PATHCCH_ALLOW_LONG_PATHS, &OwnerPath));
    Status = IO_CreateWin32File(&Box.Owner, OwnerPath, FILE_GENERIC_READ | FILE_WRITE_DATA | DELETE, 0,
                                Create ? FILE_OPEN_IF : FILE_OPEN, SYNC_FILE | FILE_OPEN_REPARSE_POINT);
    if (Status == STATUS_OBJECT_NAME_NOT_FOUND || Status == STATUS_OBJECT_PATH_NOT_FOUND)
    {
        Error->Status = Hr = HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
        Str_CopyW(Error->Message, L"Session=Sandbox has not been created. Call CUA Session CreateSandbox first.");
        goto Exit;
    }
    if (Status == STATUS_SHARING_VIOLATION)
    {
        Error->Status = Hr = HRESULT_FROM_WIN32(ERROR_BUSY);
        Str_CopyW(Error->Message, L"Another call owns the sandbox. This operation did not start.");
        goto Exit;
    }
    WSB_TRY(Err_NtStatusToHr(Status));
    WSB_TRY(PathAllocCombine(Local, L"Microsoft\\WindowsApps\\wsb.exe", PATHCCH_ALLOW_LONG_PATHS, &Box.Wsb));
    WSB_TRY(Err_NtStatusToHr(IO_GetFileSize(Box.Owner, &Size)));
    if (Size != 0)
    {
        WSB_TRY(Err_NtStatusToHr(IO_ReadFile(Box.Owner, NULL, &Box.Record, sizeof(Box.Record), &Read)));
        if (Size != sizeof(Box.Record) || Read != Size || Box.Record.Ready > 1)
        {
            Hr = HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
            goto Exit;
        }
        WSB_TRY(StagePaths(&Box));
    }
    if (Request->Method == CuaMethodSessionDestroy)
    {
        if (Size != 0)
        {
            WSB_TRY(Stop(&Box));
            FreeStage(&Box, TRUE);
        }
        WSB_TRY(Err_NtStatusToHr(IO_DisposeFile(Box.Owner)));
        Hr = CuaBuildReply(NULL, NULL, Reply);
        goto Exit;
    }
    if (Size != 0 && Box.Record.Ready == FALSE)
    {
        Error->Status = Hr = HRESULT_FROM_WIN32(ERROR_NOT_READY);
        Str_CopyW(Error->Message, L"Sandbox creation did not finish. Destroy Session=Sandbox, then CreateSandbox.");
        goto Exit;
    }
    if (Create != FALSE)
    {
        if (Size != 0)
        {
            WSB_TRY(Listed(&Box));
            if (Hr == S_FALSE)
            {
                FreeStage(&Box, TRUE);
                Size = 0;
            } else if (FAILED(Hr = Probe(&Box, 10000)))
            {
                goto Unavailable;
            }
        }
        if (Size == 0)
        {
            WSB_TRY(Start(&Box, Error));
        }
        Json = "{\"id\":\"Sandbox\"}";
    } else if (Size == 0)
    {
        Hr = HRESULT_FROM_WIN32(ERROR_NOT_READY);
        goto Unavailable;
    } else if (Request->Method == CuaMethodSessionList)
    {
        Hr = Probe(&Box, 10000);
        if (FAILED(Hr))
        {
            goto Unavailable;
        }
        Json = "[{\"id\":\"Sandbox\",\"state\":\"ready\",\"owned\":true}]";
    } else
    {
        if (CuaHas(&Request->Parameters, CuaParamOutFile) &&
            *CuaString(&Request->Parameters, CuaParamOutFile, L"") == UNICODE_NULL)
        {
            Hr = Error->Status = E_INVALIDARG;
            Str_CopyW(Error->Message, L"OutFile must name a file on the host.");
            goto Exit;
        }
        if (Request->Method == CuaMethodLocate)
        {
            PCWSTR Path = CuaString(&Request->Parameters, CuaParamPath, L"");
            if (RtlDetermineDosPathNameType_U(Path) != RtlPathTypeDriveAbsolute)
            {
                Hr = Error->Status = E_INVALIDARG;
                Str_CopyW(Error->Message, L"Sandbox Locate requires an absolute guest drive path.");
                goto Exit;
            }
        }
        Hr = Exchange(&Box, Request, 40000, Reply);
        if (FAILED(Hr))
        {
            goto Unavailable;
        }
        goto Exit;
    }
    WSB_TRY(Data_JsonParseUtf8(Json, (ULONG)strlen(Json), &Value));
    Hr = CuaBuildReply(Value, NULL, Reply);
    goto Exit;
Unavailable:
    if (Size == 0 || Listed(&Box) == S_FALSE)
    {
        Hr = HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    }
    Error->Status = Hr;
    Str_CopyW(Error->Message, Hr == HRESULT_FROM_WIN32(ERROR_NOT_FOUND)
        ? L"Sandbox is no longer running. Call CUA Session CreateSandbox first."
        : L"Sandbox did not return a confirmed reply. Inspect before repeating input; Destroy then CreateSandbox if closed.");
Exit:
    FreeStage(&Box, FALSE);
    if (Box.Owner != NULL)
    {
        NtClose(Box.Owner);
    }
    LocalFree(Box.Wsb);
    LocalFree(OwnerPath);
    CoTaskMemFree(Local);
    if (Value != NULL)
    {
        Value->lpVtbl->Release(Value);
    }
    return Hr;
}
