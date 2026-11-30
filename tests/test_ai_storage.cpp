#include <doctest/doctest.h>

#include "storage/AiVisitRepository.h"
#include "storage/Database.h"
#include "storage/Migrations.h"
#include "storage/SessionRepository.h"
#include "storage/TaskRepository.h"

using namespace focus;

namespace {
Database freshDb() {
    auto db = Database::open(":memory:");
    migrate(db);
    return db;
}

SessionSummary session(AiMode mode, std::int64_t startedAt = 1000) {
    SessionSummary s;
    s.goal           = "write the parser";
    s.approach       = "read the spec";
    s.plannedSeconds = 1500;
    s.activeSeconds  = 1500;
    s.startedAt      = startedAt;
    s.endedAt        = startedAt + 1500;
    s.outcome        = SessionOutcome::Completed;
    s.aiMode         = mode;
    return s;
}

AiVisit visit(int offset, int duration, AiVisitSource source = AiVisitSource::Detected, AiRating rating = AiRating::Unrated) {
    AiVisit v;
    v.offsetSeconds   = offset;
    v.durationSeconds = duration;
    v.source          = source;
    v.rating          = rating;
    return v;
}
}  // namespace

TEST_CASE("ai storage: a session keeps its planned mode and when it first reached for AI") {
    auto db = freshDb();
    SessionRepository repo(db);
    auto solo = session(AiMode::Solo);
    auto asst = session(AiMode::Assisted, 2000);
    asst.firstAiSeconds = 420;
    repo.insert(solo);
    repo.insert(asst);

    auto all = repo.startedSince(0);
    REQUIRE(all.size() == 2);
    CHECK(all[0].aiMode == AiMode::Solo);
    CHECK_FALSE(all[0].firstAiSeconds.has_value());   // never reached for it: null, not zero
    CHECK(all[1].aiMode == AiMode::Assisted);
    CHECK(all[1].firstAiSeconds == 420);
}

TEST_CASE("ai storage: a first-AI time of zero is kept as zero, not mistaken for 'never'") {
    auto db = freshDb();
    SessionRepository repo(db);
    auto s = session(AiMode::Assisted);
    s.firstAiSeconds = 0;   // asked AI straight away
    repo.insert(s);
    CHECK(repo.recent(1).at(0).firstAiSeconds == 0);
}

TEST_CASE("ai storage: visits round-trip in the order they happened, with their ratings") {
    auto db = freshDb();
    const auto id = SessionRepository(db).insert(session(AiMode::Assisted));
    AiVisitRepository repo(db);
    repo.insertAll(id, {visit(600, 90, AiVisitSource::Detected, AiRating::Helped),
                        visit(120, 0, AiVisitSource::Manual),
                        visit(900, 30, AiVisitSource::Detected, AiRating::No)});

    auto got = repo.forSession(id);
    REQUIRE(got.size() == 3);
    CHECK(got[0].offsetSeconds == 120);               // ordered by when, not by insertion
    CHECK(got[0].source == AiVisitSource::Manual);
    CHECK(got[0].rating == AiRating::Unrated);        // stored as NULL, read back as unrated
    CHECK(got[1].offsetSeconds == 600);
    CHECK(got[1].durationSeconds == 90);
    CHECK(got[1].rating == AiRating::Helped);
    CHECK(got[2].rating == AiRating::No);
    CHECK(got[0].sessionId == id);
    CHECK(got[0].id > 0);
}

TEST_CASE("ai storage: no visits is fine, and a negative value cannot be saved") {
    auto db = freshDb();
    const auto id = SessionRepository(db).insert(session(AiMode::Solo));
    AiVisitRepository repo(db);
    CHECK_NOTHROW(repo.insertAll(id, {}));
    CHECK(repo.forSession(id).empty());

    repo.insertAll(id, {visit(-5, -9)});
    auto got = repo.forSession(id);
    REQUIRE(got.size() == 1);
    CHECK(got[0].offsetSeconds == 0);                 // clamped, never rejected: one bad number must not lose the session
    CHECK(got[0].durationSeconds == 0);
}

TEST_CASE("ai storage: visits of a session that does not exist are refused") {
    auto db = freshDb();
    AiVisitRepository repo(db);
    CHECK_THROWS_AS(repo.insertAll(999, {visit(10, 10)}), StorageError);
}

TEST_CASE("ai storage: deleting a session deletes its visits") {
    auto db = freshDb();
    const auto id = SessionRepository(db).insert(session(AiMode::Assisted));
    AiVisitRepository repo(db);
    repo.insertAll(id, {visit(10, 10)});
    db.exec("DELETE FROM sessions WHERE id = " + std::to_string(id) + ";");
    CHECK(repo.forSession(id).empty());
}

