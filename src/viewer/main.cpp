// Viewer: Win32 window with a Direct2D/DirectWrite diagnostics panel.
// Shows the optional driver's status (Phase 4) and the SimHost telemetry link
// (Phase 5); the simulation viewport arrives in Phase 6. F8 re-probes the
// driver immediately.

#include "driver_monitor.hpp"

#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <chrono>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include "device_status.hpp"
#include "gd_telemetry_protocol.h"
#include "telemetry_monitor.hpp"

namespace {

using Microsoft::WRL::ComPtr;
using gd::DriverState;
using gd::viewer::DriverMonitor;
using gd::viewer::kDriverUpdatedMessage;

constexpr UINT_PTR kClockTimer = 1;
constexpr UINT kClockIntervalMs = 250;
constexpr wchar_t kWindowClass[] = L"GdViewerWindow";

std::wstring widen(const std::string& ascii) { return std::wstring(ascii.begin(), ascii.end()); }

D2D1_COLOR_F state_color(DriverState state) {
    switch (state) {
    case DriverState::connected: return D2D1::ColorF(0.30f, 0.80f, 0.45f);
    case DriverState::absent: return D2D1::ColorF(0.55f, 0.58f, 0.63f);
    case DriverState::access_denied:
    case DriverState::incompatible: return D2D1::ColorF(0.95f, 0.70f, 0.25f);
    case DriverState::error: return D2D1::ColorF(0.92f, 0.33f, 0.33f);
    case DriverState::not_checked: break;
    }
    return D2D1::ColorF(0.40f, 0.43f, 0.48f);
}

class ViewerApp {
public:
    bool initialize(HINSTANCE instance, int show_command);

private:
    static LRESULT CALLBACK window_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam);
    LRESULT handle_message(UINT message, WPARAM wparam, LPARAM lparam);

    HRESULT create_device_resources();
    void discard_device_resources();
    void render();
    std::vector<std::wstring> panel_lines() const;

    HWND window_ = nullptr;
    ComPtr<ID2D1Factory> d2d_factory_;
    ComPtr<IDWriteFactory> dwrite_factory_;
    ComPtr<IDWriteTextFormat> title_format_;
    ComPtr<IDWriteTextFormat> body_format_;
    ComPtr<IDWriteTextFormat> hint_format_;
    ComPtr<ID2D1HwndRenderTarget> target_;
    ComPtr<ID2D1SolidColorBrush> brush_;
    std::unique_ptr<DriverMonitor> monitor_;
    std::unique_ptr<gd::telemetry::TelemetryMonitor> telemetry_;
    double last_render_ms_ = 0.0;
};

bool ViewerApp::initialize(HINSTANCE instance, int show_command) {
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2d_factory_.GetAddressOf()))) return false;
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                   reinterpret_cast<IUnknown**>(dwrite_factory_.GetAddressOf())))) {
        return false;
    }

    const auto make_format = [this](float size, DWRITE_FONT_WEIGHT weight, ComPtr<IDWriteTextFormat>& out) {
        return dwrite_factory_->CreateTextFormat(L"Segoe UI", nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
                                                 DWRITE_FONT_STRETCH_NORMAL, size, L"en-us", out.GetAddressOf());
    };
    if (FAILED(make_format(17.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, title_format_)) ||
        FAILED(make_format(14.0f, DWRITE_FONT_WEIGHT_NORMAL, body_format_)) ||
        FAILED(make_format(15.0f, DWRITE_FONT_WEIGHT_NORMAL, hint_format_))) {
        return false;
    }
    hint_format_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
    hint_format_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    body_format_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);

    WNDCLASSEXW window_class{};
    window_class.cbSize = sizeof(window_class);
    window_class.lpfnWndProc = &ViewerApp::window_proc;
    window_class.hInstance = instance;
    window_class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    window_class.lpszClassName = kWindowClass;
    if (RegisterClassExW(&window_class) == 0) return false;

    const UINT dpi = GetDpiForSystem();
    RECT bounds{0, 0, MulDiv(1280, static_cast<int>(dpi), 96), MulDiv(720, static_cast<int>(dpi), 96)};
    AdjustWindowRectExForDpi(&bounds, WS_OVERLAPPEDWINDOW, FALSE, 0, dpi);

    window_ = CreateWindowExW(0, kWindowClass, L"Game Diagnostics Lab - Viewer", WS_OVERLAPPEDWINDOW,
                              CW_USEDEFAULT, CW_USEDEFAULT, bounds.right - bounds.left, bounds.bottom - bounds.top,
                              nullptr, nullptr, instance, this);
    if (window_ == nullptr) return false;

    ShowWindow(window_, show_command);
    UpdateWindow(window_);
    return true;
}

