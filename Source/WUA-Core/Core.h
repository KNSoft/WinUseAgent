#pragma once

#include <stddef.h>
#include <sal.h>

#ifdef WUA_CORE_EXPORTS
#define WUA_API __declspec(dllexport)
#else
#define WUA_API __declspec(dllimport)
#endif

#ifdef __cplusplus
extern "C" {
#endif

WUA_API
int
__cdecl
WuaRunCli(
    _In_ int Argc,
    _In_reads_(Argc) wchar_t** Argv);

WUA_API
int
__cdecl
WuaRunMcp(
    _In_ int Argc,
    _In_reads_(Argc) wchar_t** Argv);

#ifdef __cplusplus
}
#endif
