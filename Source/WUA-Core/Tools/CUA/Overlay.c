#include "pch.h"
#include "Server.h"

// Thin surfaces, not a monitor-sized backing bitmap. The fifth window is a constant-opacity Esc hint.
#define PARTS 5
#define HINT 4
#define BAND_DIP 54
#define IDLE_ALPHA 96
static const WCHAR ClassName[] = L"WuaControlIndicator";
static HWND Windows[WUA_MAX_MONITORS * PARTS];
static ULONG Count;
static ATOM Class;
static BYTE PreviousAlpha;
static LOGICAL LayoutChanged;

static
LRESULT
CALLBACK
IndicatorProc(
    _In_ HWND Window,
    _In_ UINT Message,
    _In_ WPARAM WParam,
    _In_ LPARAM LParam)
{
    switch (Message)
    {
        case WM_NCHITTEST:
            return HTTRANSPARENT;
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
        case WM_DPICHANGED:
        case WM_DISPLAYCHANGE:
            LayoutChanged = TRUE;
            return 0;
    }
    return DefWindowProcW(Window, Message, WParam, LParam);
}

LOGICAL
CuaOverlayWindow(
    _In_ HWND Window)
{
    DWORD Process = 0;
    return Class != 0 && UI_GetWindowThreadProcessId(Window, NULL, &Process) == ERROR_SUCCESS &&
           Process == HandleToULong(NtCurrentProcessId()) && GetClassLongPtrW(Window, GCW_ATOM) == Class;
}

VOID
CuaOverlayHide(VOID)
{
    while (Count != 0)
    {
        DestroyWindow(Windows[--Count]);
    }
}

VOID
CuaOverlayClose(VOID)
{
    CuaOverlayHide();
    if (Class != 0)
    {
        UnregisterClassW(MAKEINTATOM(Class), (HINSTANCE)&__ImageBase);
        Class = 0;
    }
}

static
LOGICAL
DrawHint(
    _In_ HDC Dc,
    _Out_writes_(Size.cx * Size.cy) DWORD* Pixels,
    _In_ SIZE Size,
    _In_ UINT Dpi)
{
    static const WCHAR Hint[] = L"WUA in control - Press Esc to stop";
    RECT Box = { 0, 0, Size.cx, Size.cy };
    HFONT Font;
    if (UI_CreateDefaultFont(&Font, -MulDiv(14, Dpi, 96)) != ERROR_SUCCESS)
    {
        return FALSE;
    }
    HGDIOBJ Old = SelectObject(Dc, Font);
    SetBkColor(Dc, RGB(220, 239, 255));
    SetTextColor(Dc, RGB(22, 57, 91));
    ExtTextOutW(Dc, 0, 0, ETO_OPAQUE, &Box, NULL, 0, NULL);
    LOGICAL Drawn = DrawTextW(Dc, Hint, -1, &Box, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX) > 0;
    GdiFlush();
    SelectObject(Dc, Old);
    DeleteObject(Font);
    // GDI text has no alpha. Make the pill opaque except outside its rounded ends.
    LONG Radius = Size.cy / 2;
    for (LONG Y = 0; Y < Size.cy; ++Y)
    {
        for (LONG X = 0; X < Size.cx; ++X)
        {
            LONG Dx = max(0, Radius - min(X, Size.cx - 1 - X)), Dy = Y - Radius;
            DWORD* Pixel = &Pixels[Y * Size.cx + X];
            *Pixel = Dx * Dx + Dy * Dy <= Radius * Radius ? *Pixel | 0xff000000u : 0;
        }
    }
    return Drawn;
}

