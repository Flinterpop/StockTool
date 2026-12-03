// StockTool entry point.
#include "app.h"

#include <commctrl.h>

#include <memory>

// Visual-styles (Common Controls v6) manifest.
#pragma comment(linker, "\"/manifestdependency:type='win32' \
name='Microsoft.Windows.Common-Controls' version='6.0.0.0' \
processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE /*hPrev*/, PWSTR /*cmdLine*/, int nCmdShow) {
    const BOOL dpiOk = SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    (void)dpiOk;  // best effort: falls back to system DPI on older builds

    INITCOMMONCONTROLSEX icc{};
    icc.dwSize = sizeof(icc);
    icc.dwICC  = ICC_STANDARD_CLASSES | ICC_BAR_CLASSES | ICC_TAB_CLASSES;   // tooltips are a bar class
    const BOOL iccOk = InitCommonControlsEx(&icc);
    (void)iccOk;

    // COM for the folder picker (File > Data folder...).
    // Only the picker needs it, and it reports its own failure.
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);

    Gdiplus::GdiplusStartupInput gdiIn;
    ULONG_PTR gdiToken = 0;
    if (Gdiplus::GdiplusStartup(&gdiToken, &gdiIn, nullptr) != Gdiplus::Ok) {
        MessageBoxW(nullptr, L"GDI+ initialisation failed.", L"StockTool", MB_ICONERROR);
        return 1;
    }

    int rc = 0;
    {
        // App owns several MB of fixed buffers; keep it off the stack.
        auto app = std::make_unique<st::App>();
        std::wstring err;
        if (!app->Create(hInst, nCmdShow, err)) {
            MessageBoxW(nullptr, err.c_str(), L"StockTool", MB_ICONERROR);
            rc = 1;
        } else {
            rc = app->Run();
        }
    }

    Gdiplus::GdiplusShutdown(gdiToken);
    if (SUCCEEDED(com)) { CoUninitialize(); }
    return rc;
}
