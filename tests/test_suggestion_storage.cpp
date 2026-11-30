#include <doctest/doctest.h>

#include "storage/Database.h"
#include "storage/Migrations.h"
#include "storage/TitleRepository.h"
#include "storage/TitleSuggestionRepository.h"

using namespace focus;
using Cat = ActivityCategory;
using St  = SuggestionStatus;

namespace {
Database freshDb() {
    auto db = Database::open(":memory:");
    migrate(db);
    return db;
}

TitleSuggestion suggestion(const char* title, St status, Cat c = Cat::Focus, double confidence = 0.9, const char* day = "2026-11-23",
                           const char* app = "chrome", const char* model = "m1") {
    TitleSuggestion s;
    s.app = app; s.title = title; s.day = day; s.model = model;
    s.status = status; s.category = c; s.confidence = confidence; s.createdAt = 1000;
    return s;
}
}  // namespace

TEST_CASE("suggestions: a suggestion round-trips, with the model that made it") {
    auto db = freshDb();
    TitleSuggestionRepository repo(db);
    CHECK_FALSE(repo.find("chrome", "Lecture 3").has_value());
    repo.put(suggestion("Lecture 3", St::Pending, Cat::Focus, 0.6, "2026-11-23", "chrome", "qwen3-1.7b"));

    auto got = repo.find("chrome", "Lecture 3");
    REQUIRE(got.has_value());
    CHECK(got->status == St::Pending);
    CHECK(got->category == Cat::Focus);
    CHECK(got->confidence == doctest::Approx(0.6));
    CHECK(got->model == "qwen3-1.7b");
    CHECK(got->day == "2026-11-23");
    CHECK(got->createdAt == 1000);
}

TEST_CASE("suggestions: putting the same page again replaces it") {
    auto db = freshDb();
    TitleSuggestionRepository repo(db);
    repo.put(suggestion("Page", St::Unsure));
    repo.put(suggestion("Page", St::Pending, Cat::Distraction, 0.9, "2026-11-24", "chrome", "m2"));
    auto got = repo.find("chrome", "Page");
    REQUIRE(got.has_value());
    CHECK(got->status == St::Pending);
    CHECK(got->category == Cat::Distraction);
    CHECK(got->model == "m2");
    CHECK(got->day == "2026-11-24");
}

TEST_CASE("suggestions: only the statuses that carry a label store one") {
    auto db = freshDb();
    TitleSuggestionRepository repo(db);
    repo.put(suggestion("agreed", St::Agreed, Cat::Distraction));      // a label was passed in, but "agreed" has none to keep
    repo.put(suggestion("unsure", St::Unsure, Cat::AiAssistant));
    repo.put(suggestion("pending", St::Pending, Cat::Distraction));
    repo.put(suggestion("accepted", St::Accepted, Cat::AiAssistant));
    repo.put(suggestion("dismissed", St::Dismissed, Cat::Neutral));
    CHECK(repo.find("chrome", "pending")->category == Cat::Distraction);
    CHECK(repo.find("chrome", "accepted")->category == Cat::AiAssistant);
    CHECK(repo.find("chrome", "dismissed")->category == Cat::Neutral);
    // the database itself insists on that pairing
    CHECK_THROWS_AS(db.exec("INSERT INTO title_suggestions (app, title, day, model, status, category, created_at) VALUES ('a', 't', 'd', 'm', 'pending', NULL, 1);"), StorageError);
    CHECK_THROWS_AS(db.exec("INSERT INTO title_suggestions (app, title, day, model, status, category, created_at) VALUES ('a', 't', 'd', 'm', 'agreed', 'focus', 1);"), StorageError);
}

TEST_CASE("suggestions: confidence is kept in range, and the database refuses what makes no sense") {
    auto db = freshDb();
    TitleSuggestionRepository repo(db);
    repo.put(suggestion("high", St::Pending, Cat::Focus, 7.0));
    repo.put(suggestion("low", St::Pending, Cat::Focus, -3.0));
    CHECK(repo.find("chrome", "high")->confidence == doctest::Approx(1.0));
    CHECK(repo.find("chrome", "low")->confidence == doctest::Approx(0.0));
    CHECK_THROWS_AS(db.exec("INSERT INTO title_suggestions (app, title, day, model, status, category, confidence, created_at) VALUES ('a', 't', 'd', 'm', 'pending', 'focus', 2.5, 1);"), StorageError);
    CHECK_THROWS_AS(db.exec("INSERT INTO title_suggestions (app, title, day, model, status, created_at) VALUES ('a', '', 'd', 'm', 'unsure', 1);"), StorageError);
    CHECK_THROWS_AS(db.exec("INSERT INTO title_suggestions (app, title, day, model, status, created_at) VALUES ('a', 't', 'd', 'm', 'maybe', 1);"), StorageError);
}

