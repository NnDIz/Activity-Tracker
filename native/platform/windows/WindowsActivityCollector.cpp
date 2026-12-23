#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <processthreadsapi.h>

#include "WindowsActivityCollector.hpp"

#include <filesystem>
#include <string>
#include <vector>

namespace activity::windows {
namespace {

std::string toUtf8(const std::wstring& value) {
    if (value.empty()) return {};
    const int size = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS,
        value.data(), static_cast<int>(value.size()), nullptr, 0, nullptr, nullptr);
    if (size <= 0) return {};
    std::string result(static_cast<std::size_t>(size), '\0');
    const int written = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS,
        value.data(), static_cast<int>(value.size()), result.data(), size, nullptr, nullptr);
    if (written != size) return {};
    return result;
}

std::optional<std::wstring> processImagePath(DWORD processId) {
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, processId);
    if (!process) return std::nullopt;

    std::vector<wchar_t> buffer(32768, L'\0');
    DWORD length = static_cast<DWORD>(buffer.size());
    const BOOL ok = QueryFullProcessImageNameW(process, 0, buffer.data(), &length);
    CloseHandle(process);

    if (!ok || length == 0) return std::nullopt;
    return std::wstring(buffer.data(), length);
}

} // namespace

std::chrono::milliseconds WindowsActivityCollector::idleDuration() {
    LASTINPUTINFO input{};
    input.cbSize = sizeof(input);
    if (!GetLastInputInfo(&input)) return std::chrono::milliseconds::zero();

    // DWORD subtraction intentionally handles GetTickCount's 32-bit wraparound.
    const DWORD elapsed = GetTickCount() - input.dwTime;
    return std::chrono::milliseconds(elapsed);
}

std::optional<WindowInfo> WindowsActivityCollector::foregroundWindow(bool includeTitle) {
    const HWND window = GetForegroundWindow();
    if (!window) return std::nullopt;

    DWORD processId = 0;
    GetWindowThreadProcessId(window, &processId);
    if (processId == 0) return std::nullopt;

    const auto path = processImagePath(processId);
    if (!path) return std::nullopt;

    std::wstring title;
    if (includeTitle) {
        const int titleLength = GetWindowTextLengthW(window);
        if (titleLength > 0) {
            const int capacity = (titleLength > 4096 ? 4096 : titleLength) + 1;
            std::vector<wchar_t> titleBuffer(static_cast<std::size_t>(capacity), L'\\0');
            const int copied = GetWindowTextW(window, titleBuffer.data(), capacity);
            if (copied > 0) title.assign(titleBuffer.data(), static_cast<std::size_t>(copied));
        }
    }

    const std::wstring processName = std::filesystem::path(*path).filename().wstring();
    return WindowInfo{toUtf8(processName), toUtf8(title)};
}

SystemSample WindowsActivityCollector::sample() const {
    return SystemSample{foregroundWindow(collectWindowTitles_), idleDuration()};
}

} // namespace activity::windows

#endif // _WIN32
