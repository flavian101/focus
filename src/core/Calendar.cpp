#include "core/Calendar.h"

#include <cstdint>
#include <cstdio>

namespace focus {

namespace {

// Howard Hinnant's civil-calendar algorithms: days since 1970-01-01 <-> year, month, day.
std::int64_t daysFromCivil(std::int64_t y, unsigned m, unsigned d) {
    y -= m <= 2;
    const std::int64_t era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe     = static_cast<unsigned>(y - era * 400);
    const unsigned doy     = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1;
    const unsigned doe     = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + static_cast<std::int64_t>(doe) - 719468;
}

void civilFromDays(std::int64_t z, std::int64_t& y, unsigned& m, unsigned& d) {
    z += 719468;
    const std::int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const unsigned doe     = static_cast<unsigned>(z - era * 146097);
    const unsigned yoe     = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    y                      = static_cast<std::int64_t>(yoe) + era * 400;
    const unsigned doy     = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const unsigned mp      = (5 * doy + 2) / 153;
    d                      = doy - (153 * mp + 2) / 5 + 1;
    m                      = mp < 10 ? mp + 3 : mp - 9;
    y += m <= 2;
}

bool digits(std::string_view s) {
    if (s.empty()) return false;
    for (char c : s) {
        if (c < '0' || c > '9') return false;
    }
    return true;
}

std::string format(std::int64_t y, unsigned m, unsigned d) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "%04lld-%02u-%02u", static_cast<long long>(y), m, d);
    return buf;
}

}  // namespace

std::optional<std::string> daysBefore(std::string_view day, int days) {
    if (day.size() != 10 || day[4] != '-' || day[7] != '-') return std::nullopt;
    const auto ys = day.substr(0, 4), ms = day.substr(5, 2), ds = day.substr(8, 2);
    if (!digits(ys) || !digits(ms) || !digits(ds)) return std::nullopt;
    const std::int64_t y = std::stoi(std::string(ys));
    const unsigned m     = static_cast<unsigned>(std::stoi(std::string(ms)));
    const unsigned d     = static_cast<unsigned>(std::stoi(std::string(ds)));
    if (m < 1 || m > 12 || d < 1 || d > 31) return std::nullopt;

    const std::int64_t n = daysFromCivil(y, m, d);
    // Round-trip: a date that does not exist (February 30th) comes back as a different one.
    std::int64_t y2;
    unsigned m2, d2;
    civilFromDays(n, y2, m2, d2);
    if (y2 != y || m2 != m || d2 != d) return std::nullopt;

    civilFromDays(n - days, y2, m2, d2);
    if (y2 < 0 || y2 > 9999) return std::nullopt;
    return format(y2, m2, d2);
}

}  // namespace focus
