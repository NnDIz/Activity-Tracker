#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "WebViewHost.hpp"
#include "../core/ActivityDatabase.hpp"
#include "../core/Categorizer.hpp"
#include "../core/Analytics.hpp"
#include "../core/CsvExporter.hpp"
#include <windows.h>
#include <shlobj.h>
#include <unknwn.h>
#include <wrl.h>
#include <WebView2.h>
#include <nlohmann/json.hpp>
#include <shobjidl.h>
#include <fstream>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cctype>
#include <cstdint>
#include <ctime>
#include <cwchar>
#include <initializer_list>
#include <map>
#include <set>
#include <stdexcept>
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
    if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value, length, result.data(), bytes, nullptr, nullptr) != bytes) return {};
    return result;
}
std::wstring toWide(const std::string& value) {
    if (value.empty()) return {};
    const int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()), nullptr, 0);
    if (count <= 0) return {};
    std::wstring result(static_cast<std::size_t>(count), L'\0');
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()), result.data(), count) != count) return {};
    return result;
}
bool autoStartEnabled() {
    HKEY key{};
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) return false;
    DWORD type=0, bytes=0;
    const auto status=RegQueryValueExW(key,L"ActivityTracker",nullptr,&type,nullptr,&bytes);
    RegCloseKey(key);
    return status==ERROR_SUCCESS && type==REG_SZ && bytes>sizeof(wchar_t);
}
void setAutoStart(bool enabled) {
    constexpr wchar_t subkey[]=L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
    HKEY key{};
    auto status=RegCreateKeyExW(HKEY_CURRENT_USER,subkey,0,nullptr,0,KEY_SET_VALUE,nullptr,&key,nullptr);
    if(status!=ERROR_SUCCESS) throw std::runtime_error("Не удалось открыть настройки автозапуска Windows");
    if(!enabled) {
        status=RegDeleteValueW(key,L"ActivityTracker");
        RegCloseKey(key);
        if(status!=ERROR_SUCCESS && status!=ERROR_FILE_NOT_FOUND) throw std::runtime_error("Не удалось отключить автозапуск Windows");
        return;
    }
    std::vector<wchar_t> path(32768);
    const DWORD length=GetModuleFileNameW(nullptr,path.data(),static_cast<DWORD>(path.size()));
    if(length==0 || length>=path.size()) { RegCloseKey(key); throw std::runtime_error("Не удалось определить путь приложения для автозапуска"); }
    std::wstring command=L"\\\""+std::wstring(path.data(),length)+L"\\\" --minimized";
    status=RegSetValueExW(key,L"ActivityTracker",0,REG_SZ,reinterpret_cast<const BYTE*>(command.c_str()),
        static_cast<DWORD>((command.size()+1)*sizeof(wchar_t)));
    RegCloseKey(key);
    if(status!=ERROR_SUCCESS) throw std::runtime_error("Не удалось сохранить автозапуск Windows");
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
    activity::SessionTracker* tracker{};
    ComPtr<ICoreWebView2Environment> environment;
    ComPtr<ICoreWebView2Controller> controller;
    ComPtr<ICoreWebView2> webview;
    EventRegistrationToken navigationToken{};
    EventRegistrationToken newWindowToken{};
    EventRegistrationToken permissionToken{};
    EventRegistrationToken messageToken{};
    bool trackingFaulted{false};
    bool shuttingDown{false};
    static constexpr std::size_t maxMessageBytes = 16 * 1024;

    bool isTracking() const noexcept { return tracker && !tracker->isPaused() && !trackingFaulted; }

    void post(const json& value) {
        if (!webview) return;
        const auto encoded = toWide(value.dump());
        if (!encoded.empty()) webview->PostWebMessageAsJson(encoded.c_str());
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
        const std::time_t nowTime = Clock::to_time_t(now);
        std::tm todayParts{};
        localtime_s(&todayParts, &nowTime);
        todayParts.tm_hour = 0;
        todayParts.tm_min = 0;
        todayParts.tm_sec = 0;
        todayParts.tm_isdst = -1;
        const auto todayStart = Clock::from_time_t(std::mktime(&todayParts));

        TimePoint from{};
        int dayCount = 1;
        if (period == "today") {
            from = todayStart;
        } else if (period == "week") {
            dayCount = 7;
            auto startParts = todayParts;
            startParts.tm_mday -= dayCount - 1;
            startParts.tm_isdst = -1;
            from = Clock::from_time_t(std::mktime(&startParts));
        } else if (period == "month") {
            dayCount = 30;
            auto startParts = todayParts;
            startParts.tm_mday -= dayCount - 1;
            from = Clock::from_time_t(std::mktime(&startParts));
        } else {
            throw std::invalid_argument("Недопустимый период статистики");
        }

        if (tracker) tracker->flush(now); // Persist the currently open interval before querying.
        activity::ActivityDatabase database(dataDirectory / L"activity.sqlite3");
        const auto retentionValue = database.getSetting("retentionDays");
        if (retentionValue) {
            try {
                const int days = std::stoi(*retentionValue);
                if (days > 0) database.deleteBefore(now - std::chrono::hours(24LL * days));
            } catch (const std::exception&) {
                throw std::runtime_error("Некорректная настройка срока хранения данных");
            }
        }
        auto segments = database.load(from, now);
        activity::AnalyticsOptions analyticsOptions;
        const auto excludedJson = json::parse(database.getSetting("excludedProcesses").value_or("[]"));
        const auto manualJson = json::parse(database.getSetting("manualCategories").value_or("{}"));
        if (!excludedJson.is_array() || !manualJson.is_object())
            throw std::runtime_error("Повреждены настройки приложений и категорий");
        for (const auto& item : excludedJson) {
            if (!item.is_string()) throw std::runtime_error("Некорректный список исключений приложений");
            analyticsOptions.excludedProcesses.insert(item.get<std::string>());
        }
        for (auto it = manualJson.begin(); it != manualJson.end(); ++it) {
            if (!it.value().is_string()) throw std::runtime_error("Некорректные правила категорий");
            analyticsOptions.manualCategories[it.key()] = it.value().get<std::string>();
        }
        segments.erase(std::remove_if(segments.begin(), segments.end(), [&](const activity::Segment& segment) {
            return segment.state == activity::State::Active && segment.processName &&
                analyticsOptions.excludedProcesses.find(activity::Categorizer::normalize(*segment.processName)) != analyticsOptions.excludedProcesses.end();
        }), segments.end());
        const auto analytics = AnalyticsCalculator::compute(segments, from, now, analyticsOptions);
        const auto previousFrom = from - (now - from);
        const auto previousSegments = database.load(previousFrom, from);
        const auto previousAnalytics = AnalyticsCalculator::compute(previousSegments, previousFrom, from, analyticsOptions);
        const auto activeChange = AnalyticsCalculator::percentChange(analytics.active, previousAnalytics.active);
        const auto productiveChange = AnalyticsCalculator::percentChange(analytics.productive, previousAnalytics.productive);
        const auto percentLabel = [](const std::optional<double>& value) -> json {
            if (!value) return nullptr;
            return std::round(*value * 10.0) / 10.0;
        };
        json categoryBreakdown = json::array();
        for (const auto& [category, duration] : analytics.byCategory) {
            categoryBreakdown.push_back({{"category", category}, {"durationMs", duration.count()},
                {"time", durationLabel(duration)}});
        }
        json heatmap = json::array();
        for (const auto& day : analytics.heatmap) {
            json hours = json::array();
            for (const auto duration : day) hours.push_back(duration.count());
            heatmap.push_back(std::move(hours));
        }
        json hourlyAnalytics = json::array();
        for (int hour = 0; hour < 24; ++hour) {
            hourlyAnalytics.push_back({{"hour", hour}, {"label", (hour < 10 ? "0" : "") + std::to_string(hour)},
                {"durationMs", analytics.byHour[static_cast<std::size_t>(hour)].count()}});
        }
        std::chrono::milliseconds active{0}, idle{0}, locked{0}, sleep{0}, productive{0};
        std::map<std::string, std::pair<std::string, std::chrono::milliseconds>> appTimes;
        std::size_t activeSessions = 0;
        std::optional<std::string> sessionProcess;
        TimePoint sessionEnd{};
        std::chrono::milliseconds sessionDuration{0}, sessionTotal{0};
        const auto flushSession = [&]() {
            if (sessionProcess) {
                ++activeSessions;
                sessionTotal += sessionDuration;
            }
            sessionProcess.reset();
            sessionDuration = std::chrono::milliseconds{0};
        };
        Categorizer categorizer({}, analyticsOptions.manualCategories);

        json timeline = json::array();
        for (const auto& segment : segments) {
            const auto clippedStart = std::max(segment.start, from);
            const auto clippedEnd = std::min(segment.end, now);
            if (clippedEnd <= clippedStart) continue;
            const auto duration = std::chrono::duration_cast<std::chrono::milliseconds>(clippedEnd - clippedStart);
            switch (segment.state) {
            case State::Active:
                active += duration;
                if (segment.processName && !segment.processName->empty()) {
                    auto& appTotal = appTimes[Categorizer::normalize(*segment.processName)];
                    if (appTotal.first.empty()) appTotal.first = *segment.processName;
                    appTotal.second += duration;
                    const auto category = categorizer.categorize(segment.processName, segment.title);
                    if (category == Categories::Work || category == Categories::Study || category == Categories::Programming)
                        productive += duration;

                    const bool sameSession = sessionProcess &&
                        Categorizer::normalize(*sessionProcess) == Categorizer::normalize(*segment.processName) &&
                        clippedStart == sessionEnd;
                    if (sameSession) {
                        sessionDuration += duration;
                    } else {
                        flushSession();
                        sessionProcess = *segment.processName;
                        sessionDuration = duration;
                    }
                    sessionEnd = clippedEnd;
                } else {
                    flushSession();
                }
                break;
            case State::Idle: idle += duration; flushSession(); break;
            case State::Locked: locked += duration; flushSession(); break;
            case State::Sleep: sleep += duration; flushSession(); break;
            }

            std::tm startLocal{};
            const auto startTime = Clock::to_time_t(clippedStart);
            localtime_s(&startLocal, &startTime);
            char dateBuffer[16]{};
            std::strftime(dateBuffer, sizeof(dateBuffer), "%d.%m.%Y", &startLocal);
            timeline.push_back({
                {"start", static_cast<std::int64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(clippedStart.time_since_epoch()).count())},
                {"end", static_cast<std::int64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(clippedEnd.time_since_epoch()).count())},
                {"date", dateBuffer},
                {"state", segment.state == State::Active ? "active" : segment.state == State::Idle ? "idle" : segment.state == State::Locked ? "locked" : "sleep"},
                {"process", segment.processName.value_or("")},
                {"title", segment.title.value_or("")},
                {"durationMs", duration.count()}
            });
        }

        flushSession();
        const auto average = activeSessions
            ? sessionTotal / static_cast<std::int64_t>(activeSessions)
            : std::chrono::milliseconds{0};
        std::vector<std::pair<std::string, std::chrono::milliseconds>> ranked;
        ranked.reserve(appTimes.size());
        for (const auto& entry : appTimes) ranked.emplace_back(entry.second.first, entry.second.second);
        std::sort(ranked.begin(), ranked.end(), [](const auto& left, const auto& right) {
            return left.second > right.second;
        });
        json apps = json::array();
        json topApps = json::array();
        for (std::size_t i = 0; i < ranked.size(); ++i) {
            const auto category = categorizer.categorize(std::optional<std::string>(ranked[i].first), std::nullopt);
            const auto share = active.count() > 0
                ? (100.0 * static_cast<double>(ranked[i].second.count()) / static_cast<double>(active.count()))
                : 0.0;
            const json item{{"name", ranked[i].first}, {"category", category},
                            {"time", durationLabel(ranked[i].second)}, {"durationMs", ranked[i].second.count()},
                            {"share", share}};
            apps.push_back(item);
            if (i < 6) topApps.push_back({{"name", ranked[i].first}, {"time", durationLabel(ranked[i].second)}});
        }

        json hourly = json::array();
        for (int hour = 0; hour < 24; ++hour) {
            std::chrono::milliseconds bucket{0};
            for (const auto& segment : segments) {
                if (segment.state != State::Active) continue;
                auto cursor = std::max(segment.start, todayStart);
                const auto finish = std::min(segment.end, now);
                while (cursor < finish) {
                    const auto cursorTime = Clock::to_time_t(cursor);
                    std::tm parts{};
                    localtime_s(&parts, &cursorTime);
                    const int bucketHour = parts.tm_hour;
                    // Preserve the current DST flag so repeated local hours on the autumn transition are bucketed correctly.
                    parts.tm_min = 0; parts.tm_sec = 0;
                    parts.tm_hour += 1;
                    auto next = Clock::from_time_t(std::mktime(&parts));
                    if (next <= cursor) next = cursor + std::chrono::hours(1);
                    const auto overlapEnd = std::min(finish, next);
                    if (bucketHour == hour && overlapEnd > cursor)
                        bucket += std::chrono::duration_cast<std::chrono::milliseconds>(overlapEnd - cursor);
                    cursor = overlapEnd;
                }
            }
            hourly.push_back({{"hour", hour}, {"label", (hour < 10 ? "0" : "") + std::to_string(hour)},
                              {"durationMs", bucket.count()}});
        }

        json daily = json::array();
        for (int offset = 0; offset < dayCount; ++offset) {
            auto dayParts = todayParts;
            dayParts.tm_mday -= (dayCount - 1 - offset);
            dayParts.tm_isdst = -1;
            const auto dayStart = Clock::from_time_t(std::mktime(&dayParts));
            auto nextParts = dayParts;
            nextParts.tm_mday += 1;
            nextParts.tm_isdst = -1;
            const auto dayEnd = Clock::from_time_t(std::mktime(&nextParts));
            std::chrono::milliseconds dayActive{0};
            for (const auto& segment : segments) {
                if (segment.state != State::Active) continue;
                const auto overlapStart = std::max(segment.start, dayStart);
                const auto overlapEnd = std::min(segment.end, std::min(dayEnd, now));
                if (overlapEnd > overlapStart)
                    dayActive += std::chrono::duration_cast<std::chrono::milliseconds>(overlapEnd - overlapStart);
            }
            const auto dayTime = Clock::to_time_t(dayStart);
            std::tm labelParts{};
            localtime_s(&labelParts, &dayTime);
            char label[16]{};
            std::strftime(label, sizeof(label), "%d.%m", &labelParts);
            daily.push_back({{"date", label}, {"durationMs", dayActive.count()}});
        }

        if (timeline.size() > 500) {
            json recent = json::array();
            for (std::size_t i = timeline.size() - 500; i < timeline.size(); ++i) recent.push_back(timeline[i]);
            timeline = std::move(recent);
        }

        return json{
            {"active", durationLabel(active)}, {"idle", durationLabel(idle)},
            {"appCount", appTimes.size()}, {"averageSession", durationLabel(average)},
            {"work", durationLabel(productive)}, {"locked", durationLabel(locked)},
            {"sleep", durationLabel(sleep)}, {"topApps", std::move(topApps)},
            {"apps", std::move(apps)}, {"hourly", std::move(hourly)},
            {"daily", std::move(daily)}, {"timeline", std::move(timeline)},
            {"timelineCount", segments.size()},
            {"categoryBreakdown", std::move(categoryBreakdown)},
            {"heatmap", std::move(heatmap)},
            {"peakHour", analytics.peakHour ? json(*analytics.peakHour) : json(nullptr)},
            {"comparison", {{"activePercent", percentLabel(activeChange)},
                            {"productivePercent", percentLabel(productiveChange)},
                            {"previousActive", durationLabel(previousAnalytics.active)},
                            {"previousProductive", durationLabel(previousAnalytics.productive)}}},
            {"details", {{"active", "Сумма сохранённых активных сегментов"},
                         {"idle", "Сумма сохранённых периодов бездействия"},
                         {"apps", "Уникальные имена процессов"},
                         {"session", "Среднее по непрерывным сессиям приложений"},
                         {"work", "Встроенные категории: работа, учёба и программирование"},
                         {"locked", "Сумма периодов блокировки Windows"},
                         {"sleep", "Сумма периодов сна Windows"}}}
        };
    }
    std::filesystem::path chooseCsvPath(const wchar_t* suggestedName) {
        ComPtr<IFileSaveDialog> dialog;
        HRESULT hr = CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER,
                                      IID_PPV_ARGS(&dialog));
        if (FAILED(hr) || !dialog) throw std::runtime_error("Не удалось открыть диалог сохранения файла");
        COMDLG_FILTERSPEC filters[] = {{L"CSV-файлы", L"*.csv"}, {L"Все файлы", L"*.*"}};
        hr = dialog->SetFileTypes(2, filters);
        if (FAILED(hr)) throw std::runtime_error("Не удалось настроить фильтр CSV-файлов");
        hr = dialog->SetDefaultExtension(L"csv");
        if (FAILED(hr)) throw std::runtime_error("Не удалось задать расширение CSV");
        hr = dialog->SetFileName(suggestedName);
        if (FAILED(hr)) throw std::runtime_error("Не удалось задать имя файла");
        hr = dialog->Show(parent);
        if (hr == HRESULT_FROM_WIN32(ERROR_CANCELLED)) return {};
        if (FAILED(hr)) throw std::runtime_error("Не удалось сохранить CSV-файл");
        ComPtr<IShellItem> item;
        hr = dialog->GetResult(&item);
        if (FAILED(hr) || !item) throw std::runtime_error("Не удалось получить путь сохранения");
        PWSTR rawPath = nullptr;
        hr = item->GetDisplayName(SIGDN_FILESYSPATH, &rawPath);
        if (FAILED(hr) || !rawPath) throw std::runtime_error("Не удалось получить путь сохранения");
        std::filesystem::path result(rawPath);
        CoTaskMemFree(rawPath);
        return result;
    }


    std::filesystem::path chooseDatabasePath(bool save) {
        ComPtr<IFileDialog> dialog;
        const CLSID classId = save ? CLSID_FileSaveDialog : CLSID_FileOpenDialog;
        HRESULT hr = CoCreateInstance(classId, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog));
        if (FAILED(hr) || !dialog) throw std::runtime_error("Не удалось открыть диалог выбора файла");
        COMDLG_FILTERSPEC filters[] = {
            {L"База Activity Tracker (*.sqlite3)", L"*.sqlite3"},
            {L"Файлы SQLite (*.db;*.sqlite)", L"*.db;*.sqlite"},
            {L"Все файлы", L"*.*"}
        };
        hr = dialog->SetFileTypes(3, filters);
        if (FAILED(hr)) throw std::runtime_error("Не удалось настроить фильтр файлов SQLite");
        if (save) {
            hr = dialog->SetDefaultExtension(L"sqlite3");
            if (FAILED(hr)) throw std::runtime_error("Не удалось задать расширение резервной копии");
            hr = dialog->SetFileName(L"activity-tracker-backup.sqlite3");
            if (FAILED(hr)) throw std::runtime_error("Не удалось задать имя резервной копии");
        } else {
            hr = dialog->SetOptions(FOS_FILEMUSTEXIST | FOS_PATHMUSTEXIST | FOS_NOCHANGEDIR);
            if (FAILED(hr)) throw std::runtime_error("Не удалось настроить выбор резервной копии");
        }
        hr = dialog->Show(parent);
        if (hr == HRESULT_FROM_WIN32(ERROR_CANCELLED)) return {};
        if (FAILED(hr)) throw std::runtime_error("Операция выбора файла завершилась ошибкой");
        ComPtr<IShellItem> item;
        hr = dialog->GetResult(&item);
        if (FAILED(hr) || !item) throw std::runtime_error("Не удалось получить выбранный файл");
        PWSTR rawPath = nullptr;
        hr = item->GetDisplayName(SIGDN_FILESYSPATH, &rawPath);
        if (FAILED(hr) || !rawPath) throw std::runtime_error("Не удалось получить путь к файлу");
        std::filesystem::path result(rawPath);
        CoTaskMemFree(rawPath);
        return result;
    }

    bool exportCsv(const std::string& command, const std::string& period) {
        using namespace activity;
        const auto path = chooseCsvPath(command == "export.timeline" ? L"activity-timeline.csv" : L"activity-report.csv");
        if (path.empty()) return false;
        const auto now = Clock::now();
        const std::time_t nowTime = Clock::to_time_t(now);
        std::tm today{};
        localtime_s(&today, &nowTime);
        today.tm_hour = 0; today.tm_min = 0; today.tm_sec = 0; today.tm_isdst = -1;
        const auto todayStart = Clock::from_time_t(std::mktime(&today));
        TimePoint from = todayStart;
        if (period == "week") { today.tm_mday -= 6; today.tm_isdst = -1; from = Clock::from_time_t(std::mktime(&today)); }
        else if (period == "month") { today.tm_mday -= 29; today.tm_isdst = -1; from = Clock::from_time_t(std::mktime(&today)); }
        if (tracker) tracker->flush(now);
        activity::ActivityDatabase database(dataDirectory / L"activity.sqlite3");
        const auto segments = database.load(from, now);
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        if (!file) throw std::runtime_error("Не удалось открыть файл для записи");
        file << "\xEF\xBB\xBF";
        const auto writeRow = [&file](const std::vector<std::string>& values) {
            for (std::size_t i = 0; i < values.size(); ++i) {
                if (i) file << ';';
                file << CsvExporter::escape(values[i], ';');
            }
            file << "\r\n";
        };
        if (command == "export.timeline") {
            writeRow({"Дата", "Начало", "Окончание", "Состояние", "Приложение", "Продолжительность, сек"});
            for (const auto& segment : segments) {
                const auto clippedStart = std::max(segment.start, from);
                const auto clippedEnd = std::min(segment.end, now);
                if (clippedEnd <= clippedStart) continue;
                const auto startTime = Clock::to_time_t(clippedStart);
                const auto endTime = Clock::to_time_t(clippedEnd);
                std::tm startParts{}, endParts{};
                localtime_s(&startParts, &startTime);
                localtime_s(&endParts, &endTime);
                char date[16]{}, start[16]{}, end[16]{};
                std::strftime(date, sizeof(date), "%d.%m.%Y", &startParts);
                std::strftime(start, sizeof(start), "%H:%M:%S", &startParts);
                std::strftime(end, sizeof(end), "%H:%M:%S", &endParts);
                const char* state = segment.state == State::Active ? "Активность" :
                    segment.state == State::Idle ? "Бездействие" :
                    segment.state == State::Locked ? "Заблокировано" : "Сон";
                const auto seconds = std::chrono::duration_cast<std::chrono::seconds>(clippedEnd - clippedStart).count();
                writeRow({date, start, end, state, segment.processName.value_or(""), std::to_string(seconds)});
            }
        } else {
            const auto stats = AnalyticsCalculator::compute(segments, from, now);
            const auto seconds = [](std::chrono::milliseconds value) {
                return std::to_string(std::chrono::duration_cast<std::chrono::seconds>(value).count());
            };
            writeRow({"Сводка", "Значение"});
            writeRow({"Активное время, сек", seconds(stats.active)});
            writeRow({"Бездействие, сек", seconds(stats.idle)});
            writeRow({"Блокировка, сек", seconds(stats.locked)});
            writeRow({"Сон, сек", seconds(stats.sleep)});
            writeRow({"Работа, учёба и программирование, сек", seconds(stats.productive)});
            writeRow({"Средняя сессия, сек", seconds(stats.averageSession)});
            writeRow({"Количество сессий", std::to_string(stats.sessionCount)});
            writeRow({"Количество приложений", std::to_string(stats.appCount)});
            writeRow({"Пиковый час", stats.peakHour ? std::to_string(*stats.peakHour) + ":00" : "Нет данных"});
            writeRow({});
            writeRow({"Категории", "Активное время, сек"});
            for (const auto& [category, duration] : stats.byCategory)
                writeRow({category, seconds(duration)});
            writeRow({});
            writeRow({"Приложения", "Категория", "Активное время, сек", "Доля, %"});
            for (const auto& app : stats.apps) {
                const auto share = stats.active.count() > 0
                    ? 100.0 * static_cast<double>(app.duration.count()) / static_cast<double>(stats.active.count())
                    : 0.0;
                writeRow({app.process, app.category, seconds(app.duration),
                    std::to_string(std::round(share * 10.0) / 10.0)});
            }
        }
        file.flush();
        if (!file) throw std::runtime_error("Ошибка записи CSV-файла");
        return true;
    }

    void handle(const json& message) {
        std::string id;
        try {
            if (!message.is_object()) throw std::invalid_argument("Сообщение должно быть JSON-объектом");
            const std::set<std::string> allowedEnvelope{"version", "id", "type", "payload"};
            for (auto it = message.begin(); it != message.end(); ++it)
                if (allowedEnvelope.find(it.key()) == allowedEnvelope.end())
                    throw std::invalid_argument("Сообщение содержит неизвестное поле");
            if (!message.contains("version") || !message.at("version").is_number_integer() || message.at("version") != 1)
                throw std::invalid_argument("Версия протокола не поддерживается");
            if (message.contains("id")) {
                if (!message.at("id").is_string()) throw std::invalid_argument("Идентификатор запроса должен быть строкой");
                id = message.at("id").get<std::string>();
            }
            if (!message.contains("type") || !message.at("type").is_string())
                throw std::invalid_argument("Тип сообщения должен быть строкой");
            const auto type = message.at("type").get<std::string>();
            const json payload = message.value("payload", json::object());
            if (!payload.is_object()) throw std::invalid_argument("Payload должен быть JSON-объектом");
            const auto requirePayloadKeys = [&payload](std::initializer_list<const char*> allowed) {
                for (auto it = payload.begin(); it != payload.end(); ++it) {
                    const bool known = std::any_of(allowed.begin(), allowed.end(),
                        [&it](const char* key) { return it.key() == key; });
                    if (!known) throw std::invalid_argument("Payload содержит неизвестное поле");
                }
            };

            if (type == "ui.ready") {
                requirePayloadKeys({});
                if (!id.empty()) throw std::invalid_argument("ui.ready не должен содержать идентификатор запроса");
                post(json{{"version", 1}, {"type", "host.ready"},
                          {"payload", {{"tracking", isTracking()}, {"faulted", trackingFaulted}, {"version", "0.1.0"}}}});
                return;
            }
            if (id.empty() || id.size() > 64 || !std::all_of(id.begin(), id.end(), [](unsigned char ch) { return std::isalnum(ch) || ch == '-' || ch == '_'; }))
                throw std::invalid_argument("Некорректный идентификатор запроса");
            if (type == "settings.get") {
                requirePayloadKeys({});
                activity::ActivityDatabase database(dataDirectory / L"activity.sqlite3");
                const auto retention = database.getSetting("retentionDays").value_or("365");
                int days = 365;
                try { days = std::stoi(retention); } catch (...) { throw std::runtime_error("Некорректный срок хранения данных"); }
                if (days != 0 && days != 30 && days != 90 && days != 180 && days != 365)
                    throw std::runtime_error("Недопустимый срок хранения данных");
                const auto excluded = json::parse(database.getSetting("excludedProcesses").value_or("[]"));
                const auto manual = json::parse(database.getSetting("manualCategories").value_or("{}"));
                if (!excluded.is_array() || !manual.is_object()) throw std::runtime_error("Повреждены настройки приложений");
                reply(id, json{{"retentionDays", days}, {"storedSegments", database.segmentCount()},
                    {"excludedProcesses", excluded}, {"manualCategories", manual}, {"autoStart", autoStartEnabled()}});
            } else if (type == "settings.update") {
                requirePayloadKeys({"retentionDays", "excludedProcesses", "manualCategories", "autoStart"});
                activity::ActivityDatabase database(dataDirectory / L"activity.sqlite3");
                int days = 365;
                if (payload.contains("retentionDays")) {
                    if (!payload["retentionDays"].is_number_integer()) throw std::invalid_argument("Срок хранения должен быть целым числом");
                    days = payload["retentionDays"].get<int>();
                    if (days != 0 && days != 30 && days != 90 && days != 180 && days != 365)
                        throw std::invalid_argument("Выберите срок хранения: 30, 90, 180, 365 дней или без ограничения");
                    database.setSetting("retentionDays", std::to_string(days));
                    if (days > 0) database.deleteBefore(activity::Clock::now() - std::chrono::hours(24LL * days));
                } else {
                    try { days = std::stoi(database.getSetting("retentionDays").value_or("365")); }
                    catch (...) { throw std::runtime_error("Некорректный срок хранения данных"); }
                }
                if (payload.contains("autoStart")) {
                    if (!payload["autoStart"].is_boolean()) throw std::invalid_argument("Автозапуск должен быть логическим значением");
                    setAutoStart(payload["autoStart"].get<bool>());
                }\n                if (payload.contains("excludedProcesses")) {
                    const auto& values = payload["excludedProcesses"];
                    if (!values.is_array() || values.size() > 200) throw std::invalid_argument("Список исключений должен содержать не более 200 приложений");
                    std::set<std::string> unique;
                    json clean = json::array();
                    for (const auto& value : values) {
                        if (!value.is_string()) throw std::invalid_argument("Имя приложения должно быть строкой");
                        auto name = value.get<std::string>();
                        if (name.empty() || name.size() > 128 || name.find_first_of("/\\\\:") != std::string::npos)
                            throw std::invalid_argument("Некорректное имя процесса");
                        name = activity::Categorizer::normalize(name);
                        if (!name.empty() && unique.insert(name).second) clean.push_back(name);
                    }
                    database.setSetting("excludedProcesses", clean.dump());
                }
                if (payload.contains("manualCategories")) {
                    const auto& values = payload["manualCategories"];
                    if (!values.is_object() || values.size() > 200) throw std::invalid_argument("Правила категорий должны быть JSON-объектом до 200 записей");
                    json clean = json::object();
                    const std::set<std::string> allowed{activity::Categories::Work, activity::Categories::Study,
                        activity::Categories::Programming, activity::Categories::Communication, activity::Categories::Entertainment,
                        activity::Categories::Games, activity::Categories::Multimedia, activity::Categories::Browsers,
                        activity::Categories::System, activity::Categories::Other};
                    for (auto it = values.begin(); it != values.end(); ++it) {
                        if (it.key().empty() || it.key().size() > 128 || !it.value().is_string())
                            throw std::invalid_argument("Некорректное правило категории");
                        const auto category = it.value().get<std::string>();
                        if (allowed.find(category) == allowed.end()) throw std::invalid_argument("Выбрана неизвестная категория");
                        clean[activity::Categorizer::normalize(it.key())] = category;
                    }
                    database.setSetting("manualCategories", clean.dump());
                }
                if (tracker) tracker->flush(activity::Clock::now());
                const auto excluded = json::parse(database.getSetting("excludedProcesses").value_or("[]"));
                const auto manual = json::parse(database.getSetting("manualCategories").value_or("{}"));
                reply(id, json{{"retentionDays", days}, {"storedSegments", database.segmentCount()},
                    {"excludedProcesses", excluded}, {"manualCategories", manual}, {"autoStart", autoStartEnabled()}});
            } else if (type == "backup.create") {
                requirePayloadKeys({});
                const auto path = chooseDatabasePath(true);
                if (path.empty()) {
                    reply(id, json{{"cancelled", true}});
                    return;
                }
                if (tracker) tracker->flush(activity::Clock::now());
                activity::ActivityDatabase database(dataDirectory / L"activity.sqlite3");
                database.backupTo(path);
                reply(id, json{{"cancelled", false}, {"fileName", toUtf8(path.filename().c_str())},
                    {"storedSegments", database.segmentCount()}});
            } else if (type == "backup.restore") {
                requirePayloadKeys({});
                const auto path = chooseDatabasePath(false);
                if (path.empty()) {
                    reply(id, json{{"cancelled", true}});
                    return;
                }
                if (tracker) tracker->flush(activity::Clock::now());
                activity::ActivityDatabase database(dataDirectory / L"activity.sqlite3");
                database.restoreFrom(path);
                reply(id, json{{"cancelled", false}, {"storedSegments", database.segmentCount()},
                    {"integrity", database.integrityCheck()}});
            } else if (type == "history.clear") {
                requirePayloadKeys({});
                if (tracker) tracker->flush(activity::Clock::now());
                activity::ActivityDatabase database(dataDirectory / L"activity.sqlite3");
                const auto deleted = database.clearAll();
                reply(id, json{{"deletedSegments", deleted}, {"storedSegments", database.segmentCount()}});
            } else if (type == "stats.get") {
                requirePayloadKeys({"period"});
                const auto period = payload.value("period", std::string("today"));
                reply(id, statistics(period));
            } else if (type == "tracking.pause" || type == "tracking.resume") {
                requirePayloadKeys({});
                if (trackingFaulted) throw std::runtime_error("Сбор остановлен после ошибки хранения. Перезапустите приложение.");
                if (!tracker) throw std::runtime_error("Контроллер сбора активности недоступен");
                const bool shouldPause = type == "tracking.pause";
                if (shouldPause && !tracker->isPaused()) tracker->pause(activity::Clock::now());
                if (!shouldPause && tracker->isPaused()) tracker->resumeTracking(activity::Clock::now());
                const bool tracking = isTracking();
                reply(id, json{{"tracking", tracking}, {"version", "0.1.0"}});
                post(json{{"version", 1}, {"type", "tracking.state"}, {"payload", {{"tracking", tracking}}}});
            } else if (type == "export.timeline" || type == "export.report") {
                requirePayloadKeys({"period"});
                const auto period = payload.value("period", std::string("today"));
                if (period != "today" && period != "week" && period != "month")
                    throw std::invalid_argument("Недопустимый период экспорта");
                const bool exported = exportCsv(type, period);
                reply(id, json{{"exported", exported}, {"cancelled", !exported}});
            } else {
                fail(id, "Эта команда пока не реализована.");
            }
        } catch (const std::exception& error) {
            if (!id.empty()) fail(id, error.what());
        }
    }
    void showHostError(const wchar_t* message) const {
        if (parent && IsWindow(parent))
            MessageBoxW(parent, message, L"Activity Tracker", MB_ICONERROR | MB_OK);
    }

    void createController() {
        const HRESULT createResult = environment->CreateCoreWebView2Controller(parent,
            Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
                [this](HRESULT result, ICoreWebView2Controller* created) -> HRESULT {
                    if (shuttingDown || !parent || !IsWindow(parent)) {
                        if (created) created->Close();
                        return S_OK;
                    }
                    auto abort = [this](HRESULT error, const wchar_t* message) {
                        showHostError(message);
                        if (controller) controller->Close();
                        webview.Reset();
                        controller.Reset();
                        return error;
                    };
                    if (FAILED(result) || !created)
                        return abort(FAILED(result) ? result : E_FAIL,
                                     L"Не удалось создать окно WebView2.");

                    controller = created;
                    HRESULT hr = controller->get_CoreWebView2(&webview);
                    if (FAILED(hr) || !webview)
                        return abort(FAILED(hr) ? hr : E_FAIL, L"Не удалось получить интерфейс WebView2.");

                    RECT bounds{};
                    GetClientRect(parent, &bounds);
                    hr = controller->put_Bounds(bounds);
                    if (FAILED(hr)) return abort(hr, L"Не удалось настроить размер WebView2.");

                    ComPtr<ICoreWebView2Settings> settings;
                    hr = webview->get_Settings(&settings);
                    if (FAILED(hr) || !settings)
                        return abort(FAILED(hr) ? hr : E_FAIL, L"Не удалось настроить безопасность WebView2.");
                    if (FAILED(hr = settings->put_AreDevToolsEnabled(FALSE)) ||
                        FAILED(hr = settings->put_AreDefaultContextMenusEnabled(FALSE)) ||
                        FAILED(hr = settings->put_IsStatusBarEnabled(FALSE)) ||
                        FAILED(hr = settings->put_IsZoomControlEnabled(TRUE)))
                        return abort(hr, L"Не удалось применить настройки безопасности WebView2.");

                    const auto uiDirectory = (std::filesystem::path(moduleDirectory()) / L"ui").wstring();
                    ComPtr<ICoreWebView2_3> webview3;
                    hr = webview.As(&webview3);
                    if (FAILED(hr) || !webview3)
                        return abort(FAILED(hr) ? hr : E_NOINTERFACE, L"Установленная версия WebView2 не поддерживает локальный интерфейс.");
                    hr = webview3->SetVirtualHostNameToFolderMapping(
                        L"appassets.local", uiDirectory.c_str(),
                        COREWEBVIEW2_HOST_RESOURCE_ACCESS_KIND_DENY_CORS);
                    if (FAILED(hr)) return abort(hr, L"Не удалось подключить файлы интерфейса.");

                    hr = webview->add_NavigationStarting(
                        Callback<ICoreWebView2NavigationStartingEventHandler>(
                            [](ICoreWebView2*, ICoreWebView2NavigationStartingEventArgs* args) -> HRESULT {
                                LPWSTR uri = nullptr;
                                if (SUCCEEDED(args->get_Uri(&uri)) && uri) {
                                    const std::wstring address(uri);
                                    CoTaskMemFree(uri);
                                    if (address.rfind(L"https://appassets.local/", 0) != 0) return args->put_Cancel(TRUE);
                                } else {
                                    if (uri) CoTaskMemFree(uri);
                                    return args->put_Cancel(TRUE);
                                }
                                return S_OK;
                            }).Get(), &navigationToken);
                    if (FAILED(hr)) return abort(hr, L"Не удалось установить ограничение навигации.");

                    hr = webview->add_NewWindowRequested(
                        Callback<ICoreWebView2NewWindowRequestedEventHandler>(
                            [](ICoreWebView2*, ICoreWebView2NewWindowRequestedEventArgs* args) -> HRESULT {
                                return args->put_Handled(TRUE);
                            }).Get(), &newWindowToken);
                    if (FAILED(hr)) return abort(hr, L"Не удалось заблокировать внешние окна.");

                    hr = webview->add_PermissionRequested(
                        Callback<ICoreWebView2PermissionRequestedEventHandler>(
                            [](ICoreWebView2*, ICoreWebView2PermissionRequestedEventArgs* args) -> HRESULT {
                                return args->put_State(COREWEBVIEW2_PERMISSION_STATE_DENY);
                            }).Get(), &permissionToken);
                    if (FAILED(hr)) return abort(hr, L"Не удалось ограничить разрешения WebView2.");

                    hr = webview->add_WebMessageReceived(
                        Callback<ICoreWebView2WebMessageReceivedEventHandler>(
                            [this](ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs* args) -> HRESULT {
                                LPWSTR source = nullptr;
                                if (FAILED(args->get_Source(&source)) || !source) return S_OK;
                                const std::wstring origin(source);
                                CoTaskMemFree(source);
                                if (origin.rfind(L"https://appassets.local/", 0) != 0) return S_OK;

                                LPWSTR raw = nullptr;
                                if (FAILED(args->get_WebMessageAsJson(&raw)) || !raw) return S_OK;
                                const std::string message = toUtf8(raw);
                                CoTaskMemFree(raw);
                                if (message.size() > maxMessageBytes) {
                                    post(json{{"version", 1}, {"type", "host.error"},
                                              {"payload", {{"message", "Сообщение превышает допустимый размер"}}}});
                                    return S_OK;
                                }
                                try { handle(json::parse(message)); }
                                catch (const std::exception&) {
                                    post(json{{"version", 1}, {"type", "host.error"},
                                              {"payload", {{"message", "Не удалось разобрать сообщение интерфейса"}}}});
                                }
                                return S_OK;
                            }).Get(), &messageToken);
                    if (FAILED(hr)) return abort(hr, L"Не удалось подключить обмен сообщениями с интерфейсом.");

                    hr = webview->Navigate(L"https://appassets.local/index.html");
                    if (FAILED(hr)) return abort(hr, L"Не удалось открыть интерфейс приложения.");
                    return S_OK;
                }).Get());
        if (FAILED(createResult)) showHostError(L"Не удалось запустить контроллер WebView2.");
    }
};

