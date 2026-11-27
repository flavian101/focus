#include <doctest/doctest.h>

#include "core/TitleTracker.h"

using namespace focus;
using namespace std::chrono_literals;
using Cat   = ActivityCategory;
using Clock = TitleTracker::Clock;

namespace {
const Clock::time_point t0 = Clock::time_point{} + 1h;

// Sample every 5 s for `seconds` on one title, and return when the next thing starts. The interval since the last
// sample is credited when the NEXT sample arrives, so a watch is always followed by another watch or a finish().
Clock::time_point watch(TitleTracker& t, Clock::time_point at, const std::string& title, int seconds, Cat c = Cat::Neutral,
                        const std::string& day = "2026-11-23", const SampleSignals& sig = {}) {
    for (int s = 0; s < seconds; s += 5) t.record(at + std::chrono::seconds(s), day, c, "chrome", title, sig);
    return at + std::chrono::seconds(seconds);
}
void finish(TitleTracker& t, Clock::time_point at, const SampleSignals& sig = {}) { t.record(at, "2026-11-23", Cat::Neutral, "chrome", "", sig); }

const TitleSlice* find(const std::vector<TitleSlice>& v, const std::string& title, Cat c = Cat::Neutral) {
    for (const auto& s : v) if (s.title == title && s.category == c) return &s;
    return nullptr;
}
}  // namespace

TEST_CASE("titles: a title has to earn its place with a minute of your time") {
    TitleTracker t;
    finish(t, watch(t, t0, "Inbox", 55));
    CHECK(t.takeAll().empty());                       // 55 seconds: not yet

    TitleTracker u;
    finish(u, watch(u, t0, "Inbox", 60));
    auto got = u.takeAll();
    REQUIRE(got.size() == 1);
    CHECK(got[0].title == "Inbox");
    CHECK(got[0].seconds == 60);                      // and it gets ALL of its time, including the part before it qualified
    CHECK(got[0].visits == 1);
    CHECK(got[0].app == "chrome");
    CHECK(got[0].day == "2026-11-23");
}

TEST_CASE("titles: time on a title adds up across visits, so two tabs you keep swapping between both count") {
    TitleTracker t;
    auto at = watch(t, t0, "Docs", 30);
    at      = watch(t, at, "Chat", 30);
    at      = watch(t, at, "Docs", 30);
    finish(t, at);
    auto got = t.takeAll();
    REQUIRE(got.size() == 1);                         // Docs reached a minute in total; Chat only half
    CHECK(got[0].title == "Docs");
    CHECK(got[0].seconds == 60);
    CHECK(got[0].visits == 2);                        // you went there twice
}

TEST_CASE("titles: flicking through many tabs leaves no list of pages") {
    TitleTracker t;
    auto at = t0;
    for (int i = 0; i < 30; ++i) at = watch(t, at, "tab " + std::to_string(i), 10);
    finish(t, at);
    CHECK(t.takeAll().empty());                       // thirty pages, ten seconds each: none of them qualifies
    CHECK(t.trackedTitles() == 30);                   // still being watched...
    CHECK(t.takeFlushable(at + 11min).empty());
    CHECK(t.trackedTitles() == 0);                    // ...and tidied away once they can no longer qualify
}

TEST_CASE("titles: the time has to add up within ten minutes, not across a whole day") {
    TitleTracker t;
    auto at = watch(t, t0, "Article", 30);
    at      = watch(t, at, "Long video", 660);         // eleven minutes elsewhere
    at      = watch(t, at, "Article", 40);             // back to the article: 30 s ago-ish, but eleven minutes ago really
    finish(t, at);
    auto got = t.takeAll();
    CHECK(find(got, "Long video") != nullptr);
    CHECK(find(got, "Article") == nullptr);           // 30 + 40 would be 70, but they are too far apart to be one stretch
}

TEST_CASE("titles: samples with no title credit nobody") {
    TitleTracker t;
    auto at = watch(t, t0, "Docs", 30);
    at      = watch(t, at, "", 30);                    // a private window, an excluded app, or no title at all
    at      = watch(t, at, "Docs", 30);
    finish(t, at);
    auto got = t.takeAll();
    REQUIRE(got.size() == 1);
    CHECK(got[0].seconds == 60);                      // not 90
}

