#include "SettingsDialogs.h"

#include <array>
#include <cctype>

namespace Kohiko
{
std::span<const std::string_view> ClockFormats(bool date)
{
    static constexpr std::array<std::string_view, 4> clock{"%H:%M", "%H:%M:%S", "%I:%M %p", "%I:%M:%S %p"};
    static constexpr std::array<std::string_view, 6> calendar{
        "%A, %d %B %Y", "%d.%m.%Y", "%d/%m/%Y", "%Y-%m-%d", "%d %B", "%a, %d %b"};
    if (date) return calendar;
    return clock;
}

std::string FormatSettingsTime(const std::string& format, std::time_t when)
{
    std::tm local{};
    char buffer[256]{};
    if (!localtime_r(&when, &local)) return {};
    return std::strftime(buffer, sizeof(buffer), format.c_str(), &local) ? buffer : "";
}

std::string ValidateClockFormat(const std::string& format)
{
    if (format.empty()) return "Enter a format.";
    if (format.find_first_of("\r\n\t") != std::string::npos)
        return "Keep the format on one line.";
    constexpr std::string_view flags = "_-0^#+";
    constexpr std::string_view specifiers = "aAbBcCdDeFgGhHIjklmMnNpPrRsStTuUVwWxXyYzZ%";
    for (std::size_t i = 0; i < format.size(); ++i)
    {
        if (format[i] != '%') continue;
        ++i;
        while (i < format.size() && flags.find(format[i]) != std::string_view::npos) ++i;
        while (i < format.size() && std::isdigit(static_cast<unsigned char>(format[i]))) ++i;
        if (i < format.size() && (format[i] == 'E' || format[i] == 'O')) ++i;
        if (i == format.size() || specifiers.find(format[i]) == std::string_view::npos)
            return "Use a recognized format code. Enter %% for a percent sign.";
        if (format[i] == 'n' || format[i] == 't')
            return "The clock and date preview use one line.";
    }
    if (FormatSettingsTime(format).empty()) return "The preview is empty or too long.";
    return {};
}

}
