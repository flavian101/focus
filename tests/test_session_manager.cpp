#include <doctest/doctest.h>

#include <vector>

#include "core/SessionManager.h"

using namespace std::chrono_literals;
using namespace focus;
using Type = SessionEvent::Type;

namespace {
const SessionManager::Clock::time_point t0{};

SessionPlan plan(std::chrono::minutes d = 10min, std::optional<int> budget = std::nullopt) {
    SessionPlan p;
    p.goal     = "write the parser";
    p.approach = "read the spec first";
    p.duration = d;
    p.aiBudget = budget;
    return p;
}

struct Harness {
    std::vector<Type> events;
    SessionManager sm{[this](const SessionEvent& e) { events.push_back(e.type); }};

    int count(Type t) const {
        int n = 0;
        for (auto e : events) n += (e == t);
        return n;
    }
};
}  // namespace

TEST_CASE("a session needs a goal and a positive duration") {
    Harness h;
    SessionPlan p = plan();
    p.goal.clear();
    CHECK_FALSE(h.sm.start(p, t0));
    CHECK_FALSE(h.sm.isActive());

    CHECK_FALSE(h.sm.start(plan(0min), t0));
    CHECK(h.sm.start(plan(), t0));
    CHECK_FALSE(h.sm.start(plan(), t0));  // already running
}

TEST_CASE("session completes when the timer expires") {
    Harness h;
    h.sm.start(plan(10min), t0);
    h.sm.tick(t0 + 9min);
    CHECK(h.sm.state() == SessionState::Focusing);
    h.sm.tick(t0 + 10min);
    CHECK(h.sm.state() == SessionState::Idle);
    CHECK(h.count(Type::Completed) == 1);
    CHECK(h.sm.current().outcome == SessionOutcome::Completed);
    CHECK(h.sm.current().activeSeconds == 600);
}

TEST_CASE("paused time does not count toward the session") {
    Harness h;
    h.sm.start(plan(10min), t0);
    h.sm.pause(t0 + 4min);
    h.sm.tick(t0 + 100min);  // would be long expired if the pause were ignored
    CHECK(h.sm.state() == SessionState::Paused);
    h.sm.resume(t0 + 100min);
    h.sm.tick(t0 + 105min);
    CHECK(h.sm.isActive());
    h.sm.tick(t0 + 106min);
    CHECK(h.count(Type::Completed) == 1);
}

TEST_CASE("time is credited to the category you were in") {
    Harness h;
    h.sm.start(plan(), t0);
    h.sm.recordActivity(ActivityCategory::Focus, t0 + 10s);        // first 10s were Neutral
    h.sm.recordActivity(ActivityCategory::AiAssistant, t0 + 70s);  // 60s of Focus
    h.sm.abandon(t0 + 100s);                                       // 30s of AI
    const auto& s = h.sm.current();
    CHECK(s.secondsIn(ActivityCategory::Neutral) == 10);
    CHECK(s.secondsIn(ActivityCategory::Focus) == 60);
    CHECK(s.secondsIn(ActivityCategory::AiAssistant) == 30);
    CHECK(s.outcome == SessionOutcome::Abandoned);
    CHECK(h.count(Type::Abandoned) == 1);
}

TEST_CASE("sub-second remainders are not lost between samples") {
    Harness h;
    h.sm.start(plan(), t0);
    h.sm.recordActivity(ActivityCategory::Focus, t0);
    for (int i = 1; i <= 10; ++i) h.sm.recordActivity(ActivityCategory::Focus, t0 + 900ms * i);
    h.sm.abandon(t0 + 9s);
    CHECK(h.sm.current().secondsIn(ActivityCategory::Focus) == 9);  // truncating each sample would give 0
}

