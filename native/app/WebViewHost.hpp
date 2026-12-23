#pragma once
#ifdef _WIN32
#include <windows.h>
#include <filesystem>
#include <memory>
#include <string>
#include "../core/ActivityCore.hpp"

class ActivityWebViewHost {
public:
    static ActivityWebViewHost& instance();
    void initialize(HWND parent, const std::filesystem::path& dataDirectory, activity::SessionTracker* tracker);
    void resize(int width, int height);
    void shutdown();
    void reportTrackingFailure(const std::wstring& message);
    void notifyTrackingState();

private:
    ActivityWebViewHost();
    ~ActivityWebViewHost();
    ActivityWebViewHost(const ActivityWebViewHost&) = delete;
    ActivityWebViewHost& operator=(const ActivityWebViewHost&) = delete;
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
#endif
