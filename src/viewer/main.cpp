// Viewer: Win32 window with a Direct2D/DirectWrite simulation viewport and
// diagnostics panel. Shows the optional driver's status (Phase 4), the SimHost
// telemetry link (Phase 5), and the interpolated scene with annotations
// (Phase 6). Keys: F1 boxes, F2 labels, F3 health bars, F4 team filter,
// F8 re-probe the driver.

#include "driver_monitor.hpp"
#include "frame_stats.hpp"
#include "scene_renderer.hpp"

#include <shellapi.h>

#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <cwchar>

#include "device_status.hpp"
#include "gd_telemetry_protocol.h"
#include "scene_view.hpp"
#include "simulation.hpp"  // default arena size for the ground grid
#include "targeting.hpp"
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

// Command line (profiling and automation):
//   --stats PATH       write one CSV row per second (see frame_stats.hpp)
//   --exit-after SECS  close cleanly after this many seconds
//   --fullscreen       borderless window covering the primary monitor
struct LaunchOptions {
    std::wstring stats_path;
    double exit_after_s = 0.0;
    bool fullscreen = false;
};

bool parse_launch_options(LaunchOptions& options) {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv == nullptr) return false;
    bool ok = true;
    for (int i = 1; i < argc && ok; ++i) {
        const std::wstring arg = argv[i];
        if (arg == L"--stats" && i + 1 < argc) {
            options.stats_path = argv[++i];
        } else if (arg == L"--exit-after" && i + 1 < argc) {
            wchar_t* end = nullptr;
            options.exit_after_s = std::wcstod(argv[++i], &end);
            ok = end != nullptr && *end == L'\0' && options.exit_after_s > 0.0 && options.exit_after_s <= 86400.0;
        } else if (arg == L"--fullscreen") {
            options.fullscreen = true;
        } else {
            ok = false;
        }
    }
    LocalFree(argv);
    return ok;
}

class ViewerApp {
public:
    bool initialize(HINSTANCE instance, int show_command, const LaunchOptions& options);
    [[nodiscard]] HANDLE frame_timer() const noexcept { return frame_timer_.get(); }
    void on_frame_timer() { InvalidateRect(window_, nullptr, FALSE); }

private:
    [[nodiscard]] std::chrono::steady_clock::duration frame_period() const;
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
    ComPtr<IDWriteTextFormat> label_format_;
    ComPtr<ID2D1HwndRenderTarget> target_;
    ComPtr<ID2D1SolidColorBrush> brush_;
    std::unique_ptr<DriverMonitor> monitor_;
    std::unique_ptr<gd::telemetry::TelemetryMonitor> telemetry_;
    gd::viewer::ViewOptions view_options_;
    gd::UniqueHandle frame_timer_;
    bool animating_ = false;
    int panel_mode_ = 0;  // 0 full, 1 compact, 2 hidden (F6)
    gd::target::Config target_config_;
    gd::target::ReticleSmoother reticle_;
    bool targeting_debug_ = false;  // F5
    std::string target_line_ = "Target: none";
    double last_render_ms_ = 0.0;
    double frame_interval_ms_ = 0.0;  // smoothed time between presented frames
    std::chrono::steady_clock::time_point last_frame_{};
    std::chrono::steady_clock::time_point next_frame_{};  // fixed-cadence frame deadline
    gd::viewer::FrameStats stats_;
    double exit_after_s_ = 0.0;
    std::chrono::steady_clock::time_point started_ = std::chrono::steady_clock::now();
};

