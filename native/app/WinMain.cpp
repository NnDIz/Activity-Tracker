#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wtsapi32.h>
#include <shellapi.h>
#include <memory>
#include <filesystem>
#include <cstdlib>
#include <stdexcept>
#include <chrono>
#include <cwchar>
#include <objbase.h>
#include "WebViewHost.hpp"
#include "../core/ActivityCore.hpp"
#include "../core/ActivityDatabase.hpp"
#include "../platform/windows/WindowsActivityCollector.hpp"

#pragma comment(lib, "Wtsapi32.lib")

namespace {
constexpr wchar_t kWindowClass[] = L"ActivityTracker.MainWindow";
constexpr UINT_PTR kSamplerTimer = 1;
constexpr UINT kSamplerIntervalMs = 1000;
constexpr UINT kTrayMessage = WM_APP + 41;
constexpr UINT kTrayRestore = 4101;
constexpr UINT kTrayToggleTracking = 4102;
constexpr UINT kTrayExit = 4103;
std::unique_ptr<activity::ActivityDatabase> g_database;
std::unique_ptr<activity::SessionTracker> g_tracker;
activity::windows::WindowsActivityCollector g_collector{false};
bool g_started = false;
bool g_stopping = false;
bool g_sessionNotificationsRegistered = false;
bool g_samplingFaulted = false;
bool g_trayAdded = false;
UINT g_taskbarCreatedMessage = 0;
NOTIFYICONDATAW g_tray{};
activity::TimePoint g_lastDurableFlush{};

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

void updateTrayTip() {
    if (!g_trayAdded) return;
    wcscpy_s(g_tray.szTip, g_tracker && !g_tracker->isPaused()
        ? L"Activity Tracker — сбор активен" : L"Activity Tracker — сбор приостановлен");
    Shell_NotifyIconW(NIM_MODIFY, &g_tray);
}
void addTrayIcon(HWND hwnd) {
    g_tray = {};
    g_tray.cbSize = sizeof(g_tray);
    g_tray.hWnd = hwnd;
    g_tray.uID = 1;
    g_tray.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    g_tray.uCallbackMessage = kTrayMessage;
    g_tray.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wcscpy_s(g_tray.szTip, L"Activity Tracker");
    g_trayAdded = Shell_NotifyIconW(NIM_ADD, &g_tray) != FALSE;
    if (g_trayAdded) {
        g_tray.uVersion = NOTIFYICON_VERSION_4;
        Shell_NotifyIconW(NIM_SETVERSION, &g_tray);
        updateTrayTip();
    }
}
void removeTrayIcon() {
    if (g_trayAdded) Shell_NotifyIconW(NIM_DELETE, &g_tray);
    g_trayAdded = false;
}
void restoreWindow(HWND hwnd) {
    ShowWindow(hwnd, SW_SHOW);
    ShowWindow(hwnd, SW_RESTORE);
    SetForegroundWindow(hwnd);
}
void showTrayMenu(HWND hwnd) {
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    AppendMenuW(menu, MF_STRING, kTrayRestore, L"Открыть Activity Tracker");
    AppendMenuW(menu, MF_STRING, kTrayToggleTracking,
        g_tracker && !g_tracker->isPaused() ? L"Приостановить сбор" : L"Возобновить сбор");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kTrayExit, L"Выход");
    POINT point{};
    GetCursorPos(&point);
    SetForegroundWindow(hwnd);
    TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, point.x, point.y, 0, hwnd, nullptr);
    DestroyMenu(menu);
}
void sampleActivity() {
    if (!g_tracker || g_stopping || g_samplingFaulted) return;
    const auto now = activity::Clock::now();
    const auto sample = g_collector.sample();
    if (!g_started) {
        g_tracker->start(now, sample.foreground);
        g_started = true;
    } else {
        g_tracker->foregroundChanged(sample.foreground, now);
    }
    g_tracker->tick(now, sample.idleDuration);
    // Bound data loss after an unexpected process termination without writing one row per second.
    if (g_lastDurableFlush == activity::TimePoint{} || now - g_lastDurableFlush >= std::chrono::seconds(60)) {
        g_tracker->flush(now);
        g_lastDurableFlush = now;
    }
}

void handleSamplingFailure(HWND hwnd, const wchar_t* message) {
    if (g_samplingFaulted) return;
    g_samplingFaulted = true;
    KillTimer(hwnd, kSamplerTimer);
    ActivityWebViewHost::instance().reportTrackingFailure(message);
}