LRESULT CALLBACK ViewerApp::window_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    ViewerApp* app = nullptr;
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lparam);
        app = static_cast<ViewerApp*>(create->lpCreateParams);
        app->window_ = window;
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
    } else {
        app = reinterpret_cast<ViewerApp*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    }
    return app != nullptr ? app->handle_message(message, wparam, lparam)
                          : DefWindowProcW(window, message, wparam, lparam);
}

LRESULT ViewerApp::handle_message(UINT message, WPARAM wparam, LPARAM lparam) {
    switch (message) {
    case WM_CREATE: {
        monitor_ = std::make_unique<DriverMonitor>(window_);
        const HWND window = window_;
        telemetry_ = std::make_unique<gd::telemetry::TelemetryMonitor>(
            gd::telemetry::MonitorConfig{}, [window] { PostMessageW(window, kDriverUpdatedMessage, 0, 0); });
        SetTimer(window_, kClockTimer, kClockIntervalMs, nullptr);
        return 0;
    }

    case kDriverUpdatedMessage:
    case WM_TIMER:
        InvalidateRect(window_, nullptr, FALSE);
        return 0;

    case WM_KEYDOWN:
        if (wparam == VK_F8 && monitor_) monitor_->probe_now();
        return 0;

    case WM_PAINT: {
        PAINTSTRUCT paint;
        BeginPaint(window_, &paint);
        render();
        EndPaint(window_, &paint);
        return 0;
    }

    case WM_ERASEBKGND:
        return 1;  // Direct2D paints the whole client area

    case WM_SIZE:
        if (target_) target_->Resize(D2D1::SizeU(LOWORD(lparam), HIWORD(lparam)));
        return 0;

    case WM_DPICHANGED: {
        const auto* suggested = reinterpret_cast<const RECT*>(lparam);
        SetWindowPos(window_, nullptr, suggested->left, suggested->top, suggested->right - suggested->left,
                     suggested->bottom - suggested->top, SWP_NOZORDER | SWP_NOACTIVATE);
        if (target_) {
            const float dpi = static_cast<float>(LOWORD(wparam));
            target_->SetDpi(dpi, dpi);
        }
        return 0;
    }

    case WM_DESTROY:
        KillTimer(window_, kClockTimer);
        telemetry_.reset();  // stops and joins the telemetry reader
        monitor_.reset();    // stops and joins the probe thread
        discard_device_resources();
        PostQuitMessage(0);
        return 0;

    default:
        return DefWindowProcW(window_, message, wparam, lparam);
    }
}

HRESULT ViewerApp::create_device_resources() {
    if (target_) return S_OK;

    RECT client{};
    GetClientRect(window_, &client);
    const float dpi = static_cast<float>(GetDpiForWindow(window_));
    const D2D1_RENDER_TARGET_PROPERTIES properties =
        D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT, D2D1::PixelFormat(), dpi, dpi);
    const D2D1_HWND_RENDER_TARGET_PROPERTIES hwnd_properties = D2D1::HwndRenderTargetProperties(
        window_, D2D1::SizeU(static_cast<UINT32>(client.right - client.left),
                             static_cast<UINT32>(client.bottom - client.top)));

    HRESULT hr = d2d_factory_->CreateHwndRenderTarget(properties, hwnd_properties, target_.GetAddressOf());
    if (SUCCEEDED(hr)) hr = target_->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::White), brush_.GetAddressOf());
    if (FAILED(hr)) discard_device_resources();
    return hr;
}

void ViewerApp::discard_device_resources() {
    brush_.Reset();
    target_.Reset();
}

