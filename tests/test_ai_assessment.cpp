#include <doctest/doctest.h>

#include "core/AiAssessment.h"

using namespace focus;
using Cat = ActivityCategory;

namespace {
SessionSummary session(AiMode mode, std::int64_t planned = 1500, std::optional<int> firstAi = std::nullopt) {
    SessionSummary s;
    s.id             = 1;
    s.aiMode         = mode;
    s.plannedSeconds = planned;
    s.activeSeconds  = planned;
    s.firstAiSeconds = firstAi;
    return s;
}

AiVisit visit(int offset, int duration, AiRating rating = AiRating::Unrated, AiVisitSource source = AiVisitSource::Detected) {
    AiVisit v;
    v.offsetSeconds   = offset;
    v.durationSeconds = duration;
    v.rating          = rating;
    v.source          = source;
    return v;
}
}  // namespace

TEST_CASE("assess: no AI at all") {
    auto a = assessAiUse(session(AiMode::Assisted), {});
    CHECK(a.pattern == AiPattern::None);
    CHECK(a.visits == 0);
    CHECK(a.soloFirstSeconds == 1500);   // you worked the whole session on your own
    CHECK(a.soloFirstMet);
}

TEST_CASE("assess: AI use with no visit log is 'unknown', not guessed at") {
    auto s = session(AiMode::Assisted);
    s.aiVisits = 3;                       // an old session: we have the count but never recorded the visits
    auto a = assessAiUse(s, {});
    CHECK(a.pattern == AiPattern::Unknown);
}

TEST_CASE("assess: using AI in a session planned without it") {
    auto a = assessAiUse(session(AiMode::Solo), {visit(900, 60, AiRating::Helped)});
    CHECK(a.pattern == AiPattern::SoloBroken);                           // even though it helped: the plan was no AI
    CHECK(assessAiUse(session(AiMode::Solo), {}).pattern == AiPattern::None);
}

TEST_CASE("assess: waiting long enough before the first visit is on plan") {
    auto a = assessAiUse(session(AiMode::Assisted), {visit(600, 60)});   // 25 min plan: window is min(300 s, 375 s) = 300 s
    CHECK(a.soloWindowSeconds == 300);
    CHECK(a.soloFirstSeconds == 600);
    CHECK(a.soloFirstMet);
    CHECK(a.pattern == AiPattern::OnPlan);
}

TEST_CASE("assess: reaching for AI before the solo-first window is up") {
    auto a = assessAiUse(session(AiMode::Assisted), {visit(120, 60)});
    CHECK_FALSE(a.soloFirstMet);
    CHECK(a.soloFirstSeconds == 120);
    CHECK(a.pattern == AiPattern::AiEarly);
}

TEST_CASE("assess: the solo-first window shrinks for a short session") {
    SessionSummary ten = session(AiMode::Assisted, 600);                // a quarter of ten minutes is 150 s, less than 300 s
    CHECK(assessAiUse(ten, {visit(160, 30)}).soloWindowSeconds == 150);
    CHECK(assessAiUse(ten, {visit(160, 30)}).pattern == AiPattern::OnPlan);
    CHECK(assessAiUse(ten, {visit(100, 30)}).pattern == AiPattern::AiEarly);
}

TEST_CASE("assess: the session's own first-AI time wins over the log") {
    auto a = assessAiUse(session(AiMode::Assisted, 1500, 700), {visit(50, 10)});
    CHECK(a.soloFirstSeconds == 700);
    CHECK(a.soloFirstMet);
}

TEST_CASE("assess: the visits do not have to arrive in order") {
    auto a = assessAiUse(session(AiMode::Assisted), {visit(900, 30), visit(120, 30)});
    CHECK(a.soloFirstSeconds == 120);
    CHECK(a.pattern == AiPattern::AiEarly);
}

TEST_CASE("assess: three visits back to back is rapid fire") {
    // gaps: 460 - (400 + 30) = 30 s, 520 - (460 + 20) = 40 s: each starts soon after the last ended
    auto a = assessAiUse(session(AiMode::Assisted), {visit(400, 30), visit(460, 20), visit(520, 10)});
    CHECK(a.longestBackToBack == 3);
    CHECK(a.pattern == AiPattern::RapidFire);
}

TEST_CASE("assess: visits spread through the session are not rapid fire") {
    auto a = assessAiUse(session(AiMode::Assisted), {visit(400, 30), visit(800, 30), visit(1200, 30)});
    CHECK(a.longestBackToBack == 1);
    CHECK(a.pattern == AiPattern::OnPlan);
}

TEST_CASE("assess: two back to back is not yet a chain") {
    auto a = assessAiUse(session(AiMode::Assisted), {visit(400, 30), visit(460, 20)});
    CHECK(a.longestBackToBack == 2);
    CHECK(a.pattern == AiPattern::OnPlan);
}

