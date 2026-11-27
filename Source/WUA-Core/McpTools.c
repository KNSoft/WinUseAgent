#include "pch.h"
#include "Mcp.h"
#include "Tools/CUA/Uia.h"

static
VOID
ToolName(
    _In_ const CUA_METHOD_INFO* Info,
    _Out_writes_(64) PWSTR Name)
{
    PCWSTR Prefix = wcscmp(Info->Tool, L"CUA") == 0 ? L"cua_" : Info->Method == CuaMethodLocate ? L"run_" : L"";
    Str_PrintfExW(Name, 64, L"%ls%ls", Prefix, Info->Method == CuaMethodType ? L"text" : Info->Name);
    PWSTR Dot = wcschr(Name, L'.');
    if (Dot != NULL)
    {
        *Dot = L'_';
    }
}

CUA_METHOD
McpFindTool(
    _In_ PCWSTR Name)
{
    WCHAR Public[64];
    for (CUA_METHOD Method = CuaMethodInspect; Method < CuaMethodCount; ++Method)
    {
        ToolName(CuaMethodInfo(Method), Public);
        if (wcscmp(Name, Public) == 0)
        {
            return Method;
        }
    }
    return CuaMethodUnknown;
}

HRESULT
McpSetChild(
    _In_ IJsonObject* Parent,
    _In_ PCWSTR Name,
    _In_ PVOID Child)
{
    IUnknown* Object = (IUnknown*)Child;
    IJsonValue* Value;
    HRESULT Hr = Object->lpVtbl->QueryInterface(Object, &IID_IJsonValue, (PVOID*)&Value);
    if (SUCCEEDED(Hr))
    {
        Hr = Data_JsonObjectSetValue(Parent, Name, Value);
        Value->lpVtbl->Release(Value);
    }
    return Hr;
}

#define STRINGIFY_(N) #N
#define STRINGIFY(N) STRINGIFY_(N)

