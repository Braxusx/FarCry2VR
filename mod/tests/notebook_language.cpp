#define NOMINMAX
#include "notebook_display.h"
#include "notebook_assets_generated.h"
#include "common/notebook_language.h"
#include "common/play_setup.h"
#include "common/russian_tutorial.h"
#include <cassert>
#include <set>
#include <string_view>

int main() {
    using namespace fc2vr::language;
    using L = Language;
    constexpr LANGID ru = MAKELANGID(LANG_RUSSIAN, SUBLANG_DEFAULT);
    constexpr LANGID en = MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US);
    const struct { const char* tag; LANGID windows; L language; const wchar_t* title; } cases[] = {
        {"en-US", en, L::English, L"VR Settings"},
        {"fr_CA", 0x0c0c, L::French, L"Paramètres VR"},
        {"de-DE", 0x0407, L::German, L"VR-Einstellungen"},
        {"it_IT", 0x0410, L::Italian, L"Impostazioni VR"},
        {"es-ES", 0x0c0a, L::Spanish, L"Ajustes de RV"},
        {"ru_RU", ru, L::Russian, L"Настройки VR"},
        {"cs-CZ", 0x0405, L::Czech, L"Nastavení VR"},
        {"hu", 0x040e, L::Hungarian, L"VR-beállítások"},
        {"pl_PL", 0x0415, L::Polish, L"Ustawienia VR"},
        {"zh-Hans", 0x0804, L::Chinese, L"VR 设置"},
    };
    static_assert(std::size(cases) == languageCount);
    std::set<const unsigned char*> packages;
    for (const auto& c : cases) {
        const auto lang = c.language;
        const auto normalized = NormalizeLanguage(c.tag);
        assert(SelectLanguage("", "", c.windows) == lang);
        assert(SelectLanguage("", normalized, ru) == lang);
        assert(SelectLanguage(normalized, "english", en) == lang);
        assert(SelectLanguage("", NormalizeLanguage(languageNames[static_cast<size_t>(lang)]), ru) == lang);
        assert(std::wcscmp(Translate(L"VR Settings",lang), c.title) == 0);
    }
    for (size_t i = 0; i < static_cast<size_t>(L::Count); ++i) {
        const auto lang = static_cast<L>(i);
        for (bool wide : {false,true}) {
            const auto package = notebook_assets::GetPackage(wide,lang);
            assert(package.size > 13 && std::memcmp(package.data, "MAGMA", 5) == 0);
            assert(packages.insert(package.data).second);
        }
    }
    assert(SelectLanguage("", NormalizeLanguage("fre"), ru) == L::French);
    assert(SelectLanguage("", NormalizeLanguage("ger"), ru) == L::German);
    assert(SelectLanguage("", NormalizeLanguage("spa"), ru) == L::Spanish);
    assert(SelectLanguage("", NormalizeLanguage("cz"), en) == L::Czech);
    assert(SelectLanguage("", NormalizeLanguage("schinese"), en) == L::Chinese);
    assert(SelectLanguage("", NormalizeLanguage("zh-TW"), ru) == L::English);
    assert(SelectLanguage("", "", 0x0404) == L::English);
    assert(SelectLanguage("", "unknown", ru) == L::English);
    const wchar_t* mixed[] = {L"FarCry2VR.exe", L"-Language=EN", L"-AudioLanguage", L"ru_RU"};
    assert(SelectLanguage(ParseLanguage(4,mixed,false), "russian", ru) == L::English);
    assert(ParseLanguage(4,mixed,true) == "russian");
    const wchar_t* overrides[] = {L"FC2", L"-GameProfile_Language", L"RUSSIAN"};
    assert(SelectLanguage(ParseLanguage(3,overrides,false), "english", en) == L::Russian);
    const wchar_t* audio[] = {L"FC2", L"-AudioLanguage=ru"};
    assert(ParseLanguage(2,audio,false).empty());

    std::set<std::wstring_view> entries;
    for (const auto& entry : fc2vr::language::notebook) {
        assert(entries.insert(entry.english).second);
        assert(Translate(entry.english,L::English) == entry.english);
        for (size_t i = 0; i < std::size(entry.text); ++i) {
            if (i+1 >= languageCount) {
                for (const auto* c = entry.text[i]; *c; ++c)
                    assert(*c < 0x100 || *c == L'—');
            }
            assert(*entry.text[i] && Translate(entry.english,static_cast<L>(i+1)) == entry.text[i]);
        }
    }
    for (const auto& def : ::notebook::kDefinitions) {
        assert(entries.count(def.label));
        if (def.choices) for (int i=0; i<=def.maximum; ++i) assert(entries.count(def.choices[i]));
    }
    // Nitro slider values replace the static labels while the page is open.
    for (const auto* format : {L"Speed increase  +%d%%", L"Burst duration  %d s",
                               L"Cooldown  %d s", L"Sound volume  %d%%"})
        assert(entries.count(format));
    for (const auto& field : ::notebook::setup::Fields) {
        assert(entries.count(field.label));
        for (size_t i=0; i<field.count; ++i) assert(entries.count(field.labels[i]));
    }
    for (int i=0; i<int(::notebook::Page::Count); ++i) assert(entries.count(::notebook::PageTitle(::notebook::Page(i))));
    using namespace fc2vr::tutorial;
    using namespace fc2vr::gameplay_bindings;
    // Cover Frame-only inputs, asymmetric pairs and Index labels as well as
    // the generic names on the model's binding rows.
    for (int key=0; key<int(Input::Count); ++key)
        for (int profile=0; profile<8; ++profile)
            assert(entries.count(Label(Input(key),profile & 1,profile & 2,profile & 4)));
    Settings settings;
    assert(RussianCarText(Crc("TU24_MESSAGE"),settings).find(L"A справа") != std::wstring::npos);
    settings.repair = true;
    assert(RussianCarText(Crc("TU24_MESSAGE"),settings).find(L"капот") != std::wstring::npos);
    settings.frameLeft = true;
    assert(RussianCarText(Crc("TU15_MESSAGE"),settings).find(L"Крестовина вверх") != std::wstring::npos);
    settings.bindings[Action::Map] = Input::Off;
    assert(RussianCarText(Crc("TU15_MESSAGE"),settings).find(L"Назначьте") != std::wstring::npos);
    assert(RussianCarText(Crc("TU33_MESSAGE"),settings).find(L"Нажмите левый стик") != std::wstring::npos);
    assert(RussianCarText(Crc("TU10_HEADER"),settings).empty());
    const wchar_t dynamic[] = L"Testing 123";
    assert(Translate(dynamic,L::French) == dynamic);
    assert(Translate(dynamic,L::Count) == dynamic);
    assert(!Translate(nullptr,L::Italian));
}
