#include "core/window.h"

#include <imgui.h>
#include <imgui_impl_win32.h>

#include <algorithm>
#include <cstdio>
#include <string>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace gfxbox {

namespace {

constexpr wchar_t kWindowClassName[] = L"GfxboxWindowClass";

} // namespace

Window::~Window() {
    Destroy();
}

bool Window::Create(
    std::wstring_view title,
    uint32_t clientWidth,
    uint32_t clientHeight,
    bool activateWindow) {
    // Ensure sharp rendering on high-DPI displays without blurry OS scaling.
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    hInstance_ = GetModuleHandleW(nullptr);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = &Window::StaticWndProc;
    wc.hInstance = hInstance_;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kWindowClassName;

    if (!RegisterClassExW(&wc)) {
        const DWORD err = GetLastError();
        if (err != ERROR_CLASS_ALREADY_EXISTS) {
            std::fprintf(stderr, "Failed to register Win32 window class (error=%lu).\n", err);
            return false;
        }
    } else {
        classRegistered_ = true;
    }

    constexpr DWORD kStyle = WS_OVERLAPPEDWINDOW;
    constexpr DWORD kExStyle = WS_EX_APPWINDOW;

    RECT rect{
        0,
        0,
        static_cast<LONG>(std::max<uint32_t>(1, clientWidth)),
        static_cast<LONG>(std::max<uint32_t>(1, clientHeight)),
    };
    AdjustWindowRectEx(&rect, kStyle, FALSE, kExStyle);

    const int outerWidth = rect.right - rect.left;
    const int outerHeight = rect.bottom - rect.top;

    hwnd_ = CreateWindowExW(
        kExStyle,
        kWindowClassName,
        std::wstring(title).c_str(),
        kStyle,
        CW_USEDEFAULT,
        CW_USEDEFAULT,
        outerWidth,
        outerHeight,
        nullptr,
        nullptr,
        hInstance_,
        this
    );

    if (!hwnd_) {
        std::fprintf(stderr, "Failed to create Win32 window (error=%lu).\n", GetLastError());
        Destroy();
        return false;
    }

    if (activateWindow) {
        ShowWindow(hwnd_, SW_SHOWNORMAL);
        UpdateWindow(hwnd_);
        BringWindowToTop(hwnd_);
        SetForegroundWindow(hwnd_);
        SetFocus(hwnd_);
    } else {
        ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
        UpdateWindow(hwnd_);
    }

    RECT clientRect{};
    if (GetClientRect(hwnd_, &clientRect)) {
        width_ = static_cast<uint32_t>(std::max<LONG>(1, clientRect.right - clientRect.left));
        height_ = static_cast<uint32_t>(std::max<LONG>(1, clientRect.bottom - clientRect.top));
    } else {
        width_ = clientWidth;
        height_ = clientHeight;
    }
    pendingResize_ = false;
    shouldClose_ = false;
    return true;
}

void Window::Destroy() {
    if (hwnd_) {
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
    if (classRegistered_) {
        UnregisterClassW(kWindowClassName, hInstance_);
        classRegistered_ = false;
    }
}

bool Window::PollEvents() {
    MSG msg{};
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        if (msg.message == WM_QUIT) {
            shouldClose_ = true;
            return false;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return !shouldClose_;
}

bool Window::ConsumeResize(uint32_t& outWidth, uint32_t& outHeight) {
    if (!pendingResize_) {
        return false;
    }
    pendingResize_ = false;
    outWidth = width_;
    outHeight = height_;
    return true;
}

bool Window::ConsumeEscapePressed() {
    const bool pressed = escapePressed_;
    escapePressed_ = false;
    return pressed;
}

LRESULT CALLBACK Window::StaticWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    Window* window = nullptr;
    if (msg == WM_NCCREATE) {
        const auto* createStruct = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        window = static_cast<Window*>(createStruct->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(window));
        window->hwnd_ = hwnd;
    } else {
        window = reinterpret_cast<Window*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }

    if (window) {
        return window->HandleMessage(hwnd, msg, wParam, lParam);
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT Window::HandleMessage(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (ImGui::GetCurrentContext() != nullptr) {
        if (ImGui_ImplWin32_WndProcHandler(hwnd, msg, wParam, lParam)) {
            return TRUE;
        }
    }

    switch (msg) {
        case WM_SIZE: {
            const uint32_t newWidth = LOWORD(lParam);
            const uint32_t newHeight = HIWORD(lParam);
            if (wParam == SIZE_MINIMIZED || newWidth == 0 || newHeight == 0) {
                minimized_ = true;
            } else {
                minimized_ = false;
                if (newWidth != width_ || newHeight != height_) {
                    width_ = newWidth;
                    height_ = newHeight;
                    pendingResize_ = true;
                }
            }
            return 0;
        }
        case WM_KEYDOWN: {
            if (wParam == VK_ESCAPE && (lParam & (1LL << 30)) == 0) {
                escapePressed_ = true;
            }
            break;
        }
        case WM_CLOSE:
            shouldClose_ = true;
            DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            hwnd_ = nullptr;
            shouldClose_ = true;
            PostQuitMessage(0);
            return 0;
        default:
            break;
    }

    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace gfxbox
