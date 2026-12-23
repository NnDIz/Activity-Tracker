#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "WebViewHost.hpp"
#include "../core/ActivityCore.hpp"
#include "../core/ActivityDatabase.hpp"
#include <WebView2.h>
#include <wrl.h>
#include <nlohmann/json.hpp>
#include <windows.h>
#include <algorithm>
#include <chrono>
#include <set>
#include <string>
#include <vector>

using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;
using json = nlohmann::json;

namespace {
std::wstring moduleDirectory() {
    std::vector<wchar_t> buffer(32768);
    const DWORD length = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    if (length == 0 || length >= buffer.size()) throw std::runtime_error("Cannot locate application directory");
    return std::filesystem::path(std::wstring(buffer.data(), length)).parent_path().wstring();
}
std::string toUtf8(const wchar_t* value) {
    if (!value) return {};
    const int length = static_cast<int>(wcslen(value));
    if (!length) return {};
    const int bytes = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value, length, nullptr, 0, nullptr, nullptr);
    if (bytes <= 0) return {};
    std::string result(static_cast<std::size_t>(bytes), '\0');
    WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value, length, result.data(), bytes, nullptr, nullptr);
    return result;
}
std::wstring toWide(const std::string& value) {
    if (value.empty()) return {};
    const int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()), nullptr, 0);
    if (count <= 0) return {};
    std::wstring result(static_cast<std::size_t>(count), L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()), result.data(), count);
    return result;
}
std::string durationLabel(std::chrono::milliseconds duration) {
    const auto total = std::max<std::int64_t>(0, duration.count()) / 60000;
    const auto hours = total / 60;
    const auto minutes = total % 60;
    if (hours == 0) return std::to_string(minutes) + " мин";
    return std::to_string(hours) + " ч " + std::to_string(minutes) + " мин";
}
}

struct ActivityWebViewHost::Impl {
    HWND parent{};
    std::filesystem::path dataDirectory;
    ComPtr<ICoreWebView2Environment> environment;
    ComPtr<ICoreWebView2Controller> controller;
    ComPtr<ICoreWebView2> webview;
    bool tracking{true};
    static constexpr std::size_t maxMessageBytes = 16 * 1024;