TEST_CASE("an AI visit is a switch into an AI tool, not each sample inside it") {
    Harness h;
    h.sm.start(plan(), t0);
    h.sm.recordActivity(ActivityCategory::AiAssistant, t0 + 10s);
    h.sm.recordActivity(ActivityCategory::AiAssistant, t0 + 20s);  // same visit
    h.sm.recordActivity(ActivityCategory::Focus, t0 + 30s);
    h.sm.recordActivity(ActivityCategory::AiAssistant, t0 + 40s);  // second visit
    CHECK(h.sm.current().aiVisits == 2);
    CHECK(h.count(Type::AiVisit) == 2);
}

TEST_CASE("the AI budget warning fires once, when the limit is passed") {
    Harness h;
    h.sm.start(plan(10min, 1), t0);
    h.sm.recordActivity(ActivityCategory::AiAssistant, t0 + 10s);  // 1 of 1: allowed
    CHECK(h.count(Type::AiBudgetExceeded) == 0);
    h.sm.logManualAiUse(t0 + 20s);  // 2 of 1: over budget
    CHECK(h.count(Type::AiBudgetExceeded) == 1);
    h.sm.logManualAiUse(t0 + 30s);
    CHECK(h.count(Type::AiBudgetExceeded) == 1);  // not repeated
    CHECK(h.sm.current().aiTotal() == 3);
}

TEST_CASE("no budget means no warning") {
    Harness h;
    h.sm.start(plan(10min, std::nullopt), t0);
    for (int i = 0; i < 5; ++i) h.sm.logManualAiUse(t0 + 1s);
    CHECK(h.count(Type::AiBudgetExceeded) == 0);
}

TEST_CASE("going away moves the whole idle stretch to Away, including time already credited") {
    Harness h;
    h.sm.start(plan(), t0);
    h.sm.recordActivity(ActivityCategory::Focus, t0 + 1s);   // 1s neutral
    h.sm.recordActivity(ActivityCategory::Focus, t0 + 600s); // 599s focus so far
    h.sm.recordAway(300s, t0 + 602s);  // idle for 5 min: those 300s were never really focus
    h.sm.recordAway(302s, t0 + 604s);  // still away: only the new 2s are credited to Away
    h.sm.recordActivity(ActivityCategory::Focus, t0 + 606s);  // back at the keyboard

    const auto& s = h.sm.current();
    CHECK(s.secondsIn(ActivityCategory::Neutral) == 1);
    CHECK(s.secondsIn(ActivityCategory::Focus) == 301);
    CHECK(s.secondsIn(ActivityCategory::Away) == 304);
    // Nothing is lost or invented: the categories add up to the time that passed.
    CHECK(s.secondsIn(ActivityCategory::Neutral) + s.secondsIn(ActivityCategory::Focus) +
              s.secondsIn(ActivityCategory::Away) == 606);
}

TEST_CASE("the idle stretch cannot take more time than the category has") {
    Harness h;
    h.sm.start(plan(), t0);
    h.sm.recordActivity(ActivityCategory::Focus, t0);
    h.sm.recordAway(3600s, t0 + 60s);  // idle for an hour, but the session is only a minute old
    CHECK(h.sm.current().secondsIn(ActivityCategory::Focus) == 0);
    CHECK(h.sm.current().secondsIn(ActivityCategory::Away) == 60);
}

TEST_CASE("coming back to the same AI window is not a new AI visit") {
    Harness h;
    h.sm.start(plan(), t0);
    h.sm.recordActivity(ActivityCategory::AiAssistant, t0 + 10s);  // visit 1
    h.sm.recordAway(300s, t0 + 400s);
    h.sm.recordActivity(ActivityCategory::AiAssistant, t0 + 500s);  // same window, after a break
    CHECK(h.sm.current().aiVisits == 1);

    h.sm.recordActivity(ActivityCategory::Focus, t0 + 510s);
    h.sm.recordActivity(ActivityCategory::AiAssistant, t0 + 520s);  // genuinely left and returned
    CHECK(h.sm.current().aiVisits == 2);
}