TEST_CASE("titles: input and scrolling are credited to the page they happened on") {
    TitleTracker t;
    SampleSignals sig;
    sig.input = true; sig.scrollEvents = 2; sig.keyEvents = 1; sig.clickEvents = 0;
    finish(t, watch(t, t0, "Feed", 60, Cat::Distraction, "2026-11-23", sig), sig);
    auto got = t.takeAll();
    REQUIRE(got.size() == 1);
    CHECK(got[0].activeSeconds == 60);
    CHECK(got[0].scrollEvents == 24);                 // twelve intervals; the very first sample has no interval behind it
    CHECK(got[0].keyEvents == 12);
}

TEST_CASE("titles: taking back an idle stretch takes it from the page too") {
    TitleTracker t;
    watch(t, t0, "Video", 600);
    t.recordAway(t0 + 600s, 300s);                     // you walked off five minutes ago
    auto got = t.takeAll();
    REQUIRE(got.size() == 1);
    CHECK(got[0].seconds == 300);                     // 600 recorded, 300 of them were nobody watching
}

TEST_CASE("titles: the newest minutes are held back from saving, so they can still be taken back") {
    TitleTracker t;
    finish(t, watch(t, t0, "Video", 600));
    auto early = t.takeFlushable(t0 + 600s);
    REQUIRE(early.size() == 1);
    CHECK(early[0].seconds == 240);                   // 600 s minus the newest 360 s
    auto rest = t.takeAll();
    REQUIRE(rest.size() == 1);
    CHECK(rest[0].seconds == 360);                    // nothing lost: 240 + 360
}

TEST_CASE("titles: stepping away after part of it was saved still gives the right total") {
    TitleTracker t;
    watch(t, t0, "Video", 600);
    auto saved = t.takeFlushable(t0 + 595s);
    REQUIRE(saved.size() == 1);
    CHECK(saved[0].seconds == 235);
    t.recordAway(t0 + 600s, 300s);                     // the idle five minutes fall inside what was held back
    auto rest = t.takeAll();
    REQUIRE(rest.size() == 1);
    CHECK(saved[0].seconds + rest[0].seconds == 300); // the same answer as if nothing had been saved in between
}

TEST_CASE("titles: a stretch away is only taken back once, however often it is noticed") {
    TitleTracker t;
    watch(t, t0, "Video", 600);
    t.recordAway(t0 + 600s, 300s);
    t.recordAway(t0 + 605s, 305s);                     // still away at the next sample
    t.recordAway(t0 + 610s, 310s);
    auto got = t.takeAll();
    REQUIRE(got.size() == 1);
    CHECK(got[0].seconds == 300);
}

TEST_CASE("titles: nothing is credited across a pause") {
    TitleTracker t;
    watch(t, t0, "Docs", 60);
    t.forget();                                        // tracking was switched off
    finish(t, watch(t, t0 + 200s, "Docs", 60));        // and back on a few minutes later, inside the ten minute window
    auto got = t.takeAll();
    REQUIRE(got.size() == 1);
    CHECK(got[0].seconds == 115);                     // 55 + 60: neither the last interval before the pause nor the gap is counted
}

TEST_CASE("titles: a long gap (sleep) is credited as at most a few seconds, with no engagement") {
    TitleTracker t;
    SampleSignals sig;
    sig.input = true; sig.scrollEvents = 9;
    t.record(t0, "2026-11-23", Cat::Focus, "chrome", "Docs");
    t.record(t0 + 2h, "2026-11-23", Cat::Focus, "chrome", "Docs", sig);       // the laptop slept for two hours
    finish(t, watch(t, t0 + 2h + 5s, "Docs", 55, Cat::Focus));                // then a minute of normal use, so it qualifies
    auto got = t.takeAll();
    REQUIRE(got.size() == 1);
    CHECK(got[0].seconds == 75);                      // 15 (the capped gap) + 60: the two hours of sleep are not in it
    CHECK(got[0].scrollEvents == 0);
}

TEST_CASE("titles: the same page on two days is two entries") {
    TitleTracker t;
    auto at = watch(t, t0, "Docs", 60, Cat::Neutral, "2026-11-23");
    at      = watch(t, at, "Docs", 60, Cat::Neutral, "2026-11-24");
    t.record(at, "2026-11-24", Cat::Neutral, "chrome", "");
    auto got = t.takeAll();
    REQUIRE(got.size() == 2);
    CHECK(got[0].day != got[1].day);
}

