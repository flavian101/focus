#include <doctest/doctest.h>

#include "core/DoomScroll.h"

using namespace focus;
using Cat = ActivityCategory;

namespace {
ActivityBucket minute(int m, Cat c, const char* app, int scrolls, int keys = 0, int switches = 0, int seconds = 60) {
    ActivityBucket b{"2026-11-23", m, c, c == Cat::Away ? "" : app, seconds};
    b.scrollEvents = scrolls;
    b.keyEvents    = keys;
    b.switches     = switches;
    b.activeSeconds = seconds;
    return b;
}

// `count` minutes in a row starting at `from`
std::vector<ActivityBucket> stretch(int from, int count, Cat c, const char* app, int scrolls, int keys = 0, int switches = 0) {
    std::vector<ActivityBucket> out;
    for (int i = 0; i < count; ++i) out.push_back(minute(from + i, c, app, scrolls, keys, switches));
    return out;
}

void append(std::vector<ActivityBucket>& to, const std::vector<ActivityBucket>& more) { to.insert(to.end(), more.begin(), more.end()); }
}  // namespace

TEST_CASE("doom: a long stretch of steady scrolling with no typing, outside work, is flagged") {
    auto day  = stretch(14 * 60, 12, Cat::Distraction, "chrome", 30);
    auto runs = detectDoomScroll(day);
    REQUIRE(runs.size() == 1);
    CHECK(runs[0].kind == DoomScrollKind::Scrolling);
    CHECK(runs[0].startMinute == 14 * 60);
    CHECK(runs[0].endMinute == 14 * 60 + 11);
    CHECK(runs[0].minutes == 12);
    CHECK(runs[0].scrolls == 360);
    CHECK(runs[0].app == "chrome");
    CHECK(runs[0].category == Cat::Distraction);
}

TEST_CASE("doom: a short stretch is not worth mentioning") {
    CHECK(detectDoomScroll(stretch(600, 7, Cat::Distraction, "chrome", 30)).empty());
    CHECK(detectDoomScroll(stretch(600, 8, Cat::Distraction, "chrome", 30)).size() == 1);   // eight is the minimum
}

TEST_CASE("doom: one quiet minute inside the stretch does not end it, two do") {
    auto one = stretch(600, 5, Cat::Distraction, "chrome", 30);
    append(one, {minute(605, Cat::Distraction, "chrome", 2)});                    // a quiet minute
    append(one, stretch(606, 5, Cat::Distraction, "chrome", 30));
    auto runs = detectDoomScroll(one);
    REQUIRE(runs.size() == 1);
    CHECK(runs[0].startMinute == 600);
    CHECK(runs[0].endMinute == 610);                                              // the span includes the quiet minute...
    CHECK(runs[0].minutes == 10);                                                 // ...but only ten minutes actually qualified

    auto two = stretch(600, 5, Cat::Distraction, "chrome", 30);
    append(two, {minute(605, Cat::Distraction, "chrome", 2), minute(606, Cat::Distraction, "chrome", 2)});
    append(two, stretch(607, 5, Cat::Distraction, "chrome", 30));
    CHECK(detectDoomScroll(two).empty());                                         // split into two stretches of five: both too short
}

TEST_CASE("doom: minutes with no data at all also count as a gap") {
    auto day = stretch(600, 5, Cat::Distraction, "chrome", 30);
    append(day, stretch(608, 5, Cat::Distraction, "chrome", 30));                 // minutes 605-607 were not recorded
    CHECK(detectDoomScroll(day).empty());
}

TEST_CASE("doom: typing means you are doing something") {
    CHECK(detectDoomScroll(stretch(600, 12, Cat::Neutral, "chrome", 30, 40)).empty());
    CHECK(detectDoomScroll(stretch(600, 12, Cat::Neutral, "chrome", 30, 5)).size() == 1);     // a few keys: still scrolling
    CHECK(detectDoomScroll(stretch(600, 12, Cat::Neutral, "chrome", 30, 6)).empty());         // six is typing
}

TEST_CASE("doom: scrolling needs to reach the floor") {
    CHECK(detectDoomScroll(stretch(600, 12, Cat::Distraction, "chrome", 14)).empty());
    CHECK(detectDoomScroll(stretch(600, 12, Cat::Distraction, "chrome", 15)).size() == 1);
}

TEST_CASE("doom: focus time and AI time are never flagged, however much it scrolls") {
    CHECK(detectDoomScroll(stretch(600, 12, Cat::Focus, "code", 60)).empty());
    CHECK(detectDoomScroll(stretch(600, 12, Cat::AiAssistant, "chrome", 60)).empty());
    CHECK(detectDoomScroll(stretch(600, 12, Cat::Away, "", 60)).empty());
}

