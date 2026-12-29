#pragma once

#include <Windows.h>

#include <cstdint>
#include <string_view>

namespace gfxbox {

class Window {
public:
    static constexpr uint32_t kDefaultWidth = 1920;
    static constexpr uint32_t kDefaultHeight = 1080;

    Window() = default;
    ~Window();

    Window(const Window&) = delete;
    Window& operator=(const Window&) = delete;

    bool Create(
        std::wstring_view title,
        uint32_t clientWidth = kDefaultWidth,
        uint32_t clientHeight = kDefaultHeight,
        bool activateWindow = true
    );
    void Destroy();

    // Pumps pending OS messages. Returns false once WM_QUIT has been received.
    bool PollEvents();

    bool ConsumeResize(uint32_t& outWidth, uint32_t& outHeight);
    bool ConsumeEscapePressed();

    HWND Handle() const { return hwnd_; }
    uint32_t Width() const { return width_; }
    uint32_t Height() const { return height_; }
    bool IsMinimized() const { return minimized_; }
    bool ShouldClose() const { return shouldClose_; }

private:
    static LRESULT CALLBACK StaticWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    HWND hwnd_ = nullptr;
    HINSTANCE hInstance_ = nullptr;
    bool classRegistered_ = false;
    uint32_t width_ = kDefaultWidth;
    uint32_t height_ = kDefaultHeight;
    bool minimized_ = false;
    bool pendingResize_ = false;
    bool escapePressed_ = false;
    bool shouldClose_ = false;
};

} // namespace gfxbox
