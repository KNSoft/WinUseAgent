#include "../WUA-Core/Core.h"

int
__cdecl
wmain(
    _In_ int Argc,
    _In_reads_(Argc) wchar_t** Argv)
{
    return WuaRunCli(Argc, Argv);
}
