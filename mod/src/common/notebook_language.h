#pragma once

#include "notebook_strings_generated.h"
#include <algorithm>
#include <cwchar>
#include <iterator>

namespace fc2vr::language {
// The model, control IDs, saved values and native callbacks are language independent.
// The engine can retain a pointer, so all translated strings have static lifetime.
inline const wchar_t* Translate(const wchar_t* text, Language language) {
    if (!text || language <= Language::English || language >= Language::Count) return text;
    const auto entry = std::lower_bound(std::begin(notebook), std::end(notebook), text,
        [](const Translation& item, const wchar_t* key) { return std::wcscmp(item.english, key) < 0; });
    if (entry == std::end(notebook) || std::wcscmp(entry->english, text) != 0) return text;
    return entry->text[static_cast<std::size_t>(language) - 1];
}
} // namespace fc2vr::language
