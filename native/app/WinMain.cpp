#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wtsapi32.h>
#include <memory>
#include <filesystem>
#include <cstdlib>
#include <stdexcept>
#include <chrono>
#include <objbase.h>
#include "WebViewHost.hpp"
#include "../core/ActivityCore.hpp"
#include "../core/ActivityDatabase.hpp"
#include "../platform/windows/WindowsActivityCollector.hpp"

#pragma comment(lib, "Shcore.lib")
#pragma comment(lib, "Wtsapi32.lib")

namespace {
constexpr wchar_t kWindowClass[] = L"ActivityTracker.MainWindow";
constexpr UINT_PTR kSamplerTimer = 1;
constexpr UINT kSamplerIntervalMs = 1000;
std::unique_ptr<activity::ActivityDatabase> g_database;
std::unique_ptr<activity::SessionTracker> g_tracker;
activity::windows::WindowsActivityCollector g_collector{false};
bool g_started = false;
bool g_stopping = false;
bool g_sessionNotificationsRegistered = false;

std::filesystem::path localDataDirectory() {
    wchar_t* raw = nullptr;
    size_t length = 0;
    if (_wdupenv_s(&raw, &length, L"LOCALAPPDATA") != 0 || !raw || length == 0) {
        if (raw) free(raw);
        throw std::runtime_error("LOCALAPPDATA is unavailable");
    }
    std::filesystem::path root(raw);
    free(raw);
    return root / L"ActivityTracker";
}

void sampleActivity() {
    if (!g_tracker || g_stopping) return;
    const auto now = activity::Clock::now();
    const auto sample = g_collector.sample();
    if (!g_started) {
        g_tracker->start(now, sample.foreground);
        g_started = true;
    } else {
        g_tracker->foregroundChanged(sample.foreground, now);
    }
    g_tracker->tick(now, sample.idleDuration);
}

LRESULT CALLBACK windowProcedure(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_CREATE:
        try {
            std::filesystem::create_directories(localDataDirectory());
            g_database = std::make_unique<activity::ActivityDatabase>(localDataDirectory() / L"activity.sqlite3");
            g_tracker = std::make_unique<activity::SessionTracker>(
                std::chrono::minutes(5),
                [](const activity::Segment& segment) { if (g_database) g_database->append(segment); });
            g_sessionNotificationsRegistered = WTSRegisterSessionNotification(hwnd, NOTIFY_FOR_THIS_SESSION) != FALSE;
            if (!g_sessionNotificationsRegistered) {
                MessageBoxW(hwnd, L"Windows не разрешила получать события блокировки сеанса. Время блокировки может учитываться неточно.",
                            L"Activity Tracker", MB_ICONWARNING | MB_OK);
            }
            if (SetTimer(hwnd, kSamplerTimer, kSamplerIntervalMs, nullptr) == 0)
                throw std::runtime_error("Unable to start activity sampling timer");
            sampleActivity();
            ActivityWebViewHost::instance().initialize(hwnd, localDataDirectory(), g_tracker.get());
        } catch (const std::exception&) {
            MessageBoxW(hwnd, L"Не удалось инициализировать локальное хранилище Activity Tracker.", L"Activity Tracker", MB_ICONERROR | MB_OK);
            return -1;
        }
        return 0;
    case WM_TIMER:
        if (wParam == kSamplerTimer) sampleActivity();
        return 0;
    case WM_WTSSESSION_CHANGE:
        if (g_tracker) {
            const auto now = activity::Clock::now();
            if (wParam == WTS_SESSION_LOCK) g_tracker->locked(now);
            else if (wParam == WTS_SESSION_UNLOCK) g_tracker->unlocked(now);
        }
        return 0;
    case WM_POWERBROADCAST:
        if (g_tracker) {
            const auto now = activity::Clock::now();
            if (wParam == PBT_APMSUSPEND) g_tracker->suspending(now);
            else if (wParam == PBT_APMRESUMEAUTOMATIC || wParam == PBT_APMRESUMESUSPEND) {
                g_tracker->resumed(now);
                sampleActivity();
            }
        }
        return TRUE;
    case WM_SIZE:
        ActivityWebViewHost::instance().resize(LOWORD(lParam), HIWORD(lParam));
        return 0;
    case WM_GETMINMAXINFO: {
        auto* info = reinterpret_cast<MINMAXINFO*>(lParam);
        info->ptMinTrackSize.x = 900;
        info->ptMinTrackSize.y = 620;
        return 0;
    }
    case WM_DESTROY:
        g_stopping = true;
        KillTimer(hwnd, kSamplerTimer);
        if (g_sessionNotificationsRegistered) WTSUnRegisterSessionNotification(hwnd);
        if (g_tracker) g_tracker->flush(activity::Clock::now());
        ActivityWebViewHost::instance().shutdown();
        g_tracker.reset();
        g_database.reset();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int showCommand) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const HRESULT comResult = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(comResult)) return 1;

    WNDCLASSEXW wc{sizeof(WNDCLASSEXW)};
    wc.lpfnWndProc = windowProcedure;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    wc.lpszClassName = kWindowClass;
    if (!RegisterClassExW(&wc)) {
        CoUninitialize();
        return 1;
    }

    HWND hwnd = CreateWindowExW(0, kWindowClass, L"Activity Tracker",
        WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 1360, 900,
        nullptr, nullptr, instance, nullptr);
    if (!hwnd) {
        CoUninitialize();
        return 1;
    }
    ShowWindow(hwnd, showCommand);
    UpdateWindow(hwnd);

    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    CoUninitialize();
    return static_cast<int>(message.wParam);
}
#endif // _WIN32