TEST_CASE("titles: the same page under two labels is two entries, each with its own time") {
    TitleTracker t;
    auto at = watch(t, t0, "Video", 60, Cat::Distraction);
    at      = watch(t, at, "Video", 60, Cat::Focus);   // you corrected the label partway through
    finish(t, at);
    auto got = t.takeAll();
    REQUIRE(got.size() == 2);
    CHECK(find(got, "Video", Cat::Distraction)->seconds >= 55);
    CHECK(find(got, "Video", Cat::Focus)->seconds >= 55);
}

TEST_CASE("titles: correcting a label carries the time already measured, and the title in front now") {
    TitleTracker t;
    auto at = watch(t, t0, "Lecture", 40, Cat::Distraction);   // not qualified yet, and wrongly labelled
    t.recategorize("2026-11-23", "chrome", "Lecture", Cat::Focus);
    at = watch(t, at, "Lecture", 30, Cat::Focus);
    finish(t, at);
    auto got = t.takeAll();
    REQUIRE(got.size() == 1);
    CHECK(got[0].category == Cat::Focus);
    CHECK(got[0].seconds == 70);                      // the 35 s measured before the correction + what came after
}

TEST_CASE("titles: correcting a label merges with time the title already had under the new label") {
    TitleTracker t;
    auto at = watch(t, t0, "Lecture", 60, Cat::Focus);
    at      = watch(t, at, "Lecture", 60, Cat::Distraction);
    finish(t, at);
    t.recategorize("2026-11-23", "chrome", "Lecture", Cat::Focus);
    auto got = t.takeAll();
    REQUIRE(got.size() == 1);
    CHECK(got[0].category == Cat::Focus);
    CHECK(got[0].seconds == 120);
}

TEST_CASE("titles: after everything is saved, stepping away cannot take back what is already saved") {
    TitleTracker t;
    watch(t, t0, "Video", 100);
    auto saved = t.takeAll();
    REQUIRE(saved.size() == 1);
    t.recordAway(t0 + 100s, 300s);
    CHECK(t.takeAll().empty());                       // nothing goes negative, nothing is invented
}

TEST_CASE("titles: pending shows what qualified but is not saved yet, and changes nothing") {
    TitleTracker t;
    finish(t, watch(t, t0, "Video", 120));
    watch(t, t0 + 200s, "Never qualifies", 20);

    auto peek = t.pending();
    REQUIRE(peek.size() == 1);                        // the title that never qualified is not in it
    CHECK(peek[0].title == "Video");
    CHECK(peek[0].seconds == 120);                    // includes the newest seconds that are still held back
    CHECK(t.pending().size() == 1);                   // looking twice changes nothing

    auto saved = t.takeAll();
    REQUIRE(saved.size() == 1);
    CHECK(saved[0].seconds == 120);                   // and what was shown is exactly what gets saved
    CHECK(t.pending().empty());
}

TEST_CASE("titles: deleting a day forgets that day only, including the title in front right now") {
    TitleTracker t;
    auto at = watch(t, t0, "Docs", 60, Cat::Neutral, "2026-11-23");
    at      = watch(t, at, "Docs", 60, Cat::Neutral, "2026-11-24");
    t.discardDay("2026-11-24");                        // the user deleted today's data while still on that page
    at = watch(t, at + 5s, "Docs", 60, Cat::Neutral, "2026-11-24");
    finish(t, at);
    auto got = t.takeAll();
    for (const auto& s : got) {
        if (s.day == "2026-11-24") CHECK(s.seconds <= 60);   // only what was measured after the deletion
    }
    bool kept = false;
    for (const auto& s : got) if (s.day == "2026-11-23") kept = true;
    CHECK(kept);                                       // the other day is untouched
}

TEST_CASE("titles: forgetting an app drops what was measured for it, on every day, and nothing else") {
    TitleTracker t;
    auto at = watch(t, t0, "Vault", 60, Cat::Neutral, "2026-11-23");   // app "chrome" in this helper, standing in for the app
    t.discardApp("chrome");
    at = watch(t, at + 5s, "Docs", 60, Cat::Neutral, "2026-11-23");
    CHECK(t.trackedTitles() >= 1);
    t.discardApp("keepass");                                           // an app that was never measured: nothing happens
    CHECK(t.trackedTitles() >= 1);
    t.discardApp("chrome");
    CHECK(t.trackedTitles() == 0);
    CHECK(t.takeAll().empty());
}
