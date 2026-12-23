#pragma once

#include <string>
#include <string_view>

namespace activity {
class CsvExporter {
public:
    [[nodiscard]] static std::string escape(std::string_view value, char separator = ';');
};
} // namespace activity
