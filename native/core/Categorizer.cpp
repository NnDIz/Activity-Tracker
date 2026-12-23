#include "Categorizer.hpp"

#include <algorithm>
#include <cctype>
#include <utility>

namespace activity {

std::string Categorizer::normalize(const std::string& process) {
    std::string value = process;
    while (!value.empty() && std::isspace(static_cast<unsigned char>(value.front()))) value.erase(value.begin());
    while (!value.empty() && std::isspace(static_cast<unsigned char>(value.back()))) value.pop_back();
    if (value.size() >= 4) {
        const auto suffix = value.substr(value.size() - 4);
        std::string lower = suffix;
        std::transform(lower.begin(), lower.end(), lower.begin(),
            [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (lower == ".exe") value.resize(value.size() - 4);
    }
    std::transform(value.begin(), value.end(), value.begin(),
        [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return value;
}

Categorizer::Categorizer(std::vector<CategoryRule> rules,
                         std::unordered_map<std::string, std::string> manual)
    : rules_(std::move(rules)) {
    std::stable_sort(rules_.begin(), rules_.end(),
        [](const auto& a, const auto& b) { return a.priority > b.priority; });
    for (auto& [process, category] : manual) manual_[normalize(process)] = std::move(category);

    const auto add = [this](const char* category, std::initializer_list<const char*> names) {
        for (const auto* name : names) defaults_.emplace(name, category);
    };
    add(Categories::Programming, {"code","devenv","rider64","idea64","pycharm64","webstorm64",
        "sublime_text","notepad++","windowsterminal","cmd","powershell","pwsh","githubdesktop"});
    add(Categories::Browsers, {"chrome","msedge","firefox","opera","brave","vivaldi","yandex"});
    add(Categories::Communication, {"telegram","discord","slack","teams","ms-teams","skype","whatsapp","zoom"});
    add(Categories::Multimedia, {"vlc","spotify","mpv","potplayer","wmplayer"});
    add(Categories::Games, {"steam","epicgameslauncher"});
    add(Categories::Work, {"winword","excel","powerpnt","outlook","onenote","notion","obsidian"});
    add(Categories::Study, {"anki"});
    add(Categories::System, {"explorer","taskmgr","mmc","regedit","systemsettings","searchhost",
        "shellexperiencehost","lockapp","applicationframehost"});
}

std::string Categorizer::categorize(const std::optional<std::string>& process,
                                    const std::optional<std::string>& title) const {
    if (!process || process->empty()) return Categories::Other;
    const auto key = normalize(*process);
    if (const auto it = manual_.find(key); it != manual_.end()) return it->second;

    for (const auto& rule : rules_) {
        if (!rule.process && !rule.titleContains) continue;
        if (rule.process && normalize(*rule.process) != key) continue;
        if (rule.titleContains) {
            if (!title) continue;
            auto haystack = *title;
            auto needle = *rule.titleContains;
            std::transform(haystack.begin(), haystack.end(), haystack.begin(),
                [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            std::transform(needle.begin(), needle.end(), needle.begin(),
                [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (haystack.find(needle) == std::string::npos) continue;
        }
        return rule.category;
    }
    if (const auto it = defaults_.find(key); it != defaults_.end()) return it->second;
    return Categories::Other;
}

} // namespace activity
