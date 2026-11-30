#include <doctest/doctest.h>

#include "storage/ActivityRepository.h"
#include "storage/Database.h"
#include "storage/Migrations.h"
#include "storage/TitleRepository.h"

using namespace focus;
using Cat = ActivityCategory;

namespace {
Database freshDb() {
    auto db = Database::open(":memory:");
    migrate(db);
    return db;
}

TitleSlice slice(const char* day, const char* app, const char* title, Cat c, int seconds, int active = 0, int visits = 1,
                 int scroll = 0, int keys = 0, int clicks = 0) {
    TitleSlice s;
    s.day = day; s.app = app; s.title = title; s.category = c;
    s.seconds = seconds; s.activeSeconds = active; s.visits = visits;
    s.scrollEvents = scroll; s.keyEvents = keys; s.clickEvents = clicks;
    return s;
}

ActivityBucket bucket(int minute, Cat c, const char* app, int seconds, int active = 0, int switches = 0, int scroll = 0, int keys = 0,
                      int clicks = 0) {
    ActivityBucket b{"2026-11-23", minute, c, app, seconds};
    b.activeSeconds = active; b.switches = switches; b.scrollEvents = scroll; b.keyEvents = keys; b.clickEvents = clicks;
    return b;
}

int totalSeconds(const std::vector<ActivityBucket>& v) {
    int t = 0;
    for (const auto& b : v) t += b.seconds;
    return t;
}
int secondsIn(const std::vector<ActivityBucket>& v, Cat c, const std::string& app = "") {
    int t = 0;
    for (const auto& b : v) if (b.category == c && (app.empty() || b.app == app)) t += b.seconds;
    return t;
}
}  // namespace

// ---------------------------------------------------------------------------------- titles

TEST_CASE("titles storage: a title round-trips with its time, input and counts") {
    auto db = freshDb();
    TitleRepository repo(db);
    repo.addTitles({slice("2026-11-23", "chrome", "Inbox - Mail", Cat::Neutral, 300, 200, 3, 40, 150, 12)});

    auto got = repo.forDay("2026-11-23");
    REQUIRE(got.size() == 1);
    CHECK(got[0].app == "chrome");
    CHECK(got[0].title == "Inbox - Mail");
    CHECK(got[0].category == Cat::Neutral);
    CHECK(got[0].seconds == 300);
    CHECK(got[0].activeSeconds == 200);
    CHECK(got[0].visits == 3);
    CHECK(got[0].scrollEvents == 40);
    CHECK(got[0].keyEvents == 150);
    CHECK(got[0].clickEvents == 12);
}

TEST_CASE("titles storage: saving the same title again adds to it") {
    auto db = freshDb();
    TitleRepository repo(db);
    repo.addTitles({slice("2026-11-23", "chrome", "Docs", Cat::Focus, 100, 60, 1, 5, 20, 2)});
    repo.addTitles({slice("2026-11-23", "chrome", "Docs", Cat::Focus, 50, 10, 2, 1, 5, 1)});
    auto got = repo.forDay("2026-11-23");
    REQUIRE(got.size() == 1);
    CHECK(got[0].seconds == 150);
    CHECK(got[0].activeSeconds == 70);
    CHECK(got[0].visits == 3);
    CHECK(got[0].scrollEvents == 6);
    CHECK(got[0].keyEvents == 25);
    CHECK(got[0].clickEvents == 3);
}

TEST_CASE("titles storage: the same title under two labels, or on two days, or in two apps, is kept apart") {
    auto db = freshDb();
    TitleRepository repo(db);
    repo.addTitles({slice("2026-11-23", "chrome", "Video", Cat::Distraction, 60), slice("2026-11-23", "chrome", "Video", Cat::Focus, 90),
                    slice("2026-11-24", "chrome", "Video", Cat::Focus, 30), slice("2026-11-23", "msedge", "Video", Cat::Focus, 45)});
    CHECK(repo.forDay("2026-11-23").size() == 3);
    CHECK(repo.forDay("2026-11-24").size() == 1);
    CHECK(repo.forApp("2026-11-23", "chrome").size() == 2);
    CHECK(repo.forApp("2026-11-23", "msedge").size() == 1);
}