TEST_CASE("suggestions: the ones waiting for an answer on a day, most sure first") {
    auto db = freshDb();
    TitleSuggestionRepository repo(db);
    repo.put(suggestion("medium", St::Pending, Cat::Focus, 0.6));
    repo.put(suggestion("high", St::Pending, Cat::Focus, 0.9));
    repo.put(suggestion("yesterday", St::Pending, Cat::Focus, 0.9, "2026-11-22"));
    repo.put(suggestion("answered", St::Dismissed, Cat::Focus, 0.9));
    repo.put(suggestion("fine", St::Agreed));
    auto got = repo.pendingForDay("2026-11-23");
    REQUIRE(got.size() == 2);                           // only pending ones, only that day
    CHECK(got[0].title == "high");
    CHECK(got[1].title == "medium");
}

TEST_CASE("suggestions: the user's answer is recorded and keeps the suggested label") {
    auto db = freshDb();
    TitleSuggestionRepository repo(db);
    repo.put(suggestion("Page", St::Pending, Cat::Distraction, 0.6));
    CHECK(repo.setStatus("chrome", "Page", St::Dismissed));
    auto got = repo.find("chrome", "Page");
    REQUIRE(got.has_value());
    CHECK(got->status == St::Dismissed);
    CHECK(got->category == Cat::Distraction);           // what was suggested stays on record
    CHECK(got->confidence == doctest::Approx(0.6));
    CHECK(repo.pendingForDay("2026-11-23").empty());
    CHECK_FALSE(repo.setStatus("chrome", "No such page", St::Dismissed));
}

TEST_CASE("suggestions: they go with their day, their app, the retention period, or everything") {
    auto db = freshDb();
    TitleSuggestionRepository repo(db);
    auto fill = [&] {
        repo.put(suggestion("old", St::Agreed, Cat::Focus, 0.9, "2026-10-01"));
        repo.put(suggestion("a", St::Pending, Cat::Focus, 0.9, "2026-11-23", "chrome"));
        repo.put(suggestion("b", St::Pending, Cat::Focus, 0.9, "2026-11-24", "chrome"));
        repo.put(suggestion("c", St::Pending, Cat::Focus, 0.9, "2026-11-23", "keepass"));
    };
    fill();
    repo.purgeBefore("2026-11-23");
    CHECK_FALSE(repo.find("chrome", "old").has_value());
    CHECK(repo.find("chrome", "a").has_value());        // the cut day itself is kept

    repo.clearDay("2026-11-23");
    CHECK_FALSE(repo.find("chrome", "a").has_value());
    CHECK_FALSE(repo.find("keepass", "c").has_value());
    CHECK(repo.find("chrome", "b").has_value());

    fill();
    repo.clearApp("keepass");
    CHECK_FALSE(repo.find("keepass", "c").has_value());
    CHECK(repo.find("chrome", "a").has_value());

    repo.clearAll();
    CHECK_FALSE(repo.find("chrome", "a").has_value());
    CHECK_FALSE(repo.find("chrome", "b").has_value());
}

TEST_CASE("suggestions: two pages with the same title in different apps are different pages") {
    auto db = freshDb();
    TitleSuggestionRepository repo(db);
    repo.put(suggestion("Docs", St::Pending, Cat::Focus, 0.9, "2026-11-23", "chrome"));
    repo.put(suggestion("Docs", St::Dismissed, Cat::Distraction, 0.9, "2026-11-23", "msedge"));
    CHECK(repo.find("chrome", "Docs")->status == St::Pending);
    CHECK(repo.find("msedge", "Docs")->status == St::Dismissed);
}

TEST_CASE("suggestions: real numbers come back as they went in") {
    auto db = freshDb();
    TitleSuggestionRepository repo(db);
    repo.put(suggestion("Page", St::Pending, Cat::Focus, 0.123456));
    CHECK(repo.find("chrome", "Page")->confidence == doctest::Approx(0.123456));
}

TEST_CASE("names of suggestion statuses round-trip, and an unknown one is refused") {
    for (auto s : {St::Pending, St::Agreed, St::Unsure, St::Dismissed, St::Accepted}) CHECK(parseSuggestionStatus(suggestionStatusName(s)) == s);
    CHECK_FALSE(parseSuggestionStatus("maybe").has_value());
    CHECK(hasSuggestedLabel(St::Pending));
    CHECK(hasSuggestedLabel(St::Dismissed));
    CHECK(hasSuggestedLabel(St::Accepted));
    CHECK_FALSE(hasSuggestedLabel(St::Agreed));
    CHECK_FALSE(hasSuggestedLabel(St::Unsure));
}

TEST_CASE("upgrading a v9 database keeps everything, and starts with no suggestions") {
    auto db = Database::open(":memory:");
    migrate(db, 9);
    db.exec("INSERT INTO activity_titles (day, app, title, category, seconds) VALUES ('2026-11-23', 'chrome', 'Docs', 'focus', 90);");
    CHECK(db.userVersion() == 9);

    migrate(db);
    CHECK(db.userVersion() == 10);
    CHECK(TitleRepository(db).forDay("2026-11-23").at(0).seconds == 90);
    CHECK_FALSE(TitleSuggestionRepository(db).find("chrome", "Docs").has_value());
}