static
PCSTR
ParameterSchema(
    _In_ CUA_PARAMETER Id,
    _In_ CUA_METHOD Method,
    _In_ LOGICAL Cli)
{
    switch (Id)
    {
    case CuaParamHandle:
        return "{\"type\":\"string\",\"description\":\"Hex window_handle. Omit or use '0' for desktop where allowed.\"}";
    case CuaParamSession:
        if (CuaAcceptsSandbox(Method) != FALSE)
        {
            return "{\"oneOf\":[{\"type\":\"integer\",\"minimum\":0,\"maximum\":4294967294},"
                   "{\"type\":\"string\",\"const\":\"Sandbox\"}],"
                   "\"description\":\"When optional, omit for the user's current desktop. To target another desktop, "
                   "use its Windows logon ID or Sandbox after CreateSandbox.\"}";
        }
        return "{\"type\":\"integer\",\"minimum\":0,\"maximum\":4294967294,"
               "\"description\":\"Windows logon session ID. When optional, omit for the user's current desktop.\"}";
    case CuaParamRuntimeId:
    case CuaParamRoot:
        return "{\"type\":\"string\",\"description\":\"Copy runtime_id from the same window's UIA observation.\"}";
    case CuaParamAutomationId:
        return "{\"type\":\"string\",\"minLength\":1,\"description\":\"Exact UIA automation_id; must match uniquely.\"}";
    case CuaParamControlType:
        return "{\"type\":\"integer\",\"minimum\":1,\"description\":\"Invariant UIA control_type from Inspect. Pair with exact name.\"}";
    case CuaParamName:
        return "{\"type\":\"string\",\"description\":\"Exact name (not a substring).\"}";
    case CuaParamState:
        return "{\"type\":\"string\",\"enum\":[\"present\",\"absent\",\"visible\",\"enabled\",\"text\"]}";
    case CuaParamWaitMs:
        return "{\"type\":\"integer\",\"minimum\":1,\"maximum\":15000,\"description\":\"Bounded wait in milliseconds. Only probes are retried.\"}";
    case CuaParamMaxNodes:
        return "{\"type\":\"integer\",\"minimum\":1,\"maximum\":" STRINGIFY(WUA_UIA_MAX_NODES)
               ",\"default\":" STRINGIFY(WUA_UIA_DEFAULT_NODES) "}";
    case CuaParamMaxDepth:
        return "{\"type\":\"integer\",\"minimum\":0,\"maximum\":" STRINGIFY(WUA_UIA_MAX_DEPTH)
               ",\"default\":" STRINGIFY(WUA_UIA_DEFAULT_DEPTH) ",\"description\":\"Traversal root is depth 0.\"}";
    case CuaParamRole:
        return "{\"type\":\"string\",\"description\":\"Match the localized role from Inspect (case-insensitive).\"}";
    case CuaParamNameContains:
        return "{\"type\":\"string\",\"description\":\"Return elements whose UIA name contains this text.\"}";
    case CuaParamProcess:
        return "{\"type\":\"string\",\"description\":\"Filter desktop windows by executable basename, e.g. chrome.exe.\"}";
    case CuaParamPath:
        return "{\"type\":\"string\",\"description\":\"File or directory to select. Use an absolute guest path for Sandbox. "
               "Resolved path must be shorter than 260 characters.\"}";
    case CuaParamOnlyInteractive:
        return "{\"type\":\"boolean\",\"description\":\"Only enabled, focusable or actionable UIA elements.\"}";
    case CuaParamOutFile:
        return "{\"type\":\"string\",\"description\":\"Save a PNG to this path instead of returning an inline image.\"}";
    case CuaParamScreenshot:
        return "{\"type\":\"boolean\",\"description\":\"Return a viewable PNG image alongside the observation.\"}";
    case CuaParamButton:
        return "{\"type\":\"string\",\"enum\":[\"left\",\"right\",\"middle\",\"x1\",\"x2\"],\"default\":\"left\"}";
    case CuaParamAxis:
        return "{\"type\":\"string\",\"enum\":[\"vertical\",\"horizontal\"],\"default\":\"vertical\"}";
    case CuaParamTextMethod:
        return "{\"type\":\"string\",\"enum\":[\"message\",\"paste\"],\"default\":\"message\"}";
    case CuaParamKeys:
        return Cli ? "{\"type\":\"string\"}" :
            "{\"type\":\"array\",\"minItems\":1,\"maxItems\":" STRINGIFY(CUA_MAX_KEYS)
            ",\"uniqueItems\":true,\"items\":{\"type\":\"string\"}}";
    case CuaParamX:
    case CuaParamY:
    case CuaParamToX:
    case CuaParamToY:
        return "{\"type\":\"integer\",\"minimum\":0,\"description\":\"Pixels from the same target screenshot's upper left.\"}";
    case CuaParamWidth:
        return "{\"type\":\"integer\",\"minimum\":640,\"maximum\":7680,\"default\":1920}";
    case CuaParamHeight:
        return "{\"type\":\"integer\",\"minimum\":480,\"maximum\":4320,\"default\":1080}";
    case CuaParamDuration:
        return "{\"type\":\"integer\",\"minimum\":50,\"maximum\":3000,\"default\":300}";
    case CuaParamDelta:
        return "{\"type\":\"integer\",\"minimum\":-12000,\"maximum\":12000,\"not\":{\"const\":0},\"default\":120}";
    case CuaParamLevel:
        return "{\"type\":\"string\",\"enum\":[\"AuthenticatedUsers\",\"Users\"]}";
    case CuaParamArguments:
        return "{\"type\":\"string\",\"description\":\"Optional Windows argument tail, quoted for the target program (no shell).\"}";
    default:
        return CuaParameterInfo[Id].Type == CuaBooleanParameter ? "{\"type\":\"boolean\"}" : "{\"type\":\"string\"}";
    }
}