static
LOGICAL
MakePart(
    _In_ const RECT* Monitor,
    _In_ ULONG Part)
{
    HWND Window = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED |
                                  WS_EX_TRANSPARENT, MAKEINTATOM(Class), NULL, WS_POPUP, Monitor->left, Monitor->top,
                                  1, 1, NULL, NULL, (HINSTANCE)&__ImageBase, NULL);
    if (Window == NULL)
    {
        return FALSE;
    }
    Windows[Count++] = Window;
    UINT Dpi = GetDpiForWindow(Window);
    LONG Width = Monitor->right - Monitor->left, Height = Monitor->bottom - Monitor->top;
    LONG Band = min(MulDiv(BAND_DIP, Dpi, 96), min(Width, Height) / 3);
    if (Band < 1 || Dpi == 0)
    {
        return FALSE;
    }
    LONG BadgeWidth = min(Width, MulDiv(264, Dpi, 96));
    POINT Positions[PARTS] = { { 0, 0 }, { 0, Height - Band }, { 0, Band }, { Width - Band, Band },
                               { (Width - BadgeWidth) / 2, MulDiv(6, Dpi, 96) } };
    SIZE Sizes[PARTS] = { { Width, Band }, { Width, Band }, { Band, Height - 2 * Band },
                          { Band, Height - 2 * Band }, { BadgeWidth, MulDiv(28, Dpi, 96) } };
    POINT Pos = Positions[Part], Origin = { 0 };
    SIZE Size = Sizes[Part];
    BLENDFUNCTION Blend = { AC_SRC_OVER, 0, Part == HINT ? 255 : IDLE_ALPHA, AC_SRC_ALPHA };
    LOGICAL Done = FALSE;
    DWORD* Pixels = NULL;
    HBITMAP Bitmap = UI_CreateBitmap(Size.cx, -Size.cy, 32, (PVOID*)&Pixels);
    HDC Dc = CreateCompatibleDC(NULL);
    HGDIOBJ Old = NULL;
    if (Bitmap == NULL || Dc == NULL || (Old = SelectObject(Dc, Bitmap)) == NULL)
    {
        goto Exit;
    }
    if (Part == HINT)
    {
        if (DrawHint(Dc, Pixels, Size, Dpi) == FALSE)
        {
            goto Exit;
        }
    } else
    {
        for (LONG Y = 0; Y < Size.cy; ++Y)
        {
            LONG My = Pos.y + Y;
            for (LONG X = 0; X < Size.cx; ++X)
            {
                LONG Mx = Pos.x + X;
                LONG Distance = min(min(Mx, Width - 1 - Mx), min(My, Height - 1 - My));
                ULONG Alpha = 186 * (Band - Distance) / Band;
                Pixels[Y * Size.cx + X] = (Alpha << 24) | ((83 * Alpha / 255) << 16) |
                                         ((175 * Alpha / 255) << 8) | Alpha;
            }
        }
    }
    Pos.x += Monitor->left;
    Pos.y += Monitor->top;
    DWORD Affinity = WDA_NONE;
    // Verify before the first visible frame. WDA_MONITOR (black pixels) is not an acceptable fallback.
    Done = UpdateLayeredWindow(Window, NULL, &Pos, &Size, Dc, &Origin, 0, &Blend, ULW_ALPHA) &&
           SetWindowDisplayAffinity(Window, WDA_EXCLUDEFROMCAPTURE) &&
           GetWindowDisplayAffinity(Window, &Affinity) && Affinity == WDA_EXCLUDEFROMCAPTURE;
Exit:
    if (Old != NULL)
    {
        SelectObject(Dc, Old);
    }
    if (Dc != NULL)
    {
        DeleteDC(Dc);
    }
    if (Bitmap != NULL)
    {
        DeleteObject(Bitmap);
    }
    return Done;
}

static
LOGICAL
RaiseIndicator(VOID)
{
    for (ULONG Index = 0; Index < Count; ++Index)
    {
        if (NtUserSetWindowPos(Windows[Index], HWND_TOPMOST, 0, 0, 0, 0,
                               SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW) == FALSE)
        {
            return FALSE;
        }
    }
    return Count != 0;
}

HRESULT
CuaOverlayShow(VOID)
{
    CAPTURED_FRAME Frame;
    if (IS_NT_VERSION_GE(NT_VERSION_WIN10_2004) == FALSE)
    {
        return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
    }
    HRESULT Hr = MeasureFrame(NULL, &Frame);
    if (FAILED(Hr))
    {
        return Hr;
    }
    if (Class == 0)
    {
        WNDCLASSW Info = { 0 };
        Info.hInstance = (HINSTANCE)&__ImageBase;
        Info.lpfnWndProc = IndicatorProc;
        Info.lpszClassName = ClassName;
        Class = RegisterClassW(&Info);
        if (Class == 0)
        {
            return E_FAIL;
        }
    }
    CuaOverlayHide();
    LayoutChanged = FALSE;
    PreviousAlpha = IDLE_ALPHA;
    for (ULONG Index = 0; Index < Frame.MonitorCount; ++Index)
    {
        for (ULONG Part = 0; Part < PARTS; ++Part)
        {
            if (MakePart(&Frame.Monitors[Index], Part) == FALSE)
            {
                goto Failure;
            }
        }
    }
    if (RaiseIndicator() != FALSE)
    {
        return S_OK;
    }
Failure:
    CuaOverlayHide();
    return E_FAIL;
}

HRESULT
CuaOverlayUpdate(
    _In_ DWORD SincePulse)
{
    if (LayoutChanged != FALSE)
    {
        return CuaOverlayShow();
    }
    // Raising a topmost target can put it above the indicator within the same z-order band.
    HWND Top = GetTopWindow(NULL);
    if (Top != NULL && CuaOverlayWindow(Top) == FALSE && UI_IsWindowVisible(Top) != FALSE)
    {
        if (RaiseIndicator() == FALSE)
        {
            return E_FAIL;
        }
    }
    BYTE Alpha = (BYTE)(IDLE_ALPHA + (SincePulse < 600 ? (255 - IDLE_ALPHA) * (600 - SincePulse) / 600 : 0));
    if (Alpha != PreviousAlpha)
    {
        BLENDFUNCTION Blend = { AC_SRC_OVER, 0, Alpha, AC_SRC_ALPHA };
        for (ULONG Index = 0; Index < Count; ++Index)
        {
            if (Index % PARTS != HINT &&
                !UpdateLayeredWindow(Windows[Index], NULL, NULL, NULL, NULL, NULL, 0, &Blend, ULW_ALPHA))
            {
                return E_FAIL;
            }
        }
        PreviousAlpha = Alpha;
    }
    return S_OK;
}