TEST_CASE("away is ignored while paused") {
    Harness h;
    h.sm.start(plan(), t0);
    h.sm.pause(t0 + 10s);
    h.sm.recordAway(300s, t0 + 400s);
    CHECK(h.sm.current().secondsIn(ActivityCategory::Away) == 0);
}

// ---------------------------------------------------------------------------------- planned AI mode

namespace {
SessionPlan planWith(AiMode mode, std::optional<int> budget = 3) {
    SessionPlan p = plan(10min, budget);
    p.aiMode      = mode;
    return p;
}
}  // namespace

TEST_CASE("ai mode: the default is Assisted and keeps the budget the user chose") {
    Harness h;
    h.sm.start(plan(10min, 4), t0);
    CHECK(h.sm.current().aiMode == AiMode::Assisted);
    CHECK(h.sm.current().aiBudget == 4);
}

TEST_CASE("ai mode: a Solo session has a budget of zero, so the first AI visit raises the warning") {
    Harness h;
    h.sm.start(planWith(AiMode::Solo, 5), t0);     // whatever budget was passed, Solo means none
    CHECK(h.sm.current().aiBudget == 0);
    CHECK(h.count(Type::AiBudgetExceeded) == 0);
    h.sm.recordActivity(ActivityCategory::AiAssistant, t0 + 10s);
    CHECK(h.count(Type::AiBudgetExceeded) == 1);
}

TEST_CASE("ai mode: a Throughout session has no limit and never warns, however much AI is used") {
    Harness h;
    h.sm.start(planWith(AiMode::Throughout, 1), t0);
    CHECK_FALSE(h.sm.current().aiBudget.has_value());
    for (int i = 0; i < 6; ++i) h.sm.logManualAiUse(t0 + std::chrono::seconds(i));
    CHECK(h.count(Type::AiBudgetExceeded) == 0);
    CHECK(h.sm.current().aiTotal() == 6);          // it is still recorded, just not policed
}

// ---------------------------------------------------------------------------------- the visit log

TEST_CASE("ai log: a detected visit records when it began and how long it lasted") {
    Harness h;
    h.sm.start(plan(), t0);
    h.sm.recordActivity(ActivityCategory::Focus, t0 + 5s);
    h.sm.recordActivity(ActivityCategory::AiAssistant, t0 + 60s);   // switched into the AI tool at 1:00
    h.sm.recordActivity(ActivityCategory::AiAssistant, t0 + 100s);
    h.sm.recordActivity(ActivityCategory::Focus, t0 + 150s);        // and left at 2:30

    const auto& log = h.sm.current().aiLog;
    REQUIRE(log.size() == 1);
    CHECK(log[0].source == AiVisitSource::Detected);
    CHECK(log[0].offsetSeconds == 60);
    CHECK(log[0].durationSeconds == 90);
    CHECK(h.sm.current().firstAiSeconds == 60);
}

TEST_CASE("ai log: the duration keeps growing while you are still in the AI tool") {
    Harness h;
    h.sm.start(plan(), t0);
    h.sm.recordActivity(ActivityCategory::AiAssistant, t0 + 10s);
    h.sm.recordActivity(ActivityCategory::AiAssistant, t0 + 70s);
    CHECK(h.sm.current().aiLog.at(0).durationSeconds == 60);
    h.sm.recordActivity(ActivityCategory::AiAssistant, t0 + 130s);
    CHECK(h.sm.current().aiLog.at(0).durationSeconds == 120);
}

TEST_CASE("ai log: two visits are two entries, and the first AI time is that of the first") {
    Harness h;
    h.sm.start(plan(), t0);
    h.sm.recordActivity(ActivityCategory::Focus, t0 + 5s);
    h.sm.recordActivity(ActivityCategory::AiAssistant, t0 + 30s);
    h.sm.recordActivity(ActivityCategory::Focus, t0 + 60s);
    h.sm.recordActivity(ActivityCategory::AiAssistant, t0 + 200s);
    h.sm.recordActivity(ActivityCategory::Focus, t0 + 230s);

    const auto& log = h.sm.current().aiLog;
    REQUIRE(log.size() == 2);
    CHECK(log[0].offsetSeconds == 30);
    CHECK(log[0].durationSeconds == 30);
    CHECK(log[1].offsetSeconds == 200);
    CHECK(log[1].durationSeconds == 30);
    CHECK(h.sm.current().firstAiSeconds == 30);
}