bool ViewerApp::initialize(HINSTANCE instance, int show_command, const LaunchOptions& options) {
    if (!options.stats_path.empty() && !stats_.open(options.stats_path)) return false;
    exit_after_s_ = options.exit_after_s;

    HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    if (timer == nullptr) timer = CreateWaitableTimerExW(nullptr, nullptr, 0, TIMER_ALL_ACCESS);
    if (timer == nullptr) return false;
    frame_timer_.reset(timer);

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
        FAILED(make_format(15.0f, DWRITE_FONT_WEIGHT_NORMAL, hint_format_)) ||
        FAILED(make_format(12.0f, DWRITE_FONT_WEIGHT_NORMAL, label_format_))) {
        return false;
    }
    label_format_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
    label_format_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_FAR);
    label_format_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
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

    // 1280x720 DIPs, but no more than 90% of the primary monitor's work area
    // (at 200% scaling a 1080p screen has only 960x540 DIPs).
    const UINT dpi = GetDpiForSystem();
    int client_width = MulDiv(1280, static_cast<int>(dpi), 96);
    int client_height = MulDiv(720, static_cast<int>(dpi), 96);
    MONITORINFO monitor{sizeof(monitor)};
    if (GetMonitorInfoW(MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY), &monitor)) {
        RECT frame{0, 0, 0, 0};
        AdjustWindowRectExForDpi(&frame, WS_OVERLAPPEDWINDOW, FALSE, 0, dpi);
        const int work_width = static_cast<int>(monitor.rcWork.right - monitor.rcWork.left);
        const int work_height = static_cast<int>(monitor.rcWork.bottom - monitor.rcWork.top);
        const int frame_width = static_cast<int>(frame.right - frame.left);
        const int frame_height = static_cast<int>(frame.bottom - frame.top);
        client_width = std::min(client_width, work_width * 9 / 10 - frame_width);
        client_height = std::min(client_height, work_height * 9 / 10 - frame_height);
    }
    RECT bounds{0, 0, std::max(client_width, 320), std::max(client_height, 240)};
    AdjustWindowRectExForDpi(&bounds, WS_OVERLAPPEDWINDOW, FALSE, 0, dpi);

    if (options.fullscreen) {
        const RECT& m = monitor.rcMonitor;
        window_ = CreateWindowExW(0, kWindowClass, L"Game Diagnostics Lab - Viewer", WS_POPUP, m.left, m.top,
                                  m.right - m.left, m.bottom - m.top, nullptr, nullptr, instance, this);
    } else {
        window_ = CreateWindowExW(0, kWindowClass, L"Game Diagnostics Lab - Viewer", WS_OVERLAPPEDWINDOW,
                                  CW_USEDEFAULT, CW_USEDEFAULT, bounds.right - bounds.left,
                                  bounds.bottom - bounds.top, nullptr, nullptr, instance, this);
    }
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
        if (exit_after_s_ > 0.0 &&
            std::chrono::duration<double>(std::chrono::steady_clock::now() - started_).count() >= exit_after_s_) {
            DestroyWindow(window_);  // same clean path as closing the window
            return 0;
        }
        if (!animating_) InvalidateRect(window_, nullptr, FALSE);  // the frame timer drives redraws while animating
        return 0;

    case WM_KEYUP:
        if (wparam == VK_ESCAPE && exit_after_s_ == 0.0 && (GetWindowLongW(window_, GWL_STYLE) & WS_POPUP)) {
            DestroyWindow(window_);  // Esc leaves borderless fullscreen
        }
        return 0;

    case WM_KEYDOWN:
        switch (wparam) {
        case VK_F1: view_options_.boxes = !view_options_.boxes; break;
        case VK_F2: view_options_.labels = !view_options_.labels; break;
        case VK_F3: view_options_.health = !view_options_.health; break;
        case VK_F4: view_options_.team = static_cast<std::uint16_t>((view_options_.team + 1) % 3); break;
        case VK_F5: targeting_debug_ = !targeting_debug_; break;
        case VK_F6: panel_mode_ = (panel_mode_ + 1) % 3; break;  // full, compact, hidden
        case VK_F8: if (monitor_) monitor_->probe_now(); break;
        default: return DefWindowProcW(window_, message, wparam, lparam);
        }
        InvalidateRect(window_, nullptr, FALSE);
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

    if (panel_mode_ == 1) {  // compact: link state and frame rate only
        if (telemetry_) {
            const auto described = gd::telemetry::describe(telemetry_->status(), telemetry_->snapshots(),
                                                           std::chrono::steady_clock::now());
            if (!described.empty()) lines.push_back(widen(described.front()));
        }
        char compact[96];
        std::snprintf(compact, sizeof(compact), "%.0f fps  (F6: hide panel)",
                      frame_interval_ms_ > 0.0 ? 1000.0 / frame_interval_ms_ : 0.0);
        lines.push_back(widen(compact));
        return lines;
    }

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
    const char* team = view_options_.team == 0 ? "all" : (view_options_.team == 1 ? "red" : "blue");
    std::snprintf(buffer, sizeof(buffer), "View: F1 boxes %s  F2 labels %s  F3 health %s  F4 team %s  F6 panel",
                  view_options_.boxes ? "on" : "off", view_options_.labels ? "on" : "off",
                  view_options_.health ? "on" : "off", team);
    lines.push_back(widen(buffer));
    std::snprintf(buffer, sizeof(buffer), "%s  (F5 debug %s)", target_line_.c_str(), targeting_debug_ ? "on" : "off");
    lines.push_back(widen(buffer));
    const double fps = frame_interval_ms_ > 0.0 ? 1000.0 / frame_interval_ms_ : 0.0;
    std::snprintf(buffer, sizeof(buffer), "Render: %.2f ms per frame, %.0f fps", last_render_ms_, fps);
    lines.push_back(widen(buffer));
    return lines;
}