    void post(const json& value) {
        if (!webview) return;
        const auto encoded = toWide(value.dump());
        webview->PostWebMessageAsJson(encoded.c_str());
    }
    void reply(const std::string& id, const json& payload) {
        post(json{{"version", 1}, {"id", id}, {"payload", payload}});
    }
    void fail(const std::string& id, const std::string& message) {
        post(json{{"version", 1}, {"id", id}, {"error", message}});
    }
    json statistics(const std::string& period) {
        using namespace activity;
        const auto now = Clock::now();
        TimePoint from = now - std::chrono::hours(24);
        if (period == "week") from = now - std::chrono::hours(24 * 7);
        else if (period == "month") from = now - std::chrono::hours(24 * 30);
        else if (period != "today") throw std::invalid_argument("Недопустимый период статистики");
        ActivityDatabase database(dataDirectory / L"activity.sqlite3");
        const auto segments = database.load(from, now);
        std::chrono::milliseconds active{0}, idle{0}, locked{0}, sleep{0};
        std::set<std::string> apps;
        std::size_t activeSessions = 0;
        bool inActive = false;
        for (const auto& segment : segments) {
            const auto duration = std::chrono::duration_cast<std::chrono::milliseconds>(segment.duration());
            switch (segment.state) {
            case State::Active:
                active += duration;
                if (!inActive) ++activeSessions;
                inActive = true;
                if (segment.processName && !segment.processName->empty()) apps.insert(*segment.processName);
                break;
            case State::Idle: idle += duration; inActive = false; break;
            case State::Locked: locked += duration; inActive = false; break;
            case State::Sleep: sleep += duration; inActive = false; break;
            }
        }
        const auto avg = activeSessions ? active / static_cast<std::int64_t>(activeSessions) : std::chrono::milliseconds{0};
        return json{
            {"active", durationLabel(active)}, {"idle", durationLabel(idle)},
            {"appCount", apps.size()}, {"averageSession", durationLabel(avg)},
            {"work", durationLabel(active)}, {"locked", durationLabel(locked)},
            {"sleep", durationLabel(sleep)},
            {"details", {{"active", "Сумма сохранённых активных сегментов"},
                         {"idle", "Сумма сохранённых периодов бездействия"},
                         {"apps", "Уникальные имена процессов"}}}
        };
    }
    void handle(const json& message) {
        std::string id;
        try {
            if (!message.is_object()) throw std::invalid_argument("Сообщение должно быть JSON-объектом");
            if (message.dump().size() > maxMessageBytes) throw std::invalid_argument("Сообщение превышает допустимый размер");
            if (!message.contains("version") || message.at("version") != 1) throw std::invalid_argument("Версия протокола не поддерживается");
            if (message.contains("id") && message.at("id").is_string()) id = message.at("id").get<std::string>();
            const auto type = message.value("type", std::string{});
            const json payload = message.value("payload", json::object());
            if (type == "ui.ready") {
                post(json{{"version", 1}, {"type", "host.ready"},
                          {"payload", {{"tracking", tracking}, {"version", "0.1.0"}}}});
                return;
            }
            if (id.empty() || id.size() > 64) throw std::invalid_argument("Некорректный идентификатор запроса");
            if (type == "stats.get") {
                const auto period = payload.value("period", std::string("today"));
                reply(id, statistics(period));
            } else if (type == "tracking.pause" || type == "tracking.resume") {
                tracking = type == "tracking.resume";
                reply(id, json{{"tracking", tracking}, {"version", "0.1.0"}});
                post(json{{"version", 1}, {"type", "tracking.state"}, {"payload", {{"tracking", tracking}}}});
            } else {
                fail(id, "Эта команда пока не реализована.");
            }
        } catch (const std::exception& error) {
            if (!id.empty()) fail(id, error.what());
        }
    }
    void createController() {
        environment->CreateCoreWebView2Controller(parent,
            Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
                [this](HRESULT result, ICoreWebView2Controller* created) -> HRESULT {
                    if (FAILED(result) || !created) return result;
                    controller = created;
                    controller->get_CoreWebView2(&webview);
                    RECT bounds{};
                    GetClientRect(parent, &bounds);
                    controller->put_Bounds(bounds);
                    ComPtr<ICoreWebView2Settings> settings;
                    webview->get_Settings(&settings);
                    if (settings) {
                        settings->put_AreDevToolsEnabled(FALSE);
                        settings->put_AreDefaultContextMenusEnabled(FALSE);
                        settings->put_IsStatusBarEnabled(FALSE);
                        settings->put_IsZoomControlEnabled(TRUE);
                    }
                    webview->SetVirtualHostNameToFolderMapping(
                        L"appassets.local", (std::filesystem::path(moduleDirectory()) / L"ui").c_str(),
                        COREWEBVIEW2_HOST_RESOURCE_ACCESS_KIND_DENY_CORS);
                    webview->add_NavigationStarting(
                        Callback<ICoreWebView2NavigationStartingEventHandler>(
                            [](ICoreWebView2*, ICoreWebView2NavigationStartingEventArgs* args) -> HRESULT {
                                LPWSTR uri = nullptr;
                                if (SUCCEEDED(args->get_Uri(&uri))) {
                                    const std::wstring address(uri ? uri : L"");
                                    CoTaskMemFree(uri);
                                    if (address.rfind(L"https://appassets.local/", 0) != 0) args->put_Cancel(TRUE);
                                } else args->put_Cancel(TRUE);
                                return S_OK;
                            }).Get(), nullptr);
                    webview->add_NewWindowRequested(
                        Callback<ICoreWebView2NewWindowRequestedEventHandler>(
                            [](ICoreWebView2*, ICoreWebView2NewWindowRequestedEventArgs* args) -> HRESULT {
                                return args->put_Handled(TRUE);
                            }).Get(), nullptr);
                    webview->add_PermissionRequested(
                        Callback<ICoreWebView2PermissionRequestedEventHandler>(
                            [](ICoreWebView2*, ICoreWebView2PermissionRequestedEventArgs* args) -> HRESULT {
                                return args->put_State(COREWEBVIEW2_PERMISSION_STATE_DENY);
                            }).Get(), nullptr);
                    webview->add_WebMessageReceived(
                        Callback<ICoreWebView2WebMessageReceivedEventHandler>(
                            [this](ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs* args) -> HRESULT {
                                LPWSTR raw = nullptr;
                                if (FAILED(args->get_WebMessageAsJson(&raw)) || !raw) return S_OK;
                                const std::string message = toUtf8(raw);
                                CoTaskMemFree(raw);
                                try { handle(json::parse(message)); }
                                catch (const std::exception&) { /* malformed messages are ignored */ }
                                return S_OK;
                            }).Get(), nullptr);
                    webview->Navigate(L"https://appassets.local/index.html");
                    return S_OK;
                }).Get());
    }
};

ActivityWebViewHost::ActivityWebViewHost() : impl_(std::make_unique<Impl>()) {}
ActivityWebViewHost::~ActivityWebViewHost() = default;
ActivityWebViewHost& ActivityWebViewHost::instance() {
    static ActivityWebViewHost host;
    return host;
}
void ActivityWebViewHost::initialize(HWND parent, const std::filesystem::path& dataDirectory) {
    impl_->parent = parent;
    impl_->dataDirectory = dataDirectory;
    const auto userData = (dataDirectory / L"WebView2").wstring();
    CreateCoreWebView2EnvironmentWithOptions(nullptr, userData.c_str(), nullptr,
        Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
            [this](HRESULT result, ICoreWebView2Environment* environment) -> HRESULT {
                if (FAILED(result) || !environment) {
                    MessageBoxW(impl_->parent, L"Не удалось запустить WebView2 Runtime. Установите Microsoft Edge WebView2 Runtime.", L"Activity Tracker", MB_ICONERROR | MB_OK);
                    return result;
                }
                impl_->environment = environment;
                impl_->createController();
                return S_OK;
            }).Get());
}
void ActivityWebViewHost::resize(int width, int height) {
    if (!impl_->controller) return;
    RECT bounds{0, 0, width, height};
    impl_->controller->put_Bounds(bounds);
}
void ActivityWebViewHost::shutdown() {
    if (impl_->controller) impl_->controller->Close();
    impl_->webview.Reset();
    impl_->controller.Reset();
    impl_->environment.Reset();
}
#endif
