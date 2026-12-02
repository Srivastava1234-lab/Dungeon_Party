#pragma once

#include <chrono>
#include <ctime>
#include <iomanip>
#include <sstream>
#include <string>

// Saved times stay in UTC. Only the text shown to the player uses local time.
inline std::string localMatchTime(const std::string& utc) {
    std::tm parsed{};
    std::istringstream input(utc);
    input >> std::get_time(&parsed, "%Y-%m-%dT%H:%M:%SZ");
    if (utc.size() != 20 || input.fail() || input.peek() != std::char_traits<char>::eof())
        return "Unknown time";

    using namespace std::chrono;
    const year_month_day date{year{parsed.tm_year + 1900},
                              month{static_cast<unsigned>(parsed.tm_mon + 1)},
                              day{static_cast<unsigned>(parsed.tm_mday)}};
    if (!date.ok() || parsed.tm_year < 70 || parsed.tm_hour > 23 ||
        parsed.tm_min > 59 || parsed.tm_sec > 59)
        return "Unknown time";

    const auto instant = sys_days{date} + hours{parsed.tm_hour} +
                         minutes{parsed.tm_min} + seconds{parsed.tm_sec};
    const std::time_t timestamp = system_clock::to_time_t(instant);
    std::tm local{};
#ifdef _WIN32
    if (localtime_s(&local, &timestamp) != 0) return "Unknown time";
#else
    if (localtime_r(&timestamp, &local) == nullptr) return "Unknown time";
#endif
    char text[32]{};
    if (std::strftime(text, sizeof(text), "%Y-%m-%d %H:%M", &local) == 0)
        return "Unknown time";
    return text;
}