void ViewerApp::render() {
    const auto start = std::chrono::steady_clock::now();
    if (FAILED(create_device_resources())) return;

    const D2D1_SIZE_F size = target_->GetSize();
    const DriverState state = monitor_ ? monitor_->snapshot().diagnostics.state : DriverState::not_checked;
    const gd::telemetry::SnapshotPair pair = telemetry_ ? telemetry_->snapshots() : gd::telemetry::SnapshotPair{};
    const gd::telemetry::TelemetryStatus link = telemetry_ ? telemetry_->status() : gd::telemetry::TelemetryStatus{};
    const std::vector<std::wstring> lines = panel_lines();

    target_->BeginDraw();
    target_->SetTransform(D2D1::Matrix3x2F::Identity());
    target_->Clear(D2D1::ColorF(0.07f, 0.08f, 0.10f));

    if (pair.latest) {
        // Render one snapshot interval behind, blending the two newest snapshots.
        const double since_latest = std::chrono::duration<double>(start - link.last_received).count();
        const float alpha = pair.previous ? gd::view::interpolation_alpha(pair.previous->ticks, pair.latest->ticks,
                                                                          since_latest)
                                          : 1.0f;
        const gd::view::RenderFrame frame = gd::view::interpolate(pair.previous.get(), *pair.latest, alpha);
        const gd::view::Viewport viewport = gd::view::letterbox(size.width, size.height, frame.aspect);
        gd::viewer::SceneRenderer::draw(target_.Get(), brush_.Get(), label_format_.Get(), frame, viewport,
                                        view_options_, gd::sim::Config{}.arena_half_extent);

        // Targeting on the interpolated frame; follows the F4 team filter.
        // Time-based smoothing uses the real time since the previous frame.
        target_config_.team = view_options_.team;
        const gd::target::Selection selection = gd::target::select(frame, target_config_);
        std::optional<gd::target::Vec2> goal;
        if (selection.target) goal = gd::target::to_ndc(selection.target->aim_point, frame.view_projection);
        const float dt = last_frame_ == std::chrono::steady_clock::time_point{}
                             ? 0.0f
                             : std::clamp(std::chrono::duration<float>(start - last_frame_).count(), 0.0f, 0.1f);
        reticle_.update(goal, target_config_.smoothing_lambda, dt);
        gd::viewer::SceneRenderer::draw_targeting(target_.Get(), brush_.Get(), label_format_.Get(), frame, viewport,
                                                  selection, reticle_, target_config_, targeting_debug_);

        target_line_ = "Target: none";
        if (selection.target) {
            for (const gd::view::RenderEntity& e : frame.entities) {
                if (e.id != selection.target->id) continue;
                char text[128];
                std::snprintf(text, sizeof(text), "Target: %s  %.1f deg  %.0f m  (%zu in %.0f deg cone)",
                              e.name.c_str(), static_cast<double>(selection.target->angle * 57.29578f),
                              static_cast<double>(selection.target->distance), selection.candidates.size(),
                              static_cast<double>(target_config_.half_angle * 57.29578f));
                target_line_ = text;
                break;
            }
        }

        if (since_latest > 0.5) {
            wchar_t stale[96];
            std::swprintf(stale, 96, L"Telemetry stale: last snapshot %.1f s ago", since_latest);
            const D2D1_RECT_F banner =
                D2D1::RectF(viewport.x, viewport.y + viewport.height - 44.0f, viewport.x + viewport.width,
                            viewport.y + viewport.height - 12.0f);
            brush_->SetColor(D2D1::ColorF(0.95f, 0.70f, 0.25f));
            target_->DrawText(stale, static_cast<UINT32>(wcslen(stale)), hint_format_.Get(), banner, brush_.Get());
        }
    } else {
        brush_->SetColor(D2D1::ColorF(0.33f, 0.36f, 0.42f));
        const std::wstring hint = L"Waiting for SimHost telemetry...";
        target_->DrawText(hint.c_str(), static_cast<UINT32>(hint.size()), hint_format_.Get(),
                          D2D1::RectF(0.0f, 0.0f, size.width, size.height), brush_.Get());
    }

    if (panel_mode_ != 2) {
        constexpr float x = 16.0f, y = 16.0f, line_height = 21.0f, header = 44.0f;
        const float width = panel_mode_ == 1 ? 440.0f : 600.0f;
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
    }

    if (target_->EndDraw() == D2DERR_RECREATE_TARGET) discard_device_resources();

    const auto end = std::chrono::steady_clock::now();
    last_render_ms_ = std::chrono::duration<double, std::milli>(end - start).count();
    double interval = 0.0;
    if (last_frame_ != std::chrono::steady_clock::time_point{}) {
        interval = std::chrono::duration<double, std::milli>(end - last_frame_).count();
        frame_interval_ms_ = frame_interval_ms_ == 0.0 ? interval : frame_interval_ms_ * 0.9 + interval * 0.1;
    }
    last_frame_ = end;
    if (stats_.active()) {
        stats_.add_frame(last_render_ms_, interval);
        stats_.maybe_flush(link, pair.latest ? pair.latest->entities.size() : 0);
    }

    // Animate while telemetry flows, one frame per display refresh: the HWND
    // render target does not block on vertical blank under DWM, so the next
    // frame is scheduled on a high-resolution timer that the message loop
    // waits on. Otherwise the 250 ms clock timer and update messages suffice.
    animating_ = link.state == gd::telemetry::LinkState::connected && !IsIconic(window_);
    if (animating_) {
        // Fixed cadence: advance the deadline by one period instead of
        // scheduling from this frame's start, so timer overshoot does not
        // accumulate (measured 58.7 fps on a 60 Hz display before this).
        // Resynchronise after a stall of more than one period.
        const auto period = frame_period();
        const auto now = std::chrono::steady_clock::now();
        next_frame_ = next_frame_ + period;
        if (next_frame_ < now || next_frame_ > now + 2 * period) next_frame_ = now + period;
        const auto wait = std::chrono::duration_cast<std::chrono::nanoseconds>(next_frame_ - now);
        LARGE_INTEGER due{};
        due.QuadPart = -std::max<long long>(1, wait.count() / 100);
        SetWaitableTimer(frame_timer_.get(), &due, 0, nullptr, nullptr, FALSE);
    }
}