TEST_CASE("ai log: a manual log has a moment but no duration") {
    Harness h;
    h.sm.start(plan(), t0);
    h.sm.logManualAiUse(t0 + 90s);
    const auto& log = h.sm.current().aiLog;
    REQUIRE(log.size() == 1);
    CHECK(log[0].source == AiVisitSource::Manual);
    CHECK(log[0].offsetSeconds == 90);
    CHECK(log[0].durationSeconds == 0);        // we cannot see how long it was
    CHECK(h.sm.current().firstAiSeconds == 90);
}

TEST_CASE("ai log: the offset does not count time the session was paused") {
    Harness h;
    h.sm.start(plan(), t0);
    h.sm.pause(t0 + 60s);
    h.sm.resume(t0 + 360s);                    // five minutes paused
    h.sm.logManualAiUse(t0 + 390s);            // 30 s of real work after resuming
    CHECK(h.sm.current().aiLog.at(0).offsetSeconds == 90);   // 60 s before the pause + 30 s after
}

TEST_CASE("ai log: a manual log in the middle of a detected visit does not steal its time") {
    Harness h;
    h.sm.start(plan(), t0);
    h.sm.recordActivity(ActivityCategory::AiAssistant, t0 + 10s);
    h.sm.logManualAiUse(t0 + 40s);
    h.sm.recordActivity(ActivityCategory::AiAssistant, t0 + 70s);
    h.sm.recordActivity(ActivityCategory::Focus, t0 + 100s);

    const auto& log = h.sm.current().aiLog;
    REQUIRE(log.size() == 2);
    CHECK(log[0].source == AiVisitSource::Detected);
    CHECK(log[0].durationSeconds == 90);       // 10 s .. 100 s, all inside the AI tool
    CHECK(log[1].source == AiVisitSource::Manual);
    CHECK(log[1].durationSeconds == 0);
}

TEST_CASE("ai log: stepping away mid-visit takes the idle stretch out of the visit, and coming back is not a new visit") {
    Harness h;
    h.sm.start(plan(20min), t0);
    h.sm.recordActivity(ActivityCategory::AiAssistant, t0 + 10s);
    h.sm.recordActivity(ActivityCategory::AiAssistant, t0 + 70s);          // 60 s in the visit so far
    h.sm.recordAway(300s, t0 + 370s);                                      // idle for 5 minutes: only 60 s were real
    h.sm.recordActivity(ActivityCategory::AiAssistant, t0 + 400s);         // back in the same AI window

    const auto& log = h.sm.current().aiLog;
    REQUIRE(log.size() == 1);                                              // still one visit
    CHECK(h.sm.current().aiVisits == 1);
    CHECK(log[0].durationSeconds == 60);                                   // 10 s..70 s was real; the idle five minutes are not in it
}

TEST_CASE("ai log: finishing the session closes the visit in progress") {
    Harness h;
    h.sm.start(plan(1min), t0);
    h.sm.recordActivity(ActivityCategory::AiAssistant, t0 + 10s);
    h.sm.tick(t0 + 60s);                                                   // time is up while still in the AI tool
    REQUIRE(h.sm.current().aiLog.size() == 1);
    CHECK(h.sm.current().aiLog[0].durationSeconds == 50);
    CHECK(h.sm.current().outcome == SessionOutcome::Completed);
}

TEST_CASE("ai log: a session with no AI has no log and no first-AI time") {
    Harness h;
    h.sm.start(plan(), t0);
    h.sm.recordActivity(ActivityCategory::Focus, t0 + 30s);
    CHECK(h.sm.current().aiLog.empty());
    CHECK_FALSE(h.sm.current().firstAiSeconds.has_value());
}