TEST_CASE("titles storage: most time first") {
    auto db = freshDb();
    TitleRepository repo(db);
    repo.addTitles({slice("2026-11-23", "chrome", "small", Cat::Neutral, 60), slice("2026-11-23", "chrome", "big", Cat::Neutral, 600),
                    slice("2026-11-23", "chrome", "medium", Cat::Neutral, 200)});
    auto got = repo.forApp("2026-11-23", "chrome");
    REQUIRE(got.size() == 3);
    CHECK(got[0].title == "big");
    CHECK(got[1].title == "medium");
    CHECK(got[2].title == "small");
}

TEST_CASE("titles storage: slices with no time, no title, or the Away label are skipped, and bad numbers are clamped") {
    auto db = freshDb();
    TitleRepository repo(db);
    CHECK_NOTHROW(repo.addTitles({}));
    repo.addTitles({slice("2026-11-23", "chrome", "none", Cat::Neutral, 0), slice("2026-11-23", "chrome", "", Cat::Neutral, 60),
                    slice("2026-11-23", "chrome", "away", Cat::Away, 60)});
    CHECK(repo.forDay("2026-11-23").empty());

    repo.addTitles({slice("2026-11-23", "chrome", "odd", Cat::Neutral, 30, 999, -4, -1, -1, -1)});
    auto got = repo.forDay("2026-11-23");
    REQUIRE(got.size() == 1);
    CHECK(got[0].activeSeconds == 30);   // input never exceeds the time it belongs to
    CHECK(got[0].visits == 0);
    CHECK(got[0].scrollEvents == 0);
}

TEST_CASE("titles storage: the database itself refuses an empty title or an unknown label") {
    auto db = freshDb();
    CHECK_THROWS_AS(db.exec("INSERT INTO activity_titles (day, app, title, category) VALUES ('d', 'a', '', 'focus');"), StorageError);
    CHECK_THROWS_AS(db.exec("INSERT INTO activity_titles (day, app, title, category) VALUES ('d', 'a', 't', 'away');"), StorageError);
    CHECK_THROWS_AS(db.exec("INSERT INTO activity_titles (day, app, title, category, seconds) VALUES ('d', 'a', 't', 'focus', -5);"), StorageError);
}

TEST_CASE("titles storage: relabelling moves the title's rows and merges with the new label") {
    auto db = freshDb();
    TitleRepository repo(db);
    repo.addTitles({slice("2026-11-23", "chrome", "Lecture", Cat::Distraction, 100, 80, 1, 30, 5, 2),
                    slice("2026-11-23", "chrome", "Lecture", Cat::Focus, 40, 30, 1, 2, 10, 1),
                    slice("2026-11-23", "chrome", "Other", Cat::Distraction, 500),
                    slice("2026-11-24", "chrome", "Lecture", Cat::Distraction, 60)});
    Transaction tx(db);
    auto moved = repo.relabel("2026-11-23", "chrome", "Lecture", Cat::Focus);
    tx.commit();

    REQUIRE(moved.size() == 1);                       // only the part that was NOT already under the new label
    CHECK(moved[0].category == Cat::Distraction);
    CHECK(moved[0].seconds == 100);

    auto day = repo.forApp("2026-11-23", "chrome");
    REQUIRE(day.size() == 2);
    for (const auto& s : day) {
        if (s.title == "Lecture") {
            CHECK(s.category == Cat::Focus);
            CHECK(s.seconds == 140);                  // 100 + 40
            CHECK(s.activeSeconds == 110);
            CHECK(s.visits == 2);
            CHECK(s.scrollEvents == 32);
        } else {
            CHECK(s.title == "Other");
            CHECK(s.category == Cat::Distraction);    // untouched
        }
    }
    CHECK(repo.forDay("2026-11-24").at(0).category == Cat::Distraction);   // another day: untouched
}

TEST_CASE("titles storage: relabelling something that is already right, or never recorded, changes nothing") {
    auto db = freshDb();
    TitleRepository repo(db);
    repo.addTitles({slice("2026-11-23", "chrome", "Docs", Cat::Focus, 100)});
    Transaction tx(db);
    CHECK(repo.relabel("2026-11-23", "chrome", "Docs", Cat::Focus).empty());
    CHECK(repo.relabel("2026-11-23", "chrome", "Nope", Cat::Focus).empty());
    CHECK(repo.relabel("2026-11-23", "chrome", "Docs", Cat::Away).empty());
    tx.commit();
    CHECK(repo.forDay("2026-11-23").at(0).seconds == 100);
}