std::chrono::steady_clock::duration ViewerApp::frame_period() const {
    int hz = 60;
    if (HDC dc = GetDC(window_)) {
        hz = GetDeviceCaps(dc, VREFRESH);
        ReleaseDC(window_, dc);
    }
    if (hz < 30 || hz > 360) hz = 60;  // 0/1 mean "hardware default"
    return std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(1.0 / hz));
}

}  // namespace

int WINAPI wWinMain(_In_ HINSTANCE instance, _In_opt_ HINSTANCE, _In_ PWSTR, _In_ int show_command) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    LaunchOptions options;
    if (!parse_launch_options(options)) {
        MessageBoxW(nullptr, L"Usage: Viewer [--stats PATH] [--exit-after SECONDS] [--fullscreen]",
                    L"Game Diagnostics Lab", MB_ICONERROR | MB_OK);
        return 64;
    }

    ViewerApp app;
    if (!app.initialize(instance, show_command, options)) {
        MessageBoxW(nullptr, L"The viewer could not initialize Direct2D or create its window.",
                    L"Game Diagnostics Lab", MB_ICONERROR | MB_OK);
        return 1;
    }

    // Message loop that also wakes for the frame timer.
    HANDLE frame_timer = app.frame_timer();
    for (;;) {
        const DWORD wait = MsgWaitForMultipleObjectsEx(1, &frame_timer, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        if (wait == WAIT_OBJECT_0) app.on_frame_timer();
        MSG message{};
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            if (message.message == WM_QUIT) return static_cast<int>(message.wParam);
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }
}
