#pragma once

#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace activity {

namespace Categories {
inline constexpr const char* Work = "Работа";
inline constexpr const char* Study = "Учёба";
inline constexpr const char* Programming = "Программирование";
inline constexpr const char* Communication = "Общение";
inline constexpr const char* Entertainment = "Развлечения";
inline constexpr const char* Games = "Игры";
inline constexpr const char* Multimedia = "Мультимедиа";
inline constexpr const char* Browsers = "Браузеры";
inline constexpr const char* System = "Системные приложения";
inline constexpr const char* Other = "Другое";
}

struct CategoryRule {
    std::optional<std::string> process;
    std::optional<std::string> titleContains;
    std::string category;
    int priority{0};
};

class Categorizer {
public:
    explicit Categorizer(std::vector<CategoryRule> rules = {},
                         std::unordered_map<std::string, std::string> manual = {});
    [[nodiscard]] std::string categorize(const std::optional<std::string>& process,
                                         const std::optional<std::string>& title) const;
    [[nodiscard]] static std::string normalize(const std::string& process);

private:
    std::vector<CategoryRule> rules_;
    std::unordered_map<std::string, std::string> manual_;
    std::unordered_map<std::string, std::string> defaults_;
};

} // namespace activity