static
HRESULT
DescribeTool(
    _In_ IJsonValueStatics* Factory,
    _In_ const CUA_METHOD_INFO* Info,
    _In_ LOGICAL Cli,
    _Outptr_ IJsonValue** Tool)
{
    IJsonObject *Object = NULL, *Schema = NULL, *Properties = NULL, *Property = NULL;
    IJsonVector* Required = NULL;
    IJsonValue* Value = NULL;
    WCHAR Name[96];
    ULONGLONG Mask = Info->Parameters;
    HRESULT Hr;
    *Tool = NULL;
    MCP_TRY(Data_JsonCreateObject(&Object));
    MCP_TRY(Data_JsonCreateObject(&Schema));
    MCP_TRY(Data_JsonCreateObject(&Properties));
    MCP_TRY(Data_JsonCreateArray(&Required));
    if (Cli)
    {
        PCWSTR Separator = *Info->Operation == UNICODE_NULL ? L"" : wcscmp(Info->Command, L"Session") == 0 ? L" " :
            wcscmp(Info->Command, L"Window") == 0 ? L" Action=" : L" Operation=";
        Str_PrintfW(Name, L"%ls %ls%ls%ls", Info->Tool, Info->Command, Separator, Info->Operation);
    } else
    {
        ToolName(Info, Name);
    }
    MCP_TRY(Data_JsonObjectSetString(Factory, Object, L"name", Name, (ULONG)wcslen(Name)));
    MCP_TRY(Data_JsonObjectSetString(Factory, Object, L"description", Info->Description,
                                     (ULONG)wcslen(Info->Description)));
    if (CuaAcceptsSession(Info->Method))
    {
        Mask |= CUA_PARAM_BIT(Session);
    }
    for (CUA_PARAMETER Id = 0; Id < CuaParamCount; ++Id)
    {
        const CUA_PARAMETER_INFO* Param = &CuaParameterInfo[Id];
        if ((Mask & (1ull << Id)) == 0 || (Param->Private && Id != CuaParamSession &&
            (Cli || Id != CuaParamScreenshot)))
        {
            continue;
        }
        PCWSTR Key = Cli ? Param->CliName : Param->Name;
        PCSTR Json = ParameterSchema(Id, Info->Method, Cli);
        MCP_TRY(Data_JsonParseUtf8(Json, (ULONG)strlen(Json), &Value));
        if (Id == CuaParamKeys)
        {
            MCP_TRY(Value->lpVtbl->GetObject(Value, &Property));
            WCHAR Description[512];
            Str_PrintfW(Description, L"%ls: %ls", Cli ? L"Chord, e.g. CTRL+A" : L"One chord, e.g. [\"CTRL\",\"A\"]",
                        CuaKeyNames);
            MCP_TRY(Data_JsonObjectSetString(Factory, Property, L"description", Description, (ULONG)wcslen(Description)));
            Property->lpVtbl->Release(Property);
            Property = NULL;
        }
        MCP_TRY(Data_JsonObjectSetValue(Properties, Key, Value));
        Value->lpVtbl->Release(Value);
        Value = NULL;
        if ((Info->Required & (1ull << Id)) != 0)
        {
            HSTRING_HEADER Header;
            HSTRING Text;
            MCP_TRY(_Inline_WindowsCreateStringReference(Key, (UINT32)wcslen(Key), &Header, &Text));
            MCP_TRY(Factory->lpVtbl->CreateStringValue(Factory, Text, &Value));
            MCP_TRY(Required->lpVtbl->Append(Required, Value));
            Value->lpVtbl->Release(Value);
            Value = NULL;
        }
    }
    MCP_TRY(Data_JsonObjectSetString(Factory, Schema, L"type", L"object", 6));
    MCP_TRY(Data_JsonObjectSetBoolean(Factory, Schema, L"additionalProperties", FALSE));
    MCP_TRY(McpSetChild(Schema, L"properties", Properties));
    MCP_TRY(McpSetChild(Schema, L"required", Required));
    if (Info->Method >= CuaMethodInvoke && Info->Method <= CuaMethodElementClick)
    {
        PCSTR Alternatives = Cli ?
            "[{\"required\":[\"runtimeid\"]},{\"required\":[\"automationid\"]},{\"required\":[\"controltype\",\"name\"]}]" :
            "[{\"required\":[\"runtime_id\"]},{\"required\":[\"automation_id\"]},{\"required\":[\"control_type\",\"name\"]}]";
        MCP_TRY(Data_JsonParseUtf8(Alternatives, (ULONG)strlen(Alternatives), &Value));
        MCP_TRY(Data_JsonObjectSetValue(Schema, L"oneOf", Value));
        Value->lpVtbl->Release(Value);
        Value = NULL;
    }
    MCP_TRY(McpSetChild(Object, L"inputSchema", Schema));
    Hr = Object->lpVtbl->QueryInterface(Object, &IID_IJsonValue, (PVOID*)Tool);
Exit:
    MCP_RELEASE(Value);
    MCP_RELEASE(Property);
    MCP_RELEASE(Properties);
    MCP_RELEASE(Required);
    MCP_RELEASE(Schema);
    MCP_RELEASE(Object);
    return Hr;
}