LRESULT CALLBACK windowProcedure(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    if (g_taskbarCreatedMessage != 0 && message == g_taskbarCreatedMessage) {
        g_trayAdded = false;
        addTrayIcon(hwnd); // Explorer may restart; restore the notification-area icon.
        return 0;
    }
    switch (message) {
    case WM_CREATE:
        try {
            const auto dataDirectory = localDataDirectory();
            std::filesystem::create_directories(dataDirectory);
            g_database = std::make_unique<activity::ActivityDatabase>(dataDirectory / L"activity.sqlite3");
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
            ActivityWebViewHost::instance().initialize(hwnd, dataDirectory, g_tracker.get());
            addTrayIcon(hwnd);
        } catch (const std::exception&) {
            KillTimer(hwnd, kSamplerTimer);
            if (g_sessionNotificationsRegistered) {
                WTSUnRegisterSessionNotification(hwnd);
                g_sessionNotificationsRegistered = false;
            }
            ActivityWebViewHost::instance().shutdown();
            g_tracker.reset();
            g_database.reset();
            MessageBoxW(hwnd, L"Не удалось инициализировать Activity Tracker. Проверьте доступ к локальному хранилищу и повторите запуск.", L"Activity Tracker", MB_ICONERROR | MB_OK);
            return -1;
        }
        return 0;
    case WM_TIMER:
        if (wParam == kSamplerTimer) {
            try { sampleActivity(); }
            catch (const std::exception&) {
                handleSamplingFailure(hwnd, L"Сбор активности остановлен: не удалось сохранить данные в локальную базу. Перезапустите приложение после проверки свободного места и доступа к диску.");
            }
        }
        return 0;
    case WM_WTSSESSION_CHANGE:
        if (g_tracker && !g_samplingFaulted) {
            try {
                const auto now = activity::Clock::now();
                if (wParam == WTS_SESSION_LOCK) g_tracker->locked(now);
                else if (wParam == WTS_SESSION_UNLOCK) g_tracker->unlocked(now);
            } catch (const std::exception&) {
                handleSamplingFailure(hwnd, L"Сбор активности остановлен: не удалось сохранить переход состояния сеанса.");
            }
        }
        return 0;
    case WM_POWERBROADCAST:
        if (g_tracker && !g_samplingFaulted) {
            try {
                const auto now = activity::Clock::now();
                if (wParam == PBT_APMSUSPEND) g_tracker->suspending(now);
                else if (wParam == PBT_APMRESUMEAUTOMATIC || wParam == PBT_APMRESUMESUSPEND) {
                    g_tracker->resumed(now);
                    sampleActivity();
                }
            } catch (const std::exception&) {
                handleSamplingFailure(hwnd, L"Сбор активности остановлен: ошибка при обработке перехода питания Windows.");
            }
        }
        return TRUE;
    case WM_SIZE:
        if (wParam == SIZE_MINIMIZED && g_trayAdded) { ShowWindow(hwnd, SW_HIDE); return 0; }
        ActivityWebViewHost::instance().resize(LOWORD(lParam), HIWORD(lParam));
        return 0;
    case WM_CLOSE:
        if (g_trayAdded) { ShowWindow(hwnd, SW_HIDE); return 0; }
        DestroyWindow(hwnd);
        return 0;
    case kTrayMessage:
        if (lParam == WM_LBUTTONDBLCLK || lParam == NIN_SELECT || lParam == NIN_KEYSELECT)
            restoreWindow(hwnd);
        else if (lParam == WM_RBUTTONUP || lParam == WM_CONTEXTMENU)
            showTrayMenu(hwnd);
        return 0;
    case WM_COMMAND:
        if (LOWORD(wParam) == kTrayRestore) { restoreWindow(hwnd); return 0; }
        if (LOWORD(wParam) == kTrayToggleTracking && g_tracker && !g_samplingFaulted) {
            if (g_tracker->isPaused()) g_tracker->resumeTracking(activity::Clock::now());
            else g_tracker->pause(activity::Clock::now());
            updateTrayTip();
            ActivityWebViewHost::instance().notifyTrackingState();
            return 0;
        }
        if (LOWORD(wParam) == kTrayExit) { DestroyWindow(hwnd); return 0; }
        break;
    case WM_GETMINMAXINFO: {
        auto* info = reinterpret_cast<MINMAXINFO*>(lParam);
        info->ptMinTrackSize.x = 900;
        info->ptMinTrackSize.y = 620;
        return 0;
    }
    case WM_DESTROY:
        g_stopping = true;
        removeTrayIcon();
        KillTimer(hwnd, kSamplerTimer);
        if (g_sessionNotificationsRegistered) WTSUnRegisterSessionNotification(hwnd);
        if (g_tracker) {
            try { g_tracker->flush(activity::Clock::now()); }
            catch (const std::exception&) {
                MessageBoxW(hwnd, L"Не удалось сохранить последний интервал активности перед закрытием.", L"Activity Tracker", MB_ICONWARNING | MB_OK);
            }
        }
        ActivityWebViewHost::instance().shutdown();
        g_tracker.reset();
        g_database.reset();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR commandLine, int showCommand) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    g_taskbarCreatedMessage = RegisterWindowMessageW(L"TaskbarCreated");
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
    const bool startMinimized = commandLine && wcsstr(commandLine, L"--minimized") != nullptr;
    ShowWindow(hwnd, startMinimized ? SW_HIDE : showCommand);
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
