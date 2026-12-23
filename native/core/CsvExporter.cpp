#include "CsvExporter.hpp"

namespace activity {

std::string CsvExporter::escape(std::string_view value, char separator) {
    std::string safe(value);
    if (!safe.empty()) {
        // Formula injection can be hidden behind whitespace in spreadsheet applications.
        std::size_t first = 0;
        while (first < safe.size() && (safe[first] == ' ' || safe[first] == '\t' ||
               safe[first] == '\r' || safe[first] == '\n')) ++first;
        if (first < safe.size() && (safe[first] == '=' || safe[first] == '+' ||
                                    safe[first] == '-' || safe[first] == '@')) {
            safe.insert(first, 1, '\'');
        }
    }

    const bool quote = safe.find(separator) != std::string::npos ||
                       safe.find('"') != std::string::npos ||
                       safe.find('\n') != std::string::npos ||
                       safe.find('\r') != std::string::npos;
    if (!quote) return safe;

    std::string result;
    result.reserve(safe.size() + 2);
    result.push_back('"');
    for (const char ch : safe) {
        if (ch == '"') result.push_back('"');
        result.push_back(ch);
    }
    result.push_back('"');
    return result;
}

} // namespace activity