TEST_CASE("assess: manual logs, which have no duration, can still chain") {
    auto manual = AiVisitSource::Manual;
    auto a = assessAiUse(session(AiMode::Assisted), {visit(400, 0, AiRating::Unrated, manual), visit(450, 0, AiRating::Unrated, manual),
                                                      visit(500, 0, AiRating::Unrated, manual)});
    CHECK(a.pattern == AiPattern::RapidFire);
}

TEST_CASE("assess: asking constantly is the plan in a Throughout session, so it is not flagged") {
    auto a = assessAiUse(session(AiMode::Throughout), {visit(10, 30), visit(60, 30), visit(120, 30), visit(180, 30)});
    CHECK(a.longestBackToBack == 4);
    CHECK(a.pattern == AiPattern::OnPlan);              // neither rapid fire nor too early: AI is how this session works
}

TEST_CASE("assess: most visits rated 'no' is unhelpful") {
    auto a = assessAiUse(session(AiMode::Assisted),
                         {visit(600, 30, AiRating::No), visit(1000, 30, AiRating::No), visit(1300, 30, AiRating::Helped)});
    CHECK(a.rated == 3);
    CHECK(a.notHelped == 2);
    CHECK(a.pattern == AiPattern::Unhelpful);
}

TEST_CASE("assess: a few ratings say nothing, and unrated visits are never counted against you") {
    CHECK(assessAiUse(session(AiMode::Assisted), {visit(600, 30, AiRating::No), visit(1000, 30, AiRating::No)}).pattern ==
          AiPattern::OnPlan);                             // only two ratings: too few to judge
    auto a = assessAiUse(session(AiMode::Assisted), {visit(600, 30, AiRating::No), visit(900, 30, AiRating::No), visit(1100, 30),
                                                      visit(1300, 30)});
    CHECK(a.rated == 2);                                  // the two unrated visits are in no count at all
    CHECK(a.pattern == AiPattern::OnPlan);
}

TEST_CASE("assess: 'partly' is not 'no'") {
    auto a = assessAiUse(session(AiMode::Assisted),
                         {visit(600, 30, AiRating::No), visit(1000, 30, AiRating::Partly), visit(1300, 30, AiRating::Partly)});
    CHECK(a.partly == 2);
    CHECK(a.pattern == AiPattern::OnPlan);
}

TEST_CASE("assess: even a planned Throughout session can be unhelpful") {
    auto a = assessAiUse(session(AiMode::Throughout),
                         {visit(60, 30, AiRating::No), visit(300, 30, AiRating::No), visit(700, 30, AiRating::No)});
    CHECK(a.pattern == AiPattern::Unhelpful);             // the plan was AI, but you say it is not working
}

TEST_CASE("assess: when several things are true the most telling is reported") {
    // early AND rapid fire AND unhelpful: rapid fire first, then unhelpful, then early
    std::vector<AiVisit> v = {visit(30, 20, AiRating::No), visit(80, 20, AiRating::No), visit(130, 20, AiRating::No)};
    CHECK(assessAiUse(session(AiMode::Assisted), v).pattern == AiPattern::RapidFire);
    v = {visit(30, 20, AiRating::No), visit(400, 20, AiRating::No), visit(800, 20, AiRating::No)};
    CHECK(assessAiUse(session(AiMode::Assisted), v).pattern == AiPattern::Unhelpful);   // early too, but unhelpful outranks it
}

TEST_CASE("assess: AI share is of the time you were present, not the whole session") {
    auto s = session(AiMode::Assisted);
    s.secondsByCategory[static_cast<std::size_t>(Cat::Focus)]       = 900;
    s.secondsByCategory[static_cast<std::size_t>(Cat::AiAssistant)] = 300;
    s.secondsByCategory[static_cast<std::size_t>(Cat::Away)]        = 300;   // not counted: you were not there
    CHECK(assessAiUse(s, {}).aiShare == doctest::Approx(0.25));
    CHECK(assessAiUse(session(AiMode::Assisted), {}).aiShare == 0.0);        // no time recorded: zero, not a division by zero
}

// ---------------------------------------------------------------------------------- the overview

namespace {
SessionSummary withId(SessionSummary s, std::int64_t id) {
    s.id = id;
    return s;
}
}  // namespace

TEST_CASE("report: nothing in, zeros and 'no data' out") {
    auto r = summarizeAi({}, {});
    CHECK(r.sessions == 0);
    CHECK_FALSE(r.avgSoloFirstMinutes.has_value());
    CHECK_FALSE(r.helpedShare.has_value());
}

