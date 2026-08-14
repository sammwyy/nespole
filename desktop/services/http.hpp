#pragma once

#include <cstddef>
#include <string>

namespace nespole::gui {
struct HttpResponse {
    unsigned status{};
    std::string body;
};

HttpResponse https_get(const std::string& host, const std::string& path, std::size_t limit);
}
