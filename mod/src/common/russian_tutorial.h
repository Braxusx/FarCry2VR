#pragma once
#include "binding_capture.h"
#include "notebook_language.h"
#include "vr_tutorial.h"

namespace fc2vr::tutorial {
// Only replace instructions for the opening repair and its follow-up lessons.
// Unhandled keys still come from the installed game translation.
inline std::wstring RussianCarText(uint32_t key, const Settings& s) {
    using A = gameplay_bindings::Action;
    using gameplay_bindings::Input;
    const auto press = [&](A action, const wchar_t* suffix, const wchar_t* name) -> std::wstring {
        if (s.driver && (action == A::Map || action == A::Reload))
            return std::wstring(action == A::Map ? L"Нажмите Y" : L"Нажмите B") + suffix;
        const auto input = s.bindings[action];
        if (!gameplay_bindings::ValidInput(input) || input == Input::Off)
            return std::wstring(L"Назначьте кнопку «") + name + L"» в настройках VR.";
        switch (input) {
            case Input::LeftStickClick:  return std::wstring(L"Нажмите левый стик") + suffix;
            case Input::RightStickClick: return std::wstring(L"Нажмите правый стик") + suffix;
            case Input::RightStickUp:    return std::wstring(L"Отклоните правый стик вверх") + suffix;
            case Input::RightStickDown:  return std::wstring(L"Отклоните правый стик вниз") + suffix;
            default: break;
        }
        const auto label = gameplay_bindings::Label(input, s.frameLeft, s.frameRight, s.indexLeft);
        return std::wstring(L"Нажмите «") + language::Translate(label, language::Language::Russian) + L"»" + suffix;
    };
    switch (key) {
        case Crc("TU24_MESSAGE"): {
            std::wstring repair = s.repair ? L"Поднимите капот, удерживая хват. Установите ключ, отпустите и снова возьмитесь за рукоятку. Качайте её в стороны."
                : press(A::Use, L" у двигателя для ремонта.", L"Действие");
            return repair + L" Ехать можно после урока по карте и звонка.";
        }
        case Crc("TU07_MESSAGE"): case Crc("TU07_MESSAGE_PS3"):
        case Crc("TU15_MESSAGE"): case Crc("TU15_MESSAGE_PS3"):
            return press(A::Map, L", чтобы ответить на звонок.", L"Карта");
        case Crc("TU11_MESSAGE"): case Crc("TU11_MESSAGE_PS3"):
            return std::wstring(s.frameRight ? L"Нажмите Menu справа" : s.steamVr ?
                (s.indexLeft ? L"Нажмите обе A сразу" : L"Нажмите A и X вместе") : L"Нажмите Menu слева")
                + L", чтобы открыть цели в блокноте. Нажмите B, чтобы продолжить. Пройдите урок по карте перед поездкой.";
        case Crc("TU13_MESSAGE"): case Crc("TU13_MESSAGE_PS3"): case Crc("TU37_MESSAGE"):
            return press(A::Map, L", чтобы достать карту и GPS.", L"Карта");
        case Crc("TU41_MESSAGE"): case Crc("TU41_MESSAGE_PS3"):
            return press(A::Map, L" ещё раз, чтобы убрать карту.", L"Карта");
        case Crc("TU33_MESSAGE"): case Crc("TU33_MESSAGE_WIN32"):
            return std::wstring(s.armSprint ? L"Двигайтесь вперёд и размахивайте руками. Можно также использовать кнопку. " : L"Двигайтесь вперёд. ")
                + press(A::Sprint, L", чтобы бежать.", L"Бег");
        case Crc("TU09_MESSAGE"):
            return press(A::Reload, L" для смены масштаба. Повторяйте, пока игра не предложит убрать карту.", L"Перезарядка");
        case Crc("TU14_MESSAGE"):
            return press(A::Reload, L" на открытой карте для смены масштаба. Вблизи важных мест доступна местная карта.", L"Перезарядка");
        default: return {};
    }
}
} // namespace fc2vr::tutorial