HRESULT
McpListTools(
    _In_ IJsonValueStatics* Factory,
    _In_ int HelpArgc,
    _In_reads_opt_(HelpArgc) wchar_t** HelpArgv,
    _Outptr_ IJsonValue** Result)
{
    IJsonObject* Object = NULL;
    IJsonVector* Array = NULL;
    IJsonValue* Item = NULL;
    LOGICAL Found = FALSE;
    HRESULT Hr;
    *Result = NULL;
    MCP_TRY(Data_JsonCreateObject(&Object));
    MCP_TRY(Data_JsonCreateArray(&Array));
    for (CUA_METHOD Method = CuaMethodInspect; Method < CuaMethodCount; ++Method)
    {
        const CUA_METHOD_INFO* Info = CuaMethodInfo(Method);
        int Index = 0;
        if (Index < HelpArgc && _wcsicmp(HelpArgv[Index], Info->Tool) == 0)
        {
            ++Index;
        }
        if (Index < HelpArgc && _wcsicmp(HelpArgv[Index], Info->Command) == 0)
        {
            ++Index;
        }
        if (Index < HelpArgc && _wcsicmp(HelpArgv[Index], Info->Operation) == 0)
        {
            ++Index;
        }
        if (Index != HelpArgc)
        {
            continue;
        }
        MCP_TRY(DescribeTool(Factory, Info, HelpArgv != NULL, &Item));
        MCP_TRY(Array->lpVtbl->Append(Array, Item));
        Item->lpVtbl->Release(Item);
        Item = NULL;
        Found = TRUE;
    }
    if (Found == FALSE)
    {
        Hr = E_INVALIDARG;
        goto Exit;
    }
    MCP_TRY(McpSetChild(Object, L"tools", Array));
    Hr = Object->lpVtbl->QueryInterface(Object, &IID_IJsonValue, (PVOID*)Result);
Exit:
    MCP_RELEASE(Item);
    MCP_RELEASE(Array);
    MCP_RELEASE(Object);
    return Hr;
}

int
McpHelp(
    _In_ int Argc,
    _In_reads_(Argc) wchar_t** Argv)
{
    IJsonValueStatics* Factory = NULL;
    IJsonValue *Tools = NULL, *Reply = NULL;
    CUA_ERROR Error = { E_INVALIDARG, L"Unknown command. Use Help, Help Keys or Help CUA Session CreateChild." };
    HRESULT Hr = RoInitialize(RO_INIT_SINGLETHREADED);
    if (FAILED(Hr))
    {
        return 1;
    }
    Hr = Data_JsonGetValueFactory(&Factory);
    if (SUCCEEDED(Hr))
    {
        Hr = McpListTools(Factory, Argc, Argv, &Tools);
    }
    Error.Status = Hr;
    if (SUCCEEDED(CuaBuildReply(Tools, FAILED(Hr) ? &Error : NULL, &Reply)))
    {
        if (FAILED(Util_WriteJson(Reply, _Inline_GetStdHandle(STD_OUTPUT_HANDLE))))
        {
            Hr = E_FAIL;
        }
    } else
    {
        Hr = E_OUTOFMEMORY;
    }
    MCP_RELEASE(Reply);
    MCP_RELEASE(Tools);
    MCP_RELEASE(Factory);
    RoUninitialize();
    return FAILED(Hr) ? 1 : 0;
}
