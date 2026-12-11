#include "core/Resources.h"

#include <windows.h>

#include <string>

namespace ot::core::resources {

std::string_view load(std::wstring_view name) {
    std::wstring key = L"\"";
    key.append(name);
    key.push_back(L'\"');
    for (wchar_t& ch : key)
        if (ch == L'\\') ch = L'/';

    const HMODULE module = ::GetModuleHandleW(nullptr);
    const HRSRC info = ::FindResourceW(module, key.c_str(), RT_RCDATA);
    if (!info) return {};
    const HGLOBAL resource = ::LoadResource(module, info);
    if (!resource) return {};
    const auto* data = static_cast<const char*>(::LockResource(resource));
    const DWORD size = ::SizeofResource(module, info);
    if (!data || size == 0) return {};
    return {data, size};
}

bool exists(std::wstring_view name) { return !load(name).empty(); }

} // namespace ot::core::resources