TEST_CASE("titles storage: purging removes days before the cut, and keeps that day and later") {
    auto db = freshDb();
    TitleRepository repo(db);
    repo.addTitles({slice("2026-10-01", "chrome", "old", Cat::Neutral, 60), slice("2026-11-22", "chrome", "older", Cat::Neutral, 60),
                    slice("2026-11-23", "chrome", "cut day", Cat::Neutral, 60), slice("2026-11-24", "chrome", "later", Cat::Neutral, 60)});
    repo.purgeBefore("2026-11-23");
    CHECK(repo.forDay("2026-10-01").empty());
    CHECK(repo.forDay("2026-11-22").empty());
    CHECK(repo.forDay("2026-11-23").size() == 1);
    CHECK(repo.forDay("2026-11-24").size() == 1);
}

TEST_CASE("titles storage: a day, or everything, can be deleted") {
    auto db = freshDb();
    TitleRepository repo(db);
    repo.addTitles({slice("2026-11-23", "chrome", "a", Cat::Neutral, 60), slice("2026-11-24", "chrome", "b", Cat::Neutral, 60)});
    repo.clearDay("2026-11-23");
    CHECK(repo.forDay("2026-11-23").empty());
    CHECK(repo.forDay("2026-11-24").size() == 1);
    repo.clearAll();
    CHECK(repo.forDay("2026-11-24").empty());
}

TEST_CASE("titles storage: one app's titles can be forgotten on every day, and only that app's") {
    auto db = freshDb();
    TitleRepository repo(db);
    repo.addTitles({slice("2026-11-23", "keepass", "vault", Cat::Neutral, 60), slice("2026-11-24", "keepass", "vault", Cat::Neutral, 60),
                    slice("2026-11-23", "chrome", "docs", Cat::Neutral, 60)});
    repo.clearApp("keepass");
    CHECK(repo.forApp("2026-11-23", "keepass").empty());
    CHECK(repo.forApp("2026-11-24", "keepass").empty());
    CHECK(repo.forApp("2026-11-23", "chrome").size() == 1);
}

// ---------------------------------------------------------------------------------- rules

TEST_CASE("title rules: set, replace, list and remove") {
    auto db = freshDb();
    TitleRuleRepository rules(db);
    CHECK(rules.all().empty());
    rules.set("chrome", "Lecture 3 - YouTube", Cat::Focus, 100);
    rules.set("chrome", "Cat videos - YouTube", Cat::Distraction, 101);
    rules.set("chrome", "Lecture 3 - YouTube", Cat::Neutral, 102);   // changing your mind replaces the rule
    auto all = rules.all();
    REQUIRE(all.size() == 2);
    CHECK(all[0].title == "Cat videos - YouTube");
    CHECK(all[1].title == "Lecture 3 - YouTube");
    CHECK(all[1].category == Cat::Neutral);
    rules.remove("chrome", "Cat videos - YouTube");
    CHECK(rules.all().size() == 1);
    CHECK_NOTHROW(rules.remove("chrome", "never existed"));
}

TEST_CASE("title rules: the same title in another app is a different rule, and Away is not a label") {
    auto db = freshDb();
    TitleRuleRepository rules(db);
    rules.set("chrome", "Docs", Cat::Focus, 1);
    rules.set("msedge", "Docs", Cat::Distraction, 1);
    CHECK(rules.all().size() == 2);
    CHECK_THROWS_AS(db.exec("INSERT INTO title_rules (app, title, category, created_at) VALUES ('a', 't', 'away', 1);"), StorageError);
}

// ---------------------------------------------------------------------------------- moving time between labels

TEST_CASE("move seconds: part of an app's time moves from one label to another, earliest minutes first") {
    auto db = freshDb();
    ActivityRepository repo(db);
    repo.addSeconds({bucket(600, Cat::Distraction, "chrome", 60), bucket(601, Cat::Distraction, "chrome", 60),
                     bucket(602, Cat::Distraction, "chrome", 60), bucket(603, Cat::Neutral, "chrome", 60)});
    Transaction tx(db);
    CHECK(repo.moveSeconds("2026-11-23", "chrome", Cat::Distraction, Cat::Focus, 90) == 90);
    tx.commit();

    auto day = repo.forDay("2026-11-23");
    CHECK(secondsIn(day, Cat::Focus) == 90);
    CHECK(secondsIn(day, Cat::Distraction) == 90);   // 180 - 90
    CHECK(secondsIn(day, Cat::Neutral) == 60);       // the rest of the app is untouched
    CHECK(totalSeconds(day) == 240);                 // nothing lost, nothing invented

    auto secondsAt = [&](int minute, Cat c) { int t = 0; for (const auto& b : day) if (b.minuteOfDay == minute && b.category == c) t += b.seconds; return t; };
    CHECK(secondsAt(600, Cat::Focus) == 60);         // the earliest minute moved whole...
    CHECK(secondsAt(601, Cat::Focus) == 30);         // ...then half of the next
    CHECK(secondsAt(601, Cat::Distraction) == 30);
    CHECK(secondsAt(602, Cat::Distraction) == 60);   // the latest minute stayed where it was
}