TEST_CASE("doom: what counts as a lot is measured against how much YOU scroll while working") {
    // someone on a touchpad scrolls 40 times a minute even while focused
    auto day = stretch(540, 20, Cat::Focus, "code", 40, 20);
    auto feedAt = [&](int scrolls) {
        auto d = day;
        append(d, stretch(700, 12, Cat::Distraction, "chrome", scrolls));
        return detectDoomScroll(d);
    };
    CHECK(feedAt(60).empty());                // 60 is not unusual for them: below twice their own 40
    CHECK(feedAt(79).empty());
    REQUIRE(feedAt(80).size() == 1);          // twice their baseline
    CHECK(feedAt(80)[0].startMinute == 700);
}

TEST_CASE("doom: with too little focused scrolling to know your baseline, the floor alone applies") {
    auto day = stretch(540, 5, Cat::Focus, "code", 40, 20);                       // only five minutes: no baseline yet
    append(day, stretch(700, 12, Cat::Distraction, "chrome", 40));
    CHECK(detectDoomScroll(day).size() == 1);
}

TEST_CASE("doom: bouncing between windows is flagged as hopping, even with no scroll counts") {
    auto runs = detectDoomScroll(stretch(600, 10, Cat::Neutral, "chrome", 0, 0, 6));
    REQUIRE(runs.size() == 1);
    CHECK(runs[0].kind == DoomScrollKind::TabHopping);
    CHECK(runs[0].switches == 60);
    CHECK(detectDoomScroll(stretch(600, 10, Cat::Neutral, "chrome", 0, 0, 4)).size() == 1);   // four a minute is the floor
    CHECK(detectDoomScroll(stretch(600, 10, Cat::Neutral, "chrome", 0, 0, 3)).empty());       // three a minute is ordinary
    CHECK(detectDoomScroll(stretch(600, 10, Cat::Focus, "code", 0, 0, 9)).empty());            // and never in focused work
}

TEST_CASE("doom: a minute that is both scrolling and hopping counts as scrolling, once") {
    auto runs = detectDoomScroll(stretch(600, 10, Cat::Distraction, "chrome", 30, 0, 6));
    REQUIRE(runs.size() == 1);
    CHECK(runs[0].kind == DoomScrollKind::Scrolling);
}

TEST_CASE("doom: a minute you were hardly there for says nothing") {
    std::vector<ActivityBucket> day;
    for (int i = 0; i < 12; ++i) day.push_back(minute(600 + i, Cat::Distraction, "chrome", 30, 0, 0, 29));   // 29 seconds each
    CHECK(detectDoomScroll(day).empty());
}

TEST_CASE("doom: the app and label named are those where most of the time went") {
    std::vector<ActivityBucket> day;
    for (int i = 0; i < 10; ++i) {
        day.push_back(minute(600 + i, Cat::Distraction, "chrome", 20, 0, 0, 45));   // most of each minute in chrome
        day.push_back(minute(600 + i, Cat::Neutral, "explorer", 10, 0, 0, 15));
    }
    auto runs = detectDoomScroll(day);
    REQUIRE(runs.size() == 1);
    CHECK(runs[0].app == "chrome");
    CHECK(runs[0].category == Cat::Distraction);
    CHECK(runs[0].scrolls == 300);                                                   // everything scrolled in those minutes
}

TEST_CASE("doom: separate stretches are reported separately, oldest first") {
    auto day = stretch(900, 9, Cat::Distraction, "chrome", 30);                       // the later one first in the data
    append(day, stretch(600, 10, Cat::Neutral, "chrome", 0, 0, 6));                   // hopping, earlier
    auto runs = detectDoomScroll(day);
    REQUIRE(runs.size() == 2);
    CHECK(runs[0].startMinute == 600);
    CHECK(runs[0].kind == DoomScrollKind::TabHopping);
    CHECK(runs[1].startMinute == 900);
    CHECK(runs[1].kind == DoomScrollKind::Scrolling);
}

TEST_CASE("doom: Private mode (no app names) still finds the stretch, with no app to name") {
    auto runs = detectDoomScroll(stretch(600, 10, Cat::Distraction, "", 30));
    REQUIRE(runs.size() == 1);
    CHECK(runs[0].app.empty());
}

TEST_CASE("doom: a day with no engagement numbers has nothing to say") {
    std::vector<ActivityBucket> day;
    for (int i = 0; i < 60; ++i) day.push_back(ActivityBucket{"2026-11-23", 600 + i, Cat::Distraction, "chrome", 60});   // recorded before engagement existed
    CHECK(detectDoomScroll(day).empty());
    CHECK(detectDoomScroll({}).empty());
}
