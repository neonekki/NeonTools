/* SPDX-License-Identifier: GPL-3.0-only
 *
 * PicoStart — Windows 11 Start/search for SynergyOS
 * Derived from "Everything & Power Tools in the Start Menu" by bardelyne
 * https://github.com/bardelyne/start-everything
 */
#pragma once

#include <atomic>
#include <string>
#include <string_view>

namespace i18n {

enum class Key {
    SearchAnything,
    Apps,
    Files,
    Settings,
    Calculator,
    Converter,
    CopyHint,
    CopyResultHint,
    NotRunning,
    NoItems,
    Scientific,
    BaseRadix,
    Length,
    Mass,
    Temperature,
    Speed,
    Area,
    Volume,
    Data,
    DataRate,
    Time,
    Pressure,
    Energy,
    Power,
    Angle,
    Frequency,
    Count
};

inline constexpr const wchar_t* kEnglish[static_cast<size_t>(Key::Count)] = {
    L"Search Anything",
    L"Apps",
    L"Files",
    L"Settings",
    L"Calculator",
    L"Converter",
    L"Enter to copy",
    L"Enter to copy result",
    L"Everything is not running",
    L"No items",
    L"Scientific",
    L"Base / radix",
    L"Length",
    L"Mass",
    L"Temperature",
    L"Speed",
    L"Area",
    L"Volume",
    L"Data",
    L"Data rate",
    L"Time",
    L"Pressure",
    L"Energy",
    L"Power",
    L"Angle",
    L"Frequency",
};

inline const wchar_t* Text(Key key) {
    const size_t i = static_cast<size_t>(key);
    return i < static_cast<size_t>(Key::Count) ? kEnglish[i] : L"";
}

inline std::wstring Label(std::wstring_view english) {
    static constexpr struct {
        const wchar_t* english;
        Key key;
    } labels[] = {
        {L"Length", Key::Length},
        {L"Mass", Key::Mass},
        {L"Temperature", Key::Temperature},
        {L"Speed", Key::Speed},
        {L"Area", Key::Area},
        {L"Volume", Key::Volume},
        {L"Data", Key::Data},
        {L"Data rate", Key::DataRate},
        {L"Time", Key::Time},
        {L"Pressure", Key::Pressure},
        {L"Energy", Key::Energy},
        {L"Power", Key::Power},
        {L"Angle", Key::Angle},
        {L"Frequency", Key::Frequency},
        {L"Base Radix", Key::BaseRadix},
        {L"Apps", Key::Apps},
        {L"Files", Key::Files},
        {L"Settings", Key::Settings},
        {L"Calculator", Key::Calculator},
        {L"Converter", Key::Converter},
    };
    for (const auto& entry : labels) {
        if (english == entry.english)
            return Text(entry.key);
    }
    return std::wstring(english);
}

}  // namespace i18n