ActivityWebViewHost::ActivityWebViewHost() : impl_(std::make_unique<Impl>()) {}
ActivityWebViewHost::~ActivityWebViewHost() = default;
ActivityWebViewHost& ActivityWebViewHost::instance() {
    static ActivityWebViewHost host;
    return host;
}
void ActivityWebViewHost::initialize(HWND parent, const std::filesystem::path& dataDirectory, activity::SessionTracker* tracker) {
    impl_->shuttingDown = false;
    impl_->trackingFaulted = false;
    impl_->parent = parent;
    impl_->dataDirectory = dataDirectory;
    impl_->tracker = tracker;
    const auto userData = (dataDirectory / L"WebView2").wstring();
    const HRESULT result = CreateCoreWebView2EnvironmentWithOptions(nullptr, userData.c_str(), nullptr,
        Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
            [this](HRESULT callbackResult, ICoreWebView2Environment* environment) -> HRESULT {
                if (impl_->shuttingDown || !IsWindow(impl_->parent)) return S_OK;
                if (FAILED(callbackResult) || !environment) {
                    impl_->showHostError(L"Не удалось запустить WebView2 Runtime. Установите Microsoft Edge WebView2 Runtime.");
                    return FAILED(callbackResult) ? callbackResult : E_FAIL;
                }
                impl_->environment = environment;
                impl_->createController();
                return S_OK;
            }).Get());
    if (FAILED(result)) impl_->showHostError(L"Не удалось начать запуск WebView2 Runtime.");
}
void ActivityWebViewHost::resize(int width, int height) {
    if (!impl_->controller) return;
    RECT bounds{0, 0, width, height};
    impl_->controller->put_Bounds(bounds);
}
void ActivityWebViewHost::notifyTrackingState() {
    if (!impl_ || impl_->shuttingDown) return;
    impl_->post(json{{"version", 1}, {"type", "tracking.state"},
        {"payload", {{"tracking", impl_->isTracking()}, {"faulted", impl_->trackingFaulted}}}});
}

void ActivityWebViewHost::reportTrackingFailure(const std::wstring& message) {
    impl_->trackingFaulted = true;
    if (impl_->webview) {
        const auto utf8 = toUtf8(message.c_str());
        impl_->post(json{{"version", 1}, {"type", "tracking.state"},
                         {"payload", {{"tracking", false}, {"faulted", true}, {"version", "0.1.0"}}}});
        impl_->post(json{{"version", 1}, {"type", "host.error"},
                         {"payload", {{"message", utf8.empty() ? "Сбор активности остановлен из-за ошибки." : utf8}}}});
    } else {
        impl_->showHostError(message.c_str());
    }
}
void ActivityWebViewHost::shutdown() {
    impl_->shuttingDown = true;
    if (impl_->webview) {
        impl_->webview->remove_NavigationStarting(impl_->navigationToken);
        impl_->webview->remove_NewWindowRequested(impl_->newWindowToken);
        impl_->webview->remove_PermissionRequested(impl_->permissionToken);
        impl_->webview->remove_WebMessageReceived(impl_->messageToken);
    }
    if (impl_->controller) impl_->controller->Close();
    impl_->webview.Reset();
    impl_->controller.Reset();
    impl_->environment.Reset();
}
#endif
