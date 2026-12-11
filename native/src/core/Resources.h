#pragma once

#include <string_view>

namespace ot::core::resources {

// Resource names are relative to assets/ (for example, L"tokens/tokens.dark.json"). The returned
// view points into the loaded executable image and remains valid until process exit.
std::string_view load(std::wstring_view name);
bool exists(std::wstring_view name);

} // namespace ot::core::resources