TEST_CASE("ai storage: the database itself refuses an unknown source, rating or mode") {
    auto db = freshDb();
    const auto id = SessionRepository(db).insert(session(AiMode::Assisted));
    const auto sid = std::to_string(id);
    CHECK_THROWS_AS(db.exec("INSERT INTO ai_visits (session_id, offset_s, source) VALUES (" + sid + ", 1, 'telepathy');"), StorageError);
    CHECK_THROWS_AS(db.exec("INSERT INTO ai_visits (session_id, offset_s, source, rating) VALUES (" + sid + ", 1, 'manual', 'great');"), StorageError);
    CHECK_THROWS_AS(db.exec("UPDATE sessions SET ai_mode = 'always' WHERE id = " + sid + ";"), StorageError);
}

TEST_CASE("ai storage: visits are grouped by session, and older sessions are left out") {
    auto db = freshDb();
    SessionRepository sessions(db);
    AiVisitRepository repo(db);
    const auto old    = sessions.insert(session(AiMode::Assisted, 100));
    const auto first  = sessions.insert(session(AiMode::Assisted, 5000));
    const auto second = sessions.insert(session(AiMode::Throughout, 9000));
    sessions.insert(session(AiMode::Solo, 9500));   // no AI at all
    repo.insertAll(old, {visit(10, 10)});
    repo.insertAll(first, {visit(30, 20), visit(200, 40)});
    repo.insertAll(second, {visit(5, 500)});

    auto grouped = repo.forSessionsStartedSince(1000);
    CHECK(grouped.size() == 2);                      // the old session and the AI-free one are absent
    CHECK(grouped.count(old) == 0);
    REQUIRE(grouped.count(first) == 1);
    CHECK(grouped[first].size() == 2);
    CHECK(grouped[first][0].offsetSeconds == 30);
    CHECK(grouped[second].size() == 1);
}

TEST_CASE("ai storage: the latest visit can be rated once, and never to 'unrated'") {
    auto db = freshDb();
    const auto id = SessionRepository(db).insert(session(AiMode::Assisted));
    AiVisitRepository repo(db);
    CHECK_FALSE(repo.rateLast(id, AiRating::Helped));            // nothing to rate yet

    repo.insertAll(id, {visit(10, 10), visit(100, 20)});
    CHECK_FALSE(repo.rateLast(id, AiRating::Unrated));
    CHECK(repo.rateLast(id, AiRating::Partly));
    CHECK_FALSE(repo.rateLast(id, AiRating::No));                // already answered
    auto got = repo.forSession(id);
    CHECK(got[0].rating == AiRating::Unrated);                   // the earlier visit is untouched
    CHECK(got[1].rating == AiRating::Partly);
}

TEST_CASE("ai storage: a task keeps its planned mode and it can be changed") {
    auto db = freshDb();
    TaskRepository repo(db);
    Task plain;
    plain.title = "default"; plain.day = "2026-11-23"; plain.createdAt = 1;
    Task solo = plain;
    solo.title = "no AI for this one"; solo.aiMode = AiMode::Solo;
    const auto plainId = repo.insert(plain);
    const auto soloId  = repo.insert(solo);

    CHECK(repo.find(plainId)->aiMode == AiMode::Assisted);       // the original behaviour is the default
    CHECK(repo.find(soloId)->aiMode == AiMode::Solo);
    repo.setAiMode(plainId, AiMode::Throughout);
    CHECK(repo.find(plainId)->aiMode == AiMode::Throughout);
    CHECK(repo.forDay("2026-11-23").size() == 2);
}

TEST_CASE("upgrading a v7 database keeps sessions and tasks, as assisted with no per-visit history") {
    auto db = Database::open(":memory:");
    migrate(db, 7);
    db.exec("INSERT INTO sessions (goal, approach, planned_s, active_s, started_at, ended_at, outcome, ai_visits, ai_manual)"
            " VALUES ('old session', 'x', 1500, 1500, 1000, 2500, 'completed', 3, 1);");
    db.exec("INSERT INTO tasks (title, priority, estimate_min, status, day, created_at) VALUES ('old task', 2, 25, 'todo', '2026-11-23', 1);");
    CHECK(db.userVersion() == 7);

    migrate(db);
    CHECK(db.userVersion() == 10);
    auto sessions = SessionRepository(db).recent(5);
    REQUIRE(sessions.size() == 1);
    CHECK(sessions[0].aiMode == AiMode::Assisted);               // what everything before this behaved as
    CHECK_FALSE(sessions[0].firstAiSeconds.has_value());
    CHECK(sessions[0].aiTotal() == 4);                           // the counts survived...
    CHECK(AiVisitRepository(db).forSession(sessions[0].id).empty());   // ...but nobody invents the visits behind them
    CHECK(TaskRepository(db).forDay("2026-11-23").at(0).aiMode == AiMode::Assisted);
}