TEST_CASE("report: sessions are counted by what was planned, and by what happened") {
    std::vector<SessionSummary> sessions = {withId(session(AiMode::Solo), 1), withId(session(AiMode::Solo), 2),
                                            withId(session(AiMode::Assisted), 3), withId(session(AiMode::Throughout), 4)};
    std::map<std::int64_t, std::vector<AiVisit>> visits;
    visits[2] = {visit(300, 30)};                          // a solo session that used AI
    visits[3] = {visit(900, 60)};
    visits[4] = {visit(10, 600)};

    auto r = summarizeAi(sessions, visits);
    CHECK(r.sessions == 4);
    CHECK(r.solo == 2);
    CHECK(r.assisted == 1);
    CHECK(r.throughout == 1);
    CHECK(r.sessionsWithAi == 3);
    CHECK(r.count(AiPattern::None) == 1);
    CHECK(r.count(AiPattern::SoloBroken) == 1);
    CHECK(r.count(AiPattern::OnPlan) == 2);
}

TEST_CASE("report: how long you wait before AI, averaged over Assisted sessions that used it") {
    std::vector<SessionSummary> sessions = {withId(session(AiMode::Assisted), 1), withId(session(AiMode::Assisted), 2),
                                            withId(session(AiMode::Assisted), 3), withId(session(AiMode::Throughout), 4)};
    std::map<std::int64_t, std::vector<AiVisit>> visits;
    visits[1] = {visit(600, 30)};                          // waited 10 min: fine
    visits[2] = {visit(120, 30)};                          // waited 2 min: early
    // session 3 used no AI: it must not drag the average down
    visits[4] = {visit(5, 900)};                           // Throughout: not part of the Assisted average

    auto r = summarizeAi(sessions, visits);
    CHECK(r.assistedWithAi == 2);
    CHECK(r.soloFirstMet == 1);
    REQUIRE(r.avgSoloFirstMinutes.has_value());
    CHECK(*r.avgSoloFirstMinutes == doctest::Approx(6.0));  // (600 + 120) / 2 s = 6 min
}

TEST_CASE("report: history from before visits were logged is counted but never enters a rate") {
    auto legacy = withId(session(AiMode::Assisted), 1);
    legacy.aiVisits = 5;
    auto current = withId(session(AiMode::Assisted), 2);
    std::map<std::int64_t, std::vector<AiVisit>> visits;
    visits[2] = {visit(600, 30, AiRating::Helped)};

    auto r = summarizeAi({legacy, current}, visits);
    CHECK(r.unknownHistory == 1);
    CHECK(r.count(AiPattern::Unknown) == 1);
    CHECK(r.sessionsWithAi == 1);
    CHECK(r.assistedWithAi == 1);                          // the legacy session is not in the Assisted rate
    CHECK(r.visits == 1);
}

TEST_CASE("report: the helped share only appears once enough visits are rated") {
    std::vector<SessionSummary> sessions = {withId(session(AiMode::Assisted), 1)};
    std::map<std::int64_t, std::vector<AiVisit>> visits;
    visits[1] = {visit(600, 30, AiRating::Helped), visit(900, 30, AiRating::No), visit(1200, 30)};   // 2 rated, 1 unrated
    auto r = summarizeAi(sessions, visits);
    CHECK(r.visits == 3);
    CHECK(r.rated == 2);
    CHECK_FALSE(r.helpedShare.has_value());                // two ratings are too few to call it

    visits[1] = {visit(600, 30, AiRating::Helped), visit(900, 30, AiRating::Helped), visit(1200, 30, AiRating::No),
                 visit(1300, 30, AiRating::Partly)};
    r = summarizeAi(sessions, visits);
    CHECK(r.rated == 4);
    REQUIRE(r.helpedShare.has_value());
    CHECK(*r.helpedShare == doctest::Approx(0.5));         // 2 of 4 rated
}

TEST_CASE("assess: the thresholds are inclusive where they say 'within' and strict where they say 'most'") {
    // a gap of exactly 120 s still counts as back to back; 121 s does not
    CHECK(assessAiUse(session(AiMode::Assisted), {visit(400, 30), visit(550, 30), visit(700, 30)}).pattern == AiPattern::RapidFire);
    CHECK(assessAiUse(session(AiMode::Assisted), {visit(400, 30), visit(551, 30), visit(702, 30)}).pattern == AiPattern::OnPlan);

    // exactly half "no" is not "most": it takes more than half
    CHECK(assessAiUse(session(AiMode::Assisted), {visit(600, 30, AiRating::No), visit(900, 30, AiRating::No),
                                                   visit(1100, 30, AiRating::Helped), visit(1300, 30, AiRating::Helped)}).pattern ==
          AiPattern::OnPlan);

    // arriving exactly when the window ends is enough; one second early is not
    CHECK(assessAiUse(session(AiMode::Assisted), {visit(300, 30)}).pattern == AiPattern::OnPlan);
    CHECK(assessAiUse(session(AiMode::Assisted), {visit(299, 30)}).pattern == AiPattern::AiEarly);
}