TEST_CASE("move seconds: input and counts move in proportion, and a minute's input never exceeds its time") {
    auto db = freshDb();
    ActivityRepository repo(db);
    repo.addSeconds({bucket(600, Cat::Distraction, "chrome", 60, 60, 4, 40, 10, 6)});
    Transaction tx(db);
    CHECK(repo.moveSeconds("2026-11-23", "chrome", Cat::Distraction, Cat::Focus, 15) == 15);   // a quarter of the minute
    tx.commit();

    for (const auto& b : repo.forDay("2026-11-23")) {
        CHECK(b.activeSeconds <= b.seconds);
        if (b.category == Cat::Focus) {
            CHECK(b.seconds == 15);
            CHECK(b.activeSeconds == 15);
            CHECK(b.scrollEvents == 10);             // a quarter of 40
            CHECK(b.keyEvents == 2);                 // floor of a quarter of 10
            CHECK(b.switches == 1);
        } else {
            CHECK(b.category == Cat::Distraction);
            CHECK(b.seconds == 45);
            CHECK(b.activeSeconds == 45);
            CHECK(b.scrollEvents == 30);
            CHECK(b.keyEvents == 8);                 // nothing lost to rounding: 2 + 8 = 10
            CHECK(b.clickEvents == 5);               // 1 + 5 = 6
        }
    }
}

TEST_CASE("move seconds: asking for more than there is moves what exists, and merges with time already under the new label") {
    auto db = freshDb();
    ActivityRepository repo(db);
    repo.addSeconds({bucket(600, Cat::Distraction, "chrome", 30), bucket(600, Cat::Focus, "chrome", 20, 10)});
    Transaction tx(db);
    CHECK(repo.moveSeconds("2026-11-23", "chrome", Cat::Distraction, Cat::Focus, 999) == 30);
    tx.commit();

    auto day = repo.forDay("2026-11-23");
    REQUIRE(day.size() == 1);                        // one minute, one label: merged, not duplicated
    CHECK(day[0].category == Cat::Focus);
    CHECK(day[0].seconds == 50);
}

TEST_CASE("move seconds: another app, another day, the same label, or Away do nothing") {
    auto db = freshDb();
    ActivityRepository repo(db);
    repo.addSeconds({bucket(600, Cat::Distraction, "chrome", 60), bucket(600, Cat::Distraction, "msedge", 60)});
    Transaction tx(db);
    CHECK(repo.moveSeconds("2026-11-23", "firefox", Cat::Distraction, Cat::Focus, 60) == 0);
    CHECK(repo.moveSeconds("2026-11-24", "chrome", Cat::Distraction, Cat::Focus, 60) == 0);
    CHECK(repo.moveSeconds("2026-11-23", "chrome", Cat::Distraction, Cat::Distraction, 60) == 0);
    CHECK(repo.moveSeconds("2026-11-23", "chrome", Cat::Distraction, Cat::Away, 60) == 0);
    CHECK(repo.moveSeconds("2026-11-23", "chrome", Cat::Distraction, Cat::Focus, 0) == 0);
    tx.commit();
    CHECK(secondsIn(repo.forDay("2026-11-23"), Cat::Distraction) == 120);
}

TEST_CASE("upgrading a v8 database keeps everything, and starts with no titles and no rules") {
    auto db = Database::open(":memory:");
    migrate(db, 8);
    db.exec("INSERT INTO activity_minutes (day, minute_of_day, category, app, seconds) VALUES ('2026-11-23', 600, 'focus', 'code', 45);");
    CHECK(db.userVersion() == 8);

    migrate(db);
    CHECK(db.userVersion() == 10);
    CHECK(ActivityRepository(db).forDay("2026-11-23").at(0).seconds == 45);
    CHECK(TitleRepository(db).forDay("2026-11-23").empty());
    CHECK(TitleRuleRepository(db).all().empty());
}
