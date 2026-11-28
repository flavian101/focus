#pragma once
#include <optional>
#include <string>
#include <string_view>

namespace focus {

// Steps back `days` from a local date written "YYYY-MM-DD" and returns the result in the same form:
// daysBefore("2026-11-23", 30) == "2026-10-24". A negative number steps forward. Returns nullopt if `day` is not a real
// date (wrong shape, month 13, February 30th). Pure calendar arithmetic: no time zones, no clock.
std::optional<std::string> daysBefore(std::string_view day, int days);

}  // namespace focus
