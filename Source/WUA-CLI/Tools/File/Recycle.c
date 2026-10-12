#include "pch.h"
#include <shobjidl.h>

static PWSTR File;

static WUA_COMMAND_PARAMETER Parameters[] = {
    DEF_PARAMETER_ENTRY(File, String, TRUE)
};

static WUA_COMMAND_FN Command;
WUA_COMMAND File_Recycle = { Parameters, ARRAYSIZE(Parameters), &Command };

static
_Function_class_(WUA_COMMAND_FN)
_Ret_maybenull_
IJsonObject*
Command(VOID)
{
    UNICODE_STRING Path;
    PWSTR ParsingName;
    IShellItem* Item = NULL;
    IFileOperation* Operation = NULL;
    BOOL Aborted = FALSE;
    PCSTR FailureText;
    NTSTATUS Status;
    HRESULT Hr;

    if (File == NULL || *File == UNICODE_NULL)
    {
        return BuildErrorOutput(E_INVALIDARG, "Parameter \"File\" is required.");
    }

    Status = NT_Win32PathToNtPath(File, &Path);
    if (!NT_SUCCESS(Status))
    {
        return BuildErrorOutput(Err_NtStatusToHr(Status), "NT_Win32PathToNtPath failed.");
    }
    // Borrow the normalized DOS or UNC name while retaining the allocation base for cleanup.
    if (RtlPrefixUnicodeString((PUNICODE_STRING)&_Inline_RtlUncPathPrefix, &Path, TRUE) != FALSE)
    {
        ParsingName = Path.Buffer + _Inline_RtlUncPathPrefix.Length / sizeof(WCHAR) - 2;
        ParsingName[0] = L'\\';
    } else
    {
        ParsingName = Path.Buffer + _Inline_RtlDosPathPrefix.Length / sizeof(WCHAR);
        if (RtlDetermineDosPathNameType_U(ParsingName) != RtlPathTypeDriveAbsolute)
        {
            NT_FreeNtPath(&Path);
            return BuildErrorOutput(E_INVALIDARG, "File must resolve to a drive or UNC path.");
        }
    }
    Hr = SHCreateItemFromParsingName(ParsingName, NULL, &IID_IShellItem, (PVOID*)&Item);
    NT_FreeNtPath(&Path);
    if (FAILED(Hr))
    {
        return BuildErrorOutput(Hr, "SHCreateItemFromParsingName failed.");
    }
    FailureText = "CoCreateInstance(CLSID_FileOperation) failed.";
    Hr = CoCreateInstance(&CLSID_FileOperation, NULL, CLSCTX_INPROC_SERVER, &IID_IFileOperation, (PVOID*)&Operation);
    if (FAILED(Hr))
    {
        goto Exit;
    }
    FailureText = "IFileOperation::SetOperationFlags failed.";
    Hr = Operation->lpVtbl->SetOperationFlags(Operation,
        FOF_ALLOWUNDO | FOFX_RECYCLEONDELETE | FOF_NOCONFIRMATION | FOF_NOERRORUI | FOF_SILENT);
    if (FAILED(Hr))
    {
        goto Exit;
    }
    FailureText = "IFileOperation::DeleteItem failed.";
    Hr = Operation->lpVtbl->DeleteItem(Operation, Item, NULL);
    if (FAILED(Hr))
    {
        goto Exit;
    }
    FailureText = "IFileOperation::PerformOperations failed.";
    Hr = Operation->lpVtbl->PerformOperations(Operation);
    if (FAILED(Hr))
    {
        goto Exit;
    }
    FailureText = "IFileOperation::GetAnyOperationsAborted failed.";
    Hr = Operation->lpVtbl->GetAnyOperationsAborted(Operation, &Aborted);
Exit:
    if (Operation != NULL)
    {
        Operation->lpVtbl->Release(Operation);
    }
    Item->lpVtbl->Release(Item);
    if (FAILED(Hr))
    {
        return BuildErrorOutput(Hr, "%s", FailureText);
    }
    if (Aborted != FALSE)
    {
        return BuildErrorOutput(HRESULT_FROM_WIN32(ERROR_CANCELLED), "IFileOperation operation was aborted.");
    }
    return BuildSuccessOutput(NULL);
}
