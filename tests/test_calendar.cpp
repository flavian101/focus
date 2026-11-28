#include <doctest/doctest.h>

#include "core/Calendar.h"

using namespace focus;

TEST_CASE("calendar: stepping back within a month") {
    CHECK(daysBefore("2026-11-23", 0) == "2026-11-23");
    CHECK(daysBefore("2026-11-23", 1) == "2026-11-22");
    CHECK(daysBefore("2026-11-23", 22) == "2026-11-01");
}

TEST_CASE("calendar: across month and year boundaries") {
    CHECK(daysBefore("2026-11-23", 30) == "2026-10-24");
    CHECK(daysBefore("2026-11-23", 23) == "2026-10-31");
    CHECK(daysBefore("2026-01-01", 1) == "2025-12-31");
    CHECK(daysBefore("2026-03-01", 1) == "2026-02-28");
    CHECK(daysBefore("2026-11-23", 365) == "2025-11-23");
}

TEST_CASE("calendar: leap years") {
    CHECK(daysBefore("2024-03-01", 1) == "2024-02-29");   // 2024 has a February 29th
    CHECK(daysBefore("2023-03-01", 1) == "2023-02-28");   // 2023 does not
    CHECK(daysBefore("2100-03-01", 1) == "2100-02-28");   // a century year that is not a leap year
    CHECK(daysBefore("2000-03-01", 1) == "2000-02-29");   // but every fourth century year is
    CHECK(daysBefore("2025-02-28", 366) == "2024-02-28"); // a year of 366 days back over the leap day
}

TEST_CASE("calendar: a negative number steps forward") {
    CHECK(daysBefore("2026-11-30", -1) == "2026-12-01");
    CHECK(daysBefore("2026-12-31", -1) == "2027-01-01");
    CHECK(daysBefore("2024-02-28", -1) == "2024-02-29");
}

TEST_CASE("calendar: stepping back and forward gives the same date") {
    for (int n : {1, 7, 30, 90, 365, 1000}) {
        auto back = daysBefore("2026-11-23", n);
        REQUIRE(back.has_value());
        CHECK(daysBefore(*back, -n) == "2026-11-23");
    }
}

TEST_CASE("calendar: anything that is not a real date is refused") {
    for (auto bad : {"", "2026-11", "2026-1-1", "2026/11/23", "abcd-ef-gh", "2026-13-01", "2026-00-10", "2026-11-00",
                     "2026-11-31", "2026-02-30", "2023-02-29", "2026-11-2x", " 2026-11-23"}) {
        CHECK_FALSE(daysBefore(bad, 1).has_value());
    }
}