// ---------------------------------------------------------------------------------- "did that help?"

TEST_CASE("ai rating: there is nothing to ask until a visit is over") {
    Harness h;
    h.sm.start(plan(), t0);
    CHECK_FALSE(h.sm.aiRatingPending());                                   // no visit yet
    h.sm.recordActivity(ActivityCategory::AiAssistant, t0 + 10s);
    CHECK_FALSE(h.sm.aiRatingPending());                                   // still inside the AI tool
    CHECK_FALSE(h.sm.rateLastAiVisit(AiRating::Helped));
    h.sm.recordActivity(ActivityCategory::Focus, t0 + 40s);
    CHECK(h.sm.aiRatingPending());                                         // now you can say how it went
}

TEST_CASE("ai rating: a manual log can be rated straight away") {
    Harness h;
    h.sm.start(plan(), t0);
    h.sm.logManualAiUse(t0 + 20s);
    CHECK(h.sm.aiRatingPending());
    CHECK(h.sm.rateLastAiVisit(AiRating::Partly));
    CHECK(h.sm.current().aiLog.at(0).rating == AiRating::Partly);
    CHECK_FALSE(h.sm.aiRatingPending());
}

TEST_CASE("ai rating: it rates the latest visit once, and never to 'unrated'") {
    Harness h;
    h.sm.start(plan(), t0);
    h.sm.recordActivity(ActivityCategory::AiAssistant, t0 + 10s);
    h.sm.recordActivity(ActivityCategory::Focus, t0 + 30s);
    CHECK_FALSE(h.sm.rateLastAiVisit(AiRating::Unrated));                  // not a rating
    CHECK(h.sm.rateLastAiVisit(AiRating::No));
    CHECK_FALSE(h.sm.rateLastAiVisit(AiRating::Helped));                   // already answered: no second go
    CHECK(h.sm.current().aiLog.at(0).rating == AiRating::No);
}

TEST_CASE("ai rating: an unanswered question leaves the visit unrated, and a new visit asks again") {
    Harness h;
    h.sm.start(plan(), t0);
    h.sm.recordActivity(ActivityCategory::AiAssistant, t0 + 10s);
    h.sm.recordActivity(ActivityCategory::Focus, t0 + 30s);                // never answered
    h.sm.recordActivity(ActivityCategory::AiAssistant, t0 + 100s);
    CHECK_FALSE(h.sm.aiRatingPending());                                   // inside the second visit now
    h.sm.recordActivity(ActivityCategory::Focus, t0 + 130s);
    CHECK(h.sm.rateLastAiVisit(AiRating::Helped));                         // rates the second one
    CHECK(h.sm.current().aiLog.at(0).rating == AiRating::Unrated);         // the first stays unknown, not bad
    CHECK(h.sm.current().aiLog.at(1).rating == AiRating::Helped);
}

TEST_CASE("ai rating: nothing can be rated when no session is running") {
    Harness h;
    CHECK_FALSE(h.sm.aiRatingPending());
    CHECK_FALSE(h.sm.rateLastAiVisit(AiRating::Helped));
}

TEST_CASE("ai names round-trip, and an unknown name is rejected") {
    for (auto m : {AiMode::Solo, AiMode::Assisted, AiMode::Throughout}) CHECK(parseAiMode(aiModeName(m)) == m);
    for (auto r : {AiRating::Unrated, AiRating::Helped, AiRating::Partly, AiRating::No}) CHECK(parseAiRating(aiRatingName(r)) == r);
    for (auto s : {AiVisitSource::Detected, AiVisitSource::Manual}) CHECK(parseAiSource(aiSourceName(s)) == s);
    CHECK_FALSE(parseAiMode("always").has_value());
    CHECK_FALSE(parseAiRating("great").has_value());
    CHECK_FALSE(parseAiSource("telepathy").has_value());
}