std::vector<std::wstring> ViewerApp::panel_lines() const {
    std::vector<std::wstring> lines;
    if (!monitor_) return lines;

    const gd::viewer::DriverSnapshot snapshot = monitor_->snapshot();
    for (const std::string& line : gd::describe(snapshot.diagnostics)) lines.push_back(widen(line));

    char buffer[128];
    if (snapshot.diagnostics.probe_count != 0) {
        const double age_s =
            std::chrono::duration<double>(std::chrono::steady_clock::now() - snapshot.probed_at).count();
        std::snprintf(buffer, sizeof(buffer), "Last probe: %.1f s ago (F8 to probe now)", age_s);
        lines.push_back(widen(buffer));
    }
    if (telemetry_) {
        for (const std::string& line :
             gd::telemetry::describe(telemetry_->status(), telemetry_->snapshots(), std::chrono::steady_clock::now())) {
            lines.push_back(widen(line));
        }
    }
    std::snprintf(buffer, sizeof(buffer), "Render: %.2f ms per frame", last_render_ms_);
    lines.push_back(widen(buffer));
    return lines;
}

void ViewerApp::render() {
    const auto start = std::chrono::steady_clock::now();
    if (FAILED(create_device_resources())) return;

    const D2D1_SIZE_F size = target_->GetSize();
    const DriverState state = monitor_ ? monitor_->snapshot().diagnostics.state : DriverState::not_checked;
    const std::vector<std::wstring> lines = panel_lines();

    target_->BeginDraw();
    target_->SetTransform(D2D1::Matrix3x2F::Identity());
    target_->Clear(D2D1::ColorF(0.07f, 0.08f, 0.10f));

    brush_->SetColor(D2D1::ColorF(0.33f, 0.36f, 0.42f));
    const std::wstring hint = L"Simulation viewport (Phase 6)";
    target_->DrawText(hint.c_str(), static_cast<UINT32>(hint.size()), hint_format_.Get(),
                      D2D1::RectF(0.0f, 0.0f, size.width, size.height), brush_.Get());

    constexpr float x = 16.0f, y = 16.0f, width = 560.0f, line_height = 21.0f, header = 44.0f;
    const float height = header + line_height * static_cast<float>(lines.size()) + 12.0f;
    const D2D1_ROUNDED_RECT panel = D2D1::RoundedRect(D2D1::RectF(x, y, x + width, y + height), 6.0f, 6.0f);

    brush_->SetColor(D2D1::ColorF(0.12f, 0.14f, 0.17f, 0.94f));
    target_->FillRoundedRectangle(panel, brush_.Get());
    brush_->SetColor(D2D1::ColorF(0.24f, 0.27f, 0.32f));
    target_->DrawRoundedRectangle(panel, brush_.Get(), 1.0f);

    brush_->SetColor(state_color(state));
    target_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x + 20.0f, y + 24.0f), 5.0f, 5.0f), brush_.Get());

    brush_->SetColor(D2D1::ColorF(0.92f, 0.93f, 0.95f));
    const std::wstring title = L"Diagnostics";
    target_->DrawText(title.c_str(), static_cast<UINT32>(title.size()), title_format_.Get(),
                      D2D1::RectF(x + 34.0f, y + 12.0f, x + width - 12.0f, y + 38.0f), brush_.Get());

    brush_->SetColor(D2D1::ColorF(0.78f, 0.80f, 0.84f));
    for (size_t i = 0; i < lines.size(); ++i) {
        const float top = y + header + line_height * static_cast<float>(i);
        target_->DrawText(lines[i].c_str(), static_cast<UINT32>(lines[i].size()), body_format_.Get(),
                          D2D1::RectF(x + 16.0f, top, x + width - 12.0f, top + line_height), brush_.Get());
    }

    if (target_->EndDraw() == D2DERR_RECREATE_TARGET) discard_device_resources();
    last_render_ms_ = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}

}  // namespace

int WINAPI wWinMain(_In_ HINSTANCE instance, _In_opt_ HINSTANCE, _In_ PWSTR, _In_ int show_command) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    ViewerApp app;
    if (!app.initialize(instance, show_command)) {
        MessageBoxW(nullptr, L"The viewer could not initialize Direct2D or create its window.",
                    L"Game Diagnostics Lab", MB_ICONERROR | MB_OK);
        return 1;
    }

    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    return static_cast<int>(message.wParam);
}
