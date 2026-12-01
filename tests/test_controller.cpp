#include <doctest/doctest.h>

#include <algorithm>

#include "controller/SessionController.h"
#include "storage/ActivityRepository.h"
#include "storage/AiVisitRepository.h"
#include "core/LabelPrompt.h"
#include "core/ScriptedModel.h"
#include "storage/TitleRepository.h"
#include "storage/TitleSuggestionRepository.h"
#include "storage/CheckInRepository.h"
#include "storage/Migrations.h"
#include "storage/SessionRepository.h"

using namespace std::chrono_literals;
using namespace focus;

namespace {

const SessionController::Clock::time_point t0{};

struct FakeSource : ActivitySource {
    std::optional<ForegroundWindow> window = ForegroundWindow{"Code.exe", "main.cpp - Visual Studio Code"};
    std::chrono::seconds idle{0};
    InputCounts counts;        // what the "keyboard and mouse" did since the controller last asked
    bool counting = false;     // whether the controller has asked this source to count input events
    std::optional<ForegroundWindow> foreground() override { return window; }
    std::chrono::seconds idleFor() override { return idle; }
    void setInputCounting(bool enabled) override { counting = enabled; }
    InputCounts takeInputCounts() override {
        const InputCounts taken = counts;
        counts                  = {};
        return taken;
    }
};

struct Rig {
    Database db = [] {
        auto d = Database::open(":memory:");
        migrate(d);
        return d;
    }();
    FakeSource source;
    std::vector<std::string> notifications;  // titles, in order
    SessionController controller;

    explicit Rig(bool reminders = false)
        : controller(db, source, makeConfig(reminders),
                     [this](const Notification& n) { notifications.push_back(n.title); }) {}

    static Configuration makeConfig(bool reminders) {
        auto c             = Configuration::defaults();
        c.remindersEnabled = reminders;
        return c;
    }
    bool notified(const std::string& title) const {
        return std::find(notifications.begin(), notifications.end(), title) != notifications.end();
    }
};

SessionPlan plan(std::chrono::minutes d = 25min, std::optional<int> budget = 3) {
    SessionPlan p;
    p.goal     = "write the controller";
    p.approach = "sketch the API first";
    p.duration = d;
    p.aiBudget = budget;
    return p;
}

CheckIn mood(int m, int e, const char* tag = "") {
    CheckIn c;
    c.mood   = m;
    c.energy = e;
    c.tag    = tag;
    return c;
}

}  // namespace

TEST_CASE("controller: a full session is saved, then closed with a check-in") {
    Rig rig;
    REQUIRE(rig.controller.start(plan(), mood(2, 3, "stuck"), t0));
    CHECK(rig.controller.snapshot(t0).phase == Phase::Focusing);

    rig.controller.tick(t0 + 2s);     // samples: editor -> Focus
    rig.controller.tick(t0 + 25min);  // time is up
    auto snap = rig.controller.snapshot(t0 + 25min);
    CHECK(snap.phase == Phase::CheckIn);
    REQUIRE(snap.lastFinished.has_value());
    CHECK(snap.lastFinished->outcome == SessionOutcome::Completed);
    CHECK(snap.lastFinished->secondsIn(ActivityCategory::Focus) > 1400);
    CHECK(snap.progress == doctest::Approx(1.0));

    // Already on disk before the user answers the check-in:
    CHECK(SessionRepository(rig.db).recent(5).size() == 1);

    rig.controller.submitAfterCheckIn(mood(4, 3, "calm"));
    CHECK(rig.controller.snapshot(t0 + 26min).phase == Phase::Idle);

    auto report = rig.controller.stats(7);
    CHECK(report.sessionsCompleted == 1);
    REQUIRE(report.avgMoodChange.has_value());
    CHECK(*report.avgMoodChange == doctest::Approx(2.0));
}

TEST_CASE("controller: skipping the check-in keeps the session and the 'before' mood") {
    Rig rig;
    rig.controller.start(plan(), mood(3, 3), t0);
    rig.controller.abandon(t0 + 5min);
    CHECK(rig.controller.snapshot(t0 + 5min).phase == Phase::CheckIn);
    rig.controller.skipAfterCheckIn();
    CHECK(rig.controller.snapshot(t0 + 5min).phase == Phase::Idle);

    auto sessions = SessionRepository(rig.db).recent(5);
    REQUIRE(sessions.size() == 1);
    CHECK(sessions[0].outcome == SessionOutcome::Abandoned);
    auto checkIns = CheckInRepository(rig.db).createdSince(0);
    REQUIRE(checkIns.size() == 1);
    CHECK(checkIns[0].kind == CheckInKind::BeforeSession);
    CHECK(checkIns[0].sessionId == sessions[0].id);
}

TEST_CASE("controller: AI windows are detected, counted and trigger the nudges") {
    Rig rig;
    rig.source.window = ForegroundWindow{"chrome.exe", "Claude - Google Chrome"};
    rig.controller.start(plan(25min, 0), mood(3, 3), t0);  // budget of zero visits
    rig.controller.tick(t0 + 2s);
    CHECK(rig.controller.snapshot(t0 + 2s).aiUsed == 1);
    CHECK(rig.notified("AI visit 1 of 0"));
    CHECK(rig.notified("AI budget used up"));
}

TEST_CASE("controller: manual AI log counts against the budget") {
    Rig rig;
    rig.controller.start(plan(25min, 1), mood(3, 3), t0);
    rig.controller.logAiUse(t0 + 1min);
    rig.controller.logAiUse(t0 + 2min);
    CHECK(rig.controller.snapshot(t0 + 2min).aiUsed == 2);
    CHECK(rig.notified("AI budget used up"));
}

TEST_CASE("controller: idle time becomes Away and holds back reminders until you return") {
    Rig rig(true);  // reminders on: first one is Eye break at 20 min
    rig.controller.start(plan(60min), mood(3, 3), t0);
    rig.controller.tick(t0 + 2s);

    rig.source.idle = 10min;
    rig.controller.tick(t0 + 21min);  // eye break is due, but nobody is there
    CHECK_FALSE(rig.controller.snapshot(t0 + 21min).present);
    CHECK_FALSE(rig.notified("Eye break"));
    CHECK(rig.controller.snapshot(t0 + 21min).secondsByCategory[static_cast<std::size_t>(ActivityCategory::Away)] > 0);

    rig.source.idle = 0s;
    rig.controller.tick(t0 + 21min + 2s);  // back at the keyboard
    CHECK(rig.notified("Eye break"));
}

TEST_CASE("controller: pause and resume") {
    Rig rig;
    rig.controller.start(plan(), mood(3, 3), t0);
    rig.controller.pause(t0 + 1min);
    CHECK(rig.controller.snapshot(t0 + 10min).phase == Phase::Paused);
    CHECK(rig.controller.snapshot(t0 + 10min).remainingSeconds == 24 * 60);  // frozen
    rig.controller.resume(t0 + 10min);
    CHECK(rig.controller.snapshot(t0 + 11min).phase == Phase::Focusing);
}

TEST_CASE("controller: refuses bad input and a second session") {
    Rig rig;
    auto p = plan();
    p.goal.clear();
    CHECK_FALSE(rig.controller.start(p, mood(3, 3), t0));          // no goal
    CHECK_FALSE(rig.controller.start(plan(), mood(9, 3), t0));     // mood out of range
    CHECK(rig.controller.start(plan(), mood(3, 3), t0));
    CHECK_FALSE(rig.controller.start(plan(), mood(3, 3), t0));     // already running
}

TEST_CASE("controller: recent sessions come back newest first") {
    Rig rig;
    for (int i = 0; i < 3; ++i) {
        auto p = plan();
        p.goal = "goal " + std::to_string(i);
        rig.controller.start(p, mood(3, 3), t0);
        rig.controller.abandon(t0 + 1min);
        rig.controller.skipAfterCheckIn();
    }
    auto recent = rig.controller.recentSessions(2);
    REQUIRE(recent.size() == 2);
    CHECK(recent[0].goal == "goal 2");
}

// ------------------------------------------------------------------------------------ day plan

TEST_CASE("plan: tasks are added in priority order and the must-do limit is explained") {
    Rig rig;
    CHECK(rig.controller.addTask("2026-11-23", "could do", Priority::Could, 20).ok);
    for (int i = 0; i < 3; ++i) CHECK(rig.controller.addTask("2026-11-23", "must " + std::to_string(i), Priority::Must, 30).ok);

    auto fourth = rig.controller.addTask("2026-11-23", "one too many", Priority::Must, 30);
    CHECK_FALSE(fourth.ok);
    CHECK(fourth.message.find("3 must-dos") != std::string::npos);

    auto tasks = rig.controller.tasksFor("2026-11-23");
    REQUIRE(tasks.size() == 4);
    CHECK(tasks[0].priority == Priority::Must);
    CHECK(tasks[3].priority == Priority::Could);

    CHECK_FALSE(rig.controller.addTask("2026-11-23", "", Priority::Should, 20).ok);       // no name
    CHECK_FALSE(rig.controller.addTask("2026-11-23", "x", Priority::Should, 0).ok);       // no estimate
}

TEST_CASE("plan: promoting to Must respects the limit; completing and dropping update the summary") {
    Rig rig;
    std::vector<std::int64_t> musts;
    for (int i = 0; i < 3; ++i) musts.push_back(rig.controller.addTask("2026-11-23", "m" + std::to_string(i), Priority::Must, 30).id);
    const auto should = rig.controller.addTask("2026-11-23", "s", Priority::Should, 60).id;

    CHECK_FALSE(rig.controller.setTaskPriority(should, Priority::Must).ok);   // three musts already
    rig.controller.setTaskStatus(musts[0], TaskStatus::Dropped);               // frees a slot
    CHECK(rig.controller.setTaskPriority(should, Priority::Must).ok);

    rig.controller.setTaskStatus(musts[1], TaskStatus::Done);
    auto plan = rig.controller.planFor("2026-11-23");
    CHECK(plan.total == 3);
    CHECK(plan.done == 1);
    CHECK(plan.dropped == 1);
    CHECK(plan.mustDone == 1);
}

TEST_CASE("plan: a session linked to a task adds its time to the task") {
    Rig rig;
    const auto id = rig.controller.addTask("2026-11-23", "write the controller", Priority::Must, 25).id;

    auto p   = plan();
    p.taskId = id;
    REQUIRE(rig.controller.start(p, mood(3, 3), t0));
    rig.controller.tick(t0 + 25min);
    rig.controller.skipAfterCheckIn();

    auto tasks = rig.controller.tasksFor("2026-11-23");
    REQUIRE(tasks.size() == 1);
    CHECK(tasks[0].actualSeconds == 25 * 60);
    CHECK(rig.controller.planFor("2026-11-23").actualMinutes == 25);
}

TEST_CASE("plan: a missing task id does not lose the session") {
    Rig rig;
    auto p   = plan();
    p.taskId = 4242;  // no such task
    REQUIRE(rig.controller.start(p, mood(3, 3), t0));
    rig.controller.abandon(t0 + 1min);  // must not throw on a foreign-key failure
    auto saved = rig.controller.recentSessions(1);
    REQUIRE(saved.size() == 1);
    CHECK_FALSE(saved[0].taskId.has_value());
}

TEST_CASE("plan: unfinished tasks carry over, extras beyond the must-do limit become Should") {
    Rig rig;
    for (int i = 0; i < 2; ++i) rig.controller.addTask("2026-11-22", "old must " + std::to_string(i), Priority::Must, 30);
    const auto doneId = rig.controller.addTask("2026-11-22", "already done", Priority::Must, 30).id;
    rig.controller.setTaskStatus(doneId, TaskStatus::Done);
    rig.controller.addTask("2026-11-23", "today must A", Priority::Must, 30);
    rig.controller.addTask("2026-11-23", "today must B", Priority::Must, 30);

    CHECK(rig.controller.unfinishedBefore("2026-11-23") == 2);
    CHECK(rig.controller.carryOverUnfinished("2026-11-23") == 2);
    CHECK(rig.controller.carryOverUnfinished("2026-11-23") == 0);  // nothing left to move

    auto today = rig.controller.tasksFor("2026-11-23");
    CHECK(today.size() == 4);
    int musts = 0;
    for (const auto& t : today) musts += t.priority == Priority::Must;
    CHECK(musts == 3);  // one old must fit (2 + 1), the other was demoted to Should
}

// ------------------------------------------------------------------------------ water and meals

namespace {
LocalTime local(int minute, const char* day = "2026-11-23") { return LocalTime{day, minute}; }
}  // namespace

TEST_CASE("wellness: glasses can be logged and undone, and the snapshot shows pace") {
    Rig rig;
    rig.controller.logWater(local(9 * 60));
    rig.controller.logWater(local(10 * 60));
    auto snap = rig.controller.wellness(local(15 * 60));
    CHECK(snap.glasses == 2);
    CHECK(snap.goal == 8);
    CHECK(snap.expected == 4);  // 15:00 is halfway through 08:00-22:00

    CHECK(rig.controller.undoWater(local(15 * 60)));
    CHECK(rig.controller.wellness(local(15 * 60)).glasses == 1);
}

TEST_CASE("wellness: the water goal is saved and survives a restart") {
    Rig rig;
    rig.controller.setWaterGoal(10);
    CHECK(rig.controller.wellness(local(12 * 60)).goal == 10);

    SessionController reopened(rig.db, rig.source, Configuration::defaults());  // a "restart" on the same database
    CHECK(reopened.wellness(local(12 * 60)).goal == 10);

    rig.controller.setWaterGoal(500);
    CHECK(rig.controller.wellness(local(12 * 60)).goal == 20);  // clamped, and the clamped value is what is stored
}

TEST_CASE("wellness: a water reminder fires when behind pace, then waits") {
    Rig rig;
    rig.controller.tickWellness(local(10 * 60), t0);
    CHECK(rig.notified("Time for water"));

    const auto before = rig.notifications.size();
    rig.controller.tickWellness(local(10 * 60 + 1), t0 + 10s);  // looked at too recently: ignored
    CHECK(rig.notifications.size() == before);
}

TEST_CASE("wellness: logging a glass quietens the reminder") {
    Rig rig;
    rig.controller.logWater(local(9 * 60 + 50));
    rig.controller.tickWellness(local(10 * 60), t0);
    CHECK_FALSE(rig.notified("Time for water"));  // just had one, and pace is only 1 glass
}

TEST_CASE("wellness: nothing is shown while away, and it appears on return") {
    Rig rig;
    rig.source.idle = 20min;
    rig.controller.tickWellness(local(10 * 60), t0);
    CHECK(rig.notifications.empty());

    rig.source.idle = 0s;
    rig.controller.tickWellness(local(10 * 60 + 1), t0 + 31s);
    CHECK(rig.notified("Time for water"));
}

TEST_CASE("wellness: meals are reminded, answered, and reflected in the snapshot") {
    Rig rig;
    rig.controller.logWater(local(12 * 60 + 25));
    rig.controller.tickWellness(local(12 * 60 + 30), t0);
    CHECK(rig.notified("Lunch time"));

    auto snap = rig.controller.wellness(local(12 * 60 + 30));
    REQUIRE(snap.meals.size() == 3);
    CHECK(snap.meals[0].state == MealState::Missed);    // breakfast window ended at 10:00
    CHECK(snap.meals[1].state == MealState::Due);       // lunch
    CHECK(snap.meals[2].state == MealState::Upcoming);  // dinner

    rig.controller.setMeal(local(12 * 60 + 40), "lunch", MealStatus::Ate);
    CHECK(rig.controller.wellness(local(12 * 60 + 40)).meals[1].state == MealState::Ate);
    rig.controller.setMeal(local(12 * 60 + 40), "lunch", std::nullopt);  // changed my mind
    CHECK(rig.controller.wellness(local(12 * 60 + 40)).meals[1].state == MealState::Due);
}

TEST_CASE("wellness: it can be switched off") {
    Rig rig;
    auto cfg            = Configuration::defaults();
    cfg.wellnessEnabled = false;
    cfg.remindersEnabled = false;
    std::vector<std::string> seen;
    SessionController quiet(rig.db, rig.source, cfg, [&](const Notification& n) { seen.push_back(n.title); });
    quiet.tickWellness(local(10 * 60), t0);
    CHECK(seen.empty());
}

// ------------------------------------------------------------------------------ all-day activity

namespace {
// Runs the tracker once every 5 s from minute `startMinute` for `minutes` minutes.
void trackFor(Rig& rig, int startMinute, int minutes, std::chrono::seconds& clockSeconds) {
    const int samples = minutes * 12;
    for (int i = 0; i < samples; ++i) {
        rig.controller.trackActivity(local(startMinute + (i * 5) / 60), t0 + clockSeconds);
        clockSeconds += 5s;
    }
}
int secondsIn(const DaySummary& s, ActivityCategory c) { return static_cast<int>(s.secondsByCategory[static_cast<std::size_t>(c)]); }
}  // namespace

TEST_CASE("activity: app names and categories are recorded, never window titles") {
    Rig rig;
    rig.source.window = ForegroundWindow{"Code.exe", "secret-plans.md - Visual Studio Code"};
    std::chrono::seconds clock{0};
    trackFor(rig, 9 * 60, 10, clock);

    auto day = rig.controller.daySummary("2026-11-23");
    CHECK(secondsIn(day, ActivityCategory::Focus) >= 590);  // ~10 minutes (the last sample is still "held")
    REQUIRE_FALSE(day.topApps.empty());
    CHECK(day.topApps[0].app == "code");                    // normalised process name
    for (const auto& a : day.topApps) CHECK(a.app.find("secret") == std::string::npos);
}

TEST_CASE("activity: finished minutes are saved, recent ones stay buffered, and both show in the summary") {
    Rig rig;
    std::chrono::seconds clock{0};
    trackFor(rig, 9 * 60, 12, clock);  // 09:00 to 09:12; flushes happen as the clock passes the 6-minute hold-back

    CHECK_FALSE(ActivityRepository(rig.db).forDay("2026-11-23").empty());   // older minutes already on disk
    auto day = rig.controller.daySummary("2026-11-23");
    CHECK(secondsIn(day, ActivityCategory::Focus) >= 700);                  // saved + buffered together

    rig.controller.flushActivity();
    CHECK(secondsIn(rig.controller.daySummary("2026-11-23"), ActivityCategory::Focus) == secondsIn(day, ActivityCategory::Focus));
}

TEST_CASE("activity: an absence is moved from the app to Away, including the part already credited") {
    Rig rig;
    std::chrono::seconds clock{0};
    trackFor(rig, 9 * 60, 10, clock);          // ten minutes at the keyboard
    rig.source.idle = 5min;                    // the idle counter has just reached the threshold
    rig.controller.trackActivity(local(9 * 60 + 10), t0 + clock);
    clock += 5s;
    rig.source.idle = 5min + 5s;
    rig.controller.trackActivity(local(9 * 60 + 10), t0 + clock);

    auto day = rig.controller.daySummary("2026-11-23");
    CHECK(secondsIn(day, ActivityCategory::Away) >= 300);
    CHECK(secondsIn(day, ActivityCategory::Focus) <= 305);   // about 5 real minutes of work, not 10
}

TEST_CASE("activity: a long gap (laptop asleep) is not credited") {
    Rig rig;
    std::chrono::seconds clock{0};
    trackFor(rig, 9 * 60, 1, clock);
    const auto before = secondsIn(rig.controller.daySummary("2026-11-23"), ActivityCategory::Focus);
    rig.controller.trackActivity(local(11 * 60), t0 + 2h);  // two hours later
    rig.controller.flushActivity();
    CHECK(secondsIn(rig.controller.daySummary("2026-11-23"), ActivityCategory::Focus) - before <= 15);
}

TEST_CASE("activity: pausing tracking records nothing, is remembered, and the pause is not credited") {
    Rig rig;
    std::chrono::seconds clock{0};
    trackFor(rig, 9 * 60, 2, clock);
    rig.controller.setTrackingEnabled(false);
    const auto saved = secondsIn(rig.controller.daySummary("2026-11-23"), ActivityCategory::Focus);
    trackFor(rig, 9 * 60 + 2, 30, clock);                    // thirty minutes while paused
    CHECK(secondsIn(rig.controller.daySummary("2026-11-23"), ActivityCategory::Focus) == saved);

    SessionController reopened(rig.db, rig.source, Configuration::defaults());
    CHECK_FALSE(reopened.trackingEnabled());                 // the choice survived a restart

    rig.controller.setTrackingEnabled(true);
    rig.controller.trackActivity(local(10 * 60), t0 + clock);
    clock += 5s;
    rig.controller.trackActivity(local(10 * 60), t0 + clock);
    CHECK(secondsIn(rig.controller.daySummary("2026-11-23"), ActivityCategory::Focus) - saved <= 10);  // only the 5 s after resuming
}

TEST_CASE("activity: a day's data can be deleted, buffered minutes included") {
    Rig rig;
    std::chrono::seconds clock{0};
    trackFor(rig, 9 * 60, 12, clock);
    rig.controller.clearActivity("2026-11-23");
    CHECK(rig.controller.daySummary("2026-11-23").activeSeconds == 0);
    CHECK(ActivityRepository(rig.db).forDay("2026-11-23").empty());
}

// ---------------------------------------------------------------- tracking modes, profile, rules

namespace {
// Records 5 minutes of Code.exe at the given day/time.
void trackAt(Rig& rig, const char* day, int minute, std::chrono::seconds& clock) {
    for (int i = 0; i < 60; ++i) {
        rig.controller.trackActivity(LocalTime{day, minute + (i * 5) / 60}, t0 + clock);
        clock += 5s;
    }
}
bool hasApp(const DaySummary& d, const std::string& app) {
    for (const auto& a : d.topApps) if (a.app == app) return true;
    return false;
}
}  // namespace

TEST_CASE("modes: during work hours the app name is kept") {
    Rig rig;  // default policy: Work Monday-Friday 09:00-17:00
    rig.source.window = ForegroundWindow{"Code.exe", "x"};
    std::chrono::seconds clock{0};
    trackAt(rig, "2026-11-25", 10 * 60, clock);  // a Wednesday morning
    auto day = rig.controller.daySummary("2026-11-25");
    CHECK(hasApp(day, "code"));
    CHECK(rig.controller.currentTrackingMode(LocalTime{"2026-11-25", 10 * 60}) == TrackingMode::Work);
}

TEST_CASE("modes: outside work hours only the category is kept, never the app") {
    Rig rig;
    rig.source.window = ForegroundWindow{"Code.exe", "x"};
    std::chrono::seconds clock{0};
    trackAt(rig, "2026-11-25", 22 * 60, clock);  // a Wednesday night
    auto day = rig.controller.daySummary("2026-11-25");
    CHECK(secondsIn(day, ActivityCategory::Focus) > 0);   // the time is known...
    CHECK_FALSE(hasApp(day, "code"));                      // ...but not which app
    for (const auto& a : day.topApps) CHECK(a.app.empty());
    CHECK(rig.controller.currentTrackingMode(LocalTime{"2026-11-25", 22 * 60}) == TrackingMode::Private);
}

TEST_CASE("modes: Off records nothing, keeps what was already recorded, and does not credit the gap") {
    Rig rig;
    TrackingPolicy p;
    p.otherwise = TrackingMode::Off;
    REQUIRE(rig.controller.setTrackingPolicy(p));

    std::chrono::seconds clock{0};
    trackAt(rig, "2026-11-25", 16 * 60, clock);                 // work hours: recorded
    const auto before = rig.controller.daySummary("2026-11-25").activeSeconds;
    trackAt(rig, "2026-11-25", 20 * 60, clock);                 // evening: Off
    CHECK(rig.controller.daySummary("2026-11-25").activeSeconds == before);
    CHECK(ActivityRepository(rig.db).forDay("2026-11-25").size() > 0);   // the earlier time was saved, not lost
}

TEST_CASE("modes: the pause switch beats the schedule") {
    Rig rig;
    rig.controller.setTrackingEnabled(false);
    CHECK(rig.controller.currentTrackingMode(LocalTime{"2026-11-25", 10 * 60}) == TrackingMode::Off);
}

TEST_CASE("modes: the policy and profile are saved, validated and survive a restart") {
    Rig rig;
    TrackingPolicy p;
    p.duringWork = TrackingMode::Work;
    p.otherwise  = TrackingMode::Off;
    p.schedule.days = 0b0111111;   // Saturday counts too
    p.schedule.startMinute = 8 * 60;
    p.schedule.endMinute   = 18 * 60;
    REQUIRE(rig.controller.setTrackingPolicy(p));

    TrackingPolicy bad = p;
    bad.schedule.startMinute = 19 * 60;   // starts after it ends
    CHECK_FALSE(rig.controller.setTrackingPolicy(bad));
    CHECK(rig.controller.trackingPolicy().schedule.startMinute == 8 * 60);  // unchanged

    rig.controller.setProfile({"  intern  ", "Mostly coding."});
    SessionController reopened(rig.db, rig.source, Configuration::defaults());
    CHECK(reopened.trackingPolicy().otherwise == TrackingMode::Off);
    CHECK(reopened.trackingPolicy().schedule.days == 0b0111111);
    CHECK(reopened.trackingPolicy().schedule.endMinute == 18 * 60);
    CHECK(reopened.profile().role == "intern");
    CHECK(reopened.profile().purpose == "Mostly coding.");
}

TEST_CASE("rules: a user override changes how the app is classified from now on, and today's recorded time") {
    Rig rig;
    rig.source.window = ForegroundWindow{"Figma.exe", "Design"};   // no built-in opinion: Neutral
    std::chrono::seconds clock{0};
    trackAt(rig, "2026-11-25", 10 * 60, clock);
    CHECK(secondsIn(rig.controller.daySummary("2026-11-25"), ActivityCategory::Neutral) > 0);

    rig.controller.setAppCategory("Figma.exe", ActivityCategory::Focus, "2026-11-25");
    auto day = rig.controller.daySummary("2026-11-25");
    CHECK(secondsIn(day, ActivityCategory::Neutral) == 0);          // today's time was re-labelled
    CHECK(secondsIn(day, ActivityCategory::Focus) > 0);

    trackAt(rig, "2026-11-25", 11 * 60, clock);                      // and new time uses the rule
    CHECK(secondsIn(rig.controller.daySummary("2026-11-25"), ActivityCategory::Neutral) == 0);

    SessionController reopened(rig.db, rig.source, Configuration::defaults());
    CHECK(reopened.appRules().at("figma") == ActivityCategory::Focus);   // saved

    rig.controller.clearAppCategory("figma");
    CHECK(rig.controller.appRules().empty());
}

TEST_CASE("rules: marking a browser as focus does not hide an AI chat in a tab") {
    Rig rig;
    rig.controller.setAppCategory("chrome.exe", ActivityCategory::Focus, "2026-11-25");
    std::chrono::seconds clock{0};
    rig.source.window = ForegroundWindow{"chrome.exe", "Docs - Google Chrome"};
    trackAt(rig, "2026-11-25", 10 * 60, clock);
    rig.source.window = ForegroundWindow{"chrome.exe", "Claude - Google Chrome"};
    trackAt(rig, "2026-11-25", 10 * 60 + 5, clock);
    auto day = rig.controller.daySummary("2026-11-25");
    CHECK(secondsIn(day, ActivityCategory::Focus) > 0);
    CHECK(secondsIn(day, ActivityCategory::AiAssistant) > 0);
}

TEST_CASE("rules: away cannot be assigned to an app") {
    Rig rig;
    rig.controller.setAppCategory("steam", ActivityCategory::Away, "2026-11-25");
    CHECK(rig.controller.appRules().empty());
}

// ---------------------------------------------------------------------------------- engagement

namespace {
void useMode(Rig& rig, TrackingMode duringWork) {
    TrackingPolicy p;
    p.duringWork = duringWork;
    REQUIRE(rig.controller.setTrackingPolicy(p));
}
}  // namespace

TEST_CASE("engagement: time at the keyboard is engaged, time just sitting in front of an app is not") {
    Rig rig;  // Monday 09:00 is inside the default work hours
    std::chrono::seconds clock{0};
    trackFor(rig, 9 * 60, 2, clock);   // two minutes with input in every interval (idle stays at 0)
    rig.source.idle = 30s;             // then two minutes with the app in front and nobody touching anything
    trackFor(rig, 9 * 60 + 2, 2, clock);

    auto day = rig.controller.daySummary("2026-11-23");
    CHECK(day.hasEngagementData);
    CHECK(secondsIn(day, ActivityCategory::Focus) >= 235);
    CHECK(day.engagedSeconds >= 110);
    CHECK(day.engagedSeconds <= 125);                              // about half of it: the first two minutes
    CHECK(day.engagedShare(ActivityCategory::Focus) < 0.55);
    CHECK(day.engagedShare(ActivityCategory::Focus) > 0.45);
}

TEST_CASE("engagement: a change of window or tab is counted, the same page again is not, and no title is kept") {
    Rig rig;
    std::chrono::seconds clock{0};
    for (int i = 0; i < 24; ++i) {   // two minutes, sampled every 5 s, flipping between two tabs of the same browser
        rig.source.window = ForegroundWindow{"msedge.exe", i % 2 == 0 ? "Inbox - Mail - Edge" : "Some private page - Edge"};
        rig.controller.trackActivity(local(9 * 60 + (i * 5) / 60), t0 + clock);
        clock += 5s;
    }
    auto flipping = rig.controller.daySummary("2026-11-23");
    CHECK(flipping.foregroundChanges == 23);   // every sample after the first was a different tab

    Rig calm;
    std::chrono::seconds calmClock{0};
    trackFor(calm, 9 * 60, 2, calmClock);      // the same window the whole time
    CHECK(calm.controller.daySummary("2026-11-23").foregroundChanges == 0);

    for (const auto& b : ActivityRepository(rig.db).forDay("2026-11-23")) {
        CHECK(b.app.find("Inbox") == std::string::npos);   // app names only: the titles were never stored
        CHECK(b.app.find("private") == std::string::npos);
    }
}

TEST_CASE("engagement: a moment with no foreground window does not turn one switch into two") {
    Rig rig;
    std::chrono::seconds clock{0};
    auto sample = [&](std::optional<ForegroundWindow> w) {
        rig.source.window = w;
        rig.controller.trackActivity(local(9 * 60), t0 + clock);
        clock += 5s;
    };
    sample(ForegroundWindow{"Code.exe", "a"});
    sample(std::nullopt);                          // mid alt-tab, Windows reports nothing
    sample(ForegroundWindow{"chrome.exe", "b"});   // one real switch
    sample(ForegroundWindow{"chrome.exe", "b"});
    CHECK(rig.controller.daySummary("2026-11-23").foregroundChanges == 1);
}

TEST_CASE("engagement: Work mode never listens for scrolls, keys or clicks") {
    Rig rig;
    useMode(rig, TrackingMode::Work);
    rig.source.counts = InputCounts{10, 20, 3};
    std::chrono::seconds clock{0};
    trackFor(rig, 9 * 60, 1, clock);

    CHECK_FALSE(rig.source.counting);              // the source was never asked to count
    CHECK(rig.source.counts.scrolls == 10);        // and nothing was even read from it
    auto day = rig.controller.daySummary("2026-11-23");
    CHECK(day.scrollEvents == 0);
    CHECK(day.keyEvents == 0);
    CHECK(day.clickEvents == 0);
    CHECK(day.engagedSeconds > 0);                 // the engagement basics are still there
}

TEST_CASE("engagement: Detailed mode listens, and the counts land in the day") {
    Rig rig;
    useMode(rig, TrackingMode::Detailed);
    std::chrono::seconds clock{0};
    for (int i = 0; i < 24; ++i) {
        rig.source.counts = InputCounts{2, 5, 1};   // what happened since the previous sample
        rig.controller.trackActivity(local(9 * 60 + (i * 5) / 60), t0 + clock);
        clock += 5s;
    }
    CHECK(rig.source.counting);
    auto day = rig.controller.daySummary("2026-11-23");
    CHECK(day.scrollEvents == 46);   // 23 intervals: the first sample has no interval behind it
    CHECK(day.keyEvents == 115);
    CHECK(day.clickEvents == 23);
}

TEST_CASE("engagement: listening stops at once when tracking is paused or the mode drops below Detailed") {
    Rig rig;
    useMode(rig, TrackingMode::Detailed);
    std::chrono::seconds clock{0};
    trackFor(rig, 9 * 60, 1, clock);
    REQUIRE(rig.source.counting);

    rig.controller.setTrackingEnabled(false);
    CHECK_FALSE(rig.source.counting);              // right away, without waiting for the next tick

    rig.controller.setTrackingEnabled(true);
    trackFor(rig, 9 * 60 + 1, 1, clock);
    CHECK(rig.source.counting);                    // back on, because the mode still allows it

    useMode(rig, TrackingMode::Work);
    rig.controller.trackActivity(local(9 * 60 + 2), t0 + clock);
    CHECK_FALSE(rig.source.counting);              // the next tick notices the lower level
}

TEST_CASE("engagement: input counts gathered while away are discarded, not credited to a later moment") {
    Rig rig;
    useMode(rig, TrackingMode::Detailed);
    std::chrono::seconds clock{0};
    trackFor(rig, 9 * 60, 1, clock);

    rig.source.idle   = 6min;                     // past the away threshold
    rig.source.counts = InputCounts{9, 9, 9};
    rig.controller.trackActivity(local(9 * 60 + 1), t0 + clock);
    clock += 5s;
    CHECK(rig.source.counts.scrolls == 0);         // drained, even though they were not used

    rig.source.idle = 0s;
    trackFor(rig, 9 * 60 + 2, 1, clock);
    auto day = rig.controller.daySummary("2026-11-23");
    CHECK(day.scrollEvents == 0);
    CHECK(day.keyEvents == 0);
}

TEST_CASE("engagement: Private mode keeps engagement but still never the app name, and no input counts") {
    Rig rig;
    useMode(rig, TrackingMode::Private);
    rig.source.counts = InputCounts{4, 4, 4};
    std::chrono::seconds clock{0};
    trackFor(rig, 9 * 60, 2, clock);

    auto day = rig.controller.daySummary("2026-11-23");
    CHECK(day.hasEngagementData);
    CHECK(day.engagedSeconds > 0);
    CHECK(day.scrollEvents == 0);
    CHECK_FALSE(rig.source.counting);
    for (const auto& a : day.topApps) CHECK(a.app.empty());
}

TEST_CASE("engagement: Off records nothing at all, including engagement") {
    Rig rig;
    useMode(rig, TrackingMode::Off);
    std::chrono::seconds clock{0};
    trackFor(rig, 9 * 60, 2, clock);
    CHECK(rig.controller.daySummary("2026-11-23").hasEngagementData == false);
    CHECK_FALSE(rig.source.counting);
    CHECK(ActivityRepository(rig.db).forDay("2026-11-23").empty());
}

TEST_CASE("engagement: it survives being saved and reloaded, merged with what is still buffered") {
    Rig rig;
    useMode(rig, TrackingMode::Detailed);
    std::chrono::seconds clock{0};
    for (int i = 0; i < 12 * 12; ++i) {   // twelve minutes, so the older ones are flushed to the database
        rig.source.counts = InputCounts{1, 2, 0};
        rig.controller.trackActivity(local(9 * 60 + (i * 5) / 60), t0 + clock);
        clock += 5s;
    }
    const auto before = rig.controller.daySummary("2026-11-23");
    CHECK_FALSE(ActivityRepository(rig.db).forDay("2026-11-23").empty());   // some of it is already on disk

    rig.controller.flushActivity();
    const auto after = rig.controller.daySummary("2026-11-23");
    CHECK(after.scrollEvents == before.scrollEvents);
    CHECK(after.keyEvents == before.keyEvents);
    CHECK(after.engagedSeconds == before.engagedSeconds);
    CHECK(after.scrollEvents == 143);
}

// ---------------------------------------------------------------------------------- AI versus solo

namespace {
SessionPlan planMode(AiMode mode, std::optional<int> budget = 3) {
    SessionPlan p = plan(25min, budget);
    p.aiMode      = mode;
    return p;
}
const ForegroundWindow kEditor{"Code.exe", "main.cpp - Visual Studio Code"};
const ForegroundWindow kAi{"chrome.exe", "Claude - Google Chrome"};

std::int64_t lastSessionId(Rig& rig) { return SessionRepository(rig.db).recent(1).at(0).id; }
}  // namespace

TEST_CASE("ai: visits are saved with the session, with when they began and how long they lasted") {
    Rig rig;
    rig.controller.start(planMode(AiMode::Assisted), mood(3, 3), t0);
    rig.source.window = kEditor;
    rig.controller.tick(t0 + 2s);
    rig.source.window = kAi;
    rig.controller.tick(t0 + 7min);     // switched to the AI tool seven minutes in
    rig.controller.tick(t0 + 8min);
    rig.source.window = kEditor;
    rig.controller.tick(t0 + 9min);     // and back to work two minutes later
    rig.controller.abandon(t0 + 10min);

    auto sessions = SessionRepository(rig.db).recent(1);
    REQUIRE(sessions.size() == 1);
    CHECK(sessions[0].aiMode == AiMode::Assisted);
    CHECK(sessions[0].firstAiSeconds == 420);

    auto visits = AiVisitRepository(rig.db).forSession(sessions[0].id);
    REQUIRE(visits.size() == 1);
    CHECK(visits[0].offsetSeconds == 420);
    CHECK(visits[0].durationSeconds == 120);
    CHECK(visits[0].source == AiVisitSource::Detected);
    CHECK(visits[0].rating == AiRating::Unrated);
}

TEST_CASE("ai: a manual log is saved as a visit with no duration") {
    Rig rig;
    rig.controller.start(planMode(AiMode::Assisted), mood(3, 3), t0);
    rig.controller.logAiUse(t0 + 3min);
    rig.controller.abandon(t0 + 5min);

    auto visits = AiVisitRepository(rig.db).forSession(lastSessionId(rig));
    REQUIRE(visits.size() == 1);
    CHECK(visits[0].source == AiVisitSource::Manual);
    CHECK(visits[0].offsetSeconds == 180);
    CHECK(visits[0].durationSeconds == 0);
}

TEST_CASE("ai: a session with no AI saves no visits, and 'never reached for it' stays empty") {
    Rig rig;
    rig.controller.start(planMode(AiMode::Solo), mood(3, 3), t0);
    rig.controller.tick(t0 + 2s);
    rig.controller.abandon(t0 + 5min);
    auto sessions = SessionRepository(rig.db).recent(1);
    CHECK(sessions[0].aiMode == AiMode::Solo);
    CHECK_FALSE(sessions[0].firstAiSeconds.has_value());
    CHECK(AiVisitRepository(rig.db).forSession(sessions[0].id).empty());
}

TEST_CASE("ai: the snapshot shows the plan and asks 'did that help?' only once a visit is over") {
    Rig rig;
    rig.controller.start(planMode(AiMode::Solo), mood(3, 3), t0);
    CHECK(rig.controller.snapshot(t0).aiMode == AiMode::Solo);
    CHECK_FALSE(rig.controller.snapshot(t0).aiRatingPending);

    rig.source.window = kAi;
    rig.controller.tick(t0 + 2s);
    CHECK_FALSE(rig.controller.snapshot(t0 + 2s).aiRatingPending);       // still in it
    rig.source.window = kEditor;
    rig.controller.tick(t0 + 5min);
    CHECK(rig.controller.snapshot(t0 + 5min).aiRatingPending);           // now it can be answered
}

TEST_CASE("ai: rating a visit during the session is saved with it") {
    Rig rig;
    rig.controller.start(planMode(AiMode::Assisted), mood(3, 3), t0);
    rig.source.window = kAi;
    rig.controller.tick(t0 + 6min);
    rig.source.window = kEditor;
    rig.controller.tick(t0 + 8min);

    CHECK(rig.controller.rateLastAiVisit(AiRating::Helped));
    CHECK_FALSE(rig.controller.snapshot(t0 + 8min).aiRatingPending);
    CHECK_FALSE(rig.controller.rateLastAiVisit(AiRating::No));           // one answer per visit
    rig.controller.abandon(t0 + 9min);

    auto visits = AiVisitRepository(rig.db).forSession(lastSessionId(rig));
    REQUIRE(visits.size() == 1);
    CHECK(visits[0].rating == AiRating::Helped);
}

TEST_CASE("ai: a visit still open when time runs out can be rated during the check-in") {
    Rig rig;
    rig.controller.start(planMode(AiMode::Assisted), mood(3, 3), t0);
    rig.source.window = kAi;
    rig.controller.tick(t0 + 20min);      // asked AI near the end...
    rig.controller.tick(t0 + 25min);      // ...and the timer ran out while still in it

    auto snap = rig.controller.snapshot(t0 + 25min);
    REQUIRE(snap.phase == Phase::CheckIn);
    CHECK(snap.aiRatingPending);
    CHECK(AiVisitRepository(rig.db).forSession(lastSessionId(rig)).at(0).durationSeconds == 300);   // 20 to 25 min

    CHECK(rig.controller.rateLastAiVisit(AiRating::Partly));
    CHECK_FALSE(rig.controller.snapshot(t0 + 25min).aiRatingPending);
    CHECK_FALSE(rig.controller.rateLastAiVisit(AiRating::No));
    CHECK(AiVisitRepository(rig.db).forSession(lastSessionId(rig)).at(0).rating == AiRating::Partly);
    REQUIRE(rig.controller.snapshot(t0 + 25min).lastFinished.has_value());
    CHECK(rig.controller.snapshot(t0 + 25min).lastFinished->aiLog.at(0).rating == AiRating::Partly);
}

TEST_CASE("ai: skipping the check-in leaves the last visit unrated, and the question goes away") {
    Rig rig;
    rig.controller.start(planMode(AiMode::Assisted), mood(3, 3), t0);
    rig.controller.logAiUse(t0 + 2min);
    rig.controller.abandon(t0 + 5min);
    CHECK(rig.controller.snapshot(t0 + 5min).aiRatingPending);

    rig.controller.skipAfterCheckIn();
    CHECK_FALSE(rig.controller.snapshot(t0 + 6min).aiRatingPending);
    CHECK_FALSE(rig.controller.rateLastAiVisit(AiRating::Helped));       // too late: the session is closed
    CHECK(AiVisitRepository(rig.db).forSession(lastSessionId(rig)).at(0).rating == AiRating::Unrated);   // unknown, not bad
}

TEST_CASE("ai: starting a new session drops a question nobody answered") {
    Rig rig;
    rig.controller.start(planMode(AiMode::Assisted), mood(3, 3), t0);
    rig.controller.logAiUse(t0 + 2min);
    rig.controller.abandon(t0 + 5min);
    REQUIRE(rig.controller.snapshot(t0 + 5min).aiRatingPending);

    REQUIRE(rig.controller.start(planMode(AiMode::Assisted), mood(3, 3), t0 + 6min));
    CHECK_FALSE(rig.controller.snapshot(t0 + 6min).aiRatingPending);
}

TEST_CASE("ai: there is nothing to rate when nothing is running") {
    Rig rig;
    CHECK_FALSE(rig.controller.rateLastAiVisit(AiRating::Helped));
}

TEST_CASE("ai nudges: Assisted says how many visits, Solo says it was planned without AI, Throughout says nothing") {
    {
        Rig rig;
        rig.source.window = kAi;
        rig.controller.start(planMode(AiMode::Assisted, 3), mood(3, 3), t0);
        rig.controller.tick(t0 + 2s);
        CHECK(rig.notified("AI visit 1 of 3"));
    }
    {
        Rig rig;
        rig.source.window = kAi;
        rig.controller.start(planMode(AiMode::Solo), mood(3, 3), t0);
        rig.controller.tick(t0 + 2s);
        CHECK(rig.notified("AI in a solo session"));
        CHECK_FALSE(rig.notified("AI budget used up"));                  // one message, not two
        CHECK_FALSE(rig.notified("AI visit 1 of 0"));
    }
    {
        Rig rig;
        rig.source.window = kAi;
        rig.controller.start(planMode(AiMode::Throughout), mood(3, 3), t0);
        rig.controller.tick(t0 + 2s);
        rig.controller.logAiUse(t0 + 1min);
        CHECK(rig.notifications == std::vector<std::string>{"Focus started"});   // AI is the plan: no nagging, still recorded
        CHECK(rig.controller.snapshot(t0 + 1min).aiUsed == 2);
    }
}

TEST_CASE("ai tasks: a task remembers what you plan for AI, and it survives being carried over") {
    Rig rig;
    auto added = rig.controller.addTask("2026-11-22", "write the proof", Priority::Should, 25);
    REQUIRE(added.ok);
    CHECK(rig.controller.task(added.id)->aiMode == AiMode::Assisted);    // the original behaviour is the default

    CHECK(rig.controller.setTaskAiMode(added.id, AiMode::Solo).ok);
    CHECK(rig.controller.task(added.id)->aiMode == AiMode::Solo);
    CHECK_FALSE(rig.controller.setTaskAiMode(9999, AiMode::Solo).ok);    // a task that no longer exists

    CHECK(rig.controller.carryOverUnfinished("2026-11-23") == 1);
    CHECK(rig.controller.tasksFor("2026-11-23").at(0).aiMode == AiMode::Solo);
}

TEST_CASE("ai report: sessions are summarized by what was planned and what happened") {
    Rig rig;
    rig.source.window = kAi;
    rig.controller.start(planMode(AiMode::Solo), mood(3, 3), t0);        // planned without AI, used it
    rig.controller.tick(t0 + 2s);
    rig.controller.abandon(t0 + 3min);
    rig.controller.skipAfterCheckIn();

    rig.source.window = kEditor;
    rig.controller.start(planMode(AiMode::Assisted), mood(3, 3), t0 + 10min);   // no AI at all
    rig.controller.tick(t0 + 10min + 2s);
    rig.controller.abandon(t0 + 15min);

    auto report = rig.controller.aiReport(30);
    CHECK(report.sessions == 2);
    CHECK(report.solo == 1);
    CHECK(report.assisted == 1);
    CHECK(report.sessionsWithAi == 1);
    CHECK(report.count(AiPattern::SoloBroken) == 1);
    CHECK(report.count(AiPattern::None) == 1);
}

// ---------------------------------------------------------------------------------- window titles

namespace {
// Sample every 5 s for `seconds` with one page in front. `clock` carries on from where the last call stopped.
void watchPage(Rig& rig, std::chrono::seconds& clock, const char* process, const char* title, int seconds) {
    rig.source.window = ForegroundWindow{process, title};
    for (int s = 0; s < seconds; s += 5) {
        rig.controller.trackActivity(local(9 * 60 + static_cast<int>(clock.count()) / 60), t0 + clock);
        clock += 5s;
    }
}
std::vector<TitleSlice> savedTitles(Rig& rig, const char* app = "chrome") { return TitleRepository(rig.db).forApp("2026-11-23", app); }
}  // namespace

TEST_CASE("titles: Work mode and below never keep a title, however long you stay on the page") {
    for (auto mode : {TrackingMode::Work, TrackingMode::Private}) {
        Rig rig;
        useMode(rig, mode);
        std::chrono::seconds clock{0};
        watchPage(rig, clock, "chrome.exe", "Inbox - Mail - Google Chrome", 300);
        rig.controller.flushActivity();
        CHECK(savedTitles(rig).empty());
        CHECK(rig.controller.titlesFor("2026-11-23", "chrome").empty());
    }
}

TEST_CASE("titles: the highest level keeps a page that had a minute of your time, as its normalised title") {
    Rig rig;
    useMode(rig, TrackingMode::Detailed);
    std::chrono::seconds clock{0};
    watchPage(rig, clock, "chrome.exe", "(3) Inbox - Mail - Google Chrome", 120);
    rig.controller.flushActivity();

    auto got = savedTitles(rig);
    REQUIRE(got.size() == 1);
    CHECK(got[0].title == "Inbox - Mail");            // no unread count, no browser name
    CHECK(got[0].app == "chrome");
    CHECK(got[0].seconds >= 110);
    CHECK(got[0].seconds <= 120);
    CHECK(got[0].activeSeconds > 0);                  // input was present (the fake source reports it)
}

TEST_CASE("titles: a page that had less than a minute of your time is not kept") {
    Rig rig;
    useMode(rig, TrackingMode::Detailed);
    std::chrono::seconds clock{0};
    watchPage(rig, clock, "chrome.exe", "Glanced at - Google Chrome", 40);
    watchPage(rig, clock, "chrome.exe", "Worked on - Google Chrome", 120);
    rig.controller.flushActivity();
    auto got = savedTitles(rig);
    REQUIRE(got.size() == 1);
    CHECK(got[0].title == "Worked on");
}

TEST_CASE("titles: time on the same page adds up across visits, whatever the unread count said") {
    Rig rig;
    useMode(rig, TrackingMode::Detailed);
    std::chrono::seconds clock{0};
    watchPage(rig, clock, "chrome.exe", "(3) Inbox - Mail - Google Chrome", 40);
    watchPage(rig, clock, "chrome.exe", "Docs - Google Chrome", 40);
    watchPage(rig, clock, "chrome.exe", "(9) Inbox - Mail - Google Chrome", 40);
    rig.controller.flushActivity();
    auto got = savedTitles(rig);
    REQUIRE(got.size() == 1);                         // 80 s on the inbox in total; the docs page never reached a minute
    CHECK(got[0].title == "Inbox - Mail");
    CHECK(got[0].visits == 2);
}

TEST_CASE("titles: a private window leaves no title and no browser name, and is not labelled from its title") {
    {
        Rig rig;
        useMode(rig, TrackingMode::Detailed);
        std::chrono::seconds clock{0};
        watchPage(rig, clock, "msedge.exe", "YouTube - [InPrivate] - Microsoft Edge", 180);
        rig.controller.flushActivity();
        CHECK(savedTitles(rig, "msedge").empty());
        CHECK(savedTitles(rig, "private window").empty());

        auto day = rig.controller.daySummary("2026-11-23");
        bool named = false, browser = false;
        for (const auto& a : day.topApps) {
            if (a.app == "private window") { named = true; CHECK(a.category == ActivityCategory::Neutral); }  // not "distraction"
            if (a.app == "msedge") browser = true;
        }
        CHECK(named);                                 // it still counts as time at the computer
        CHECK_FALSE(browser);                         // without saying which browser
    }
    {
        Rig rig;                                       // below the app-name level the name is not kept either
        useMode(rig, TrackingMode::Private);
        std::chrono::seconds clock{0};
        watchPage(rig, clock, "msedge.exe", "YouTube - [InPrivate] - Microsoft Edge", 180);
        for (const auto& a : rig.controller.daySummary("2026-11-23").topApps) CHECK(a.app.empty());
    }
}

TEST_CASE("titles: password managers are never recorded, and neither is an app you excluded, but their time still counts") {
    Rig rig;
    useMode(rig, TrackingMode::Detailed);
    rig.controller.setTitleSettings(30, {"Notepad.exe"});
    std::chrono::seconds clock{0};
    watchPage(rig, clock, "KeePass.exe", "Vault - KeePass", 180);          // built in: no setting needed
    watchPage(rig, clock, "notepad.exe", "secret plans.txt - Notepad", 180);   // the user's own list
    rig.controller.flushActivity();

    CHECK(TitleRepository(rig.db).forDay("2026-11-23").empty());
    int seconds = 0;
    for (const auto& a : rig.controller.daySummary("2026-11-23").topApps) {
        if (a.app == "keepass" || a.app == "notepad") seconds += a.seconds;
    }
    CHECK(seconds >= 340);                             // the time is still counted; only the titles are left out
}

TEST_CASE("titles: excluding an app forgets the titles already saved for it") {
    Rig rig;
    useMode(rig, TrackingMode::Detailed);
    std::chrono::seconds clock{0};
    watchPage(rig, clock, "chrome.exe", "Bank statement - Google Chrome", 120);
    watchPage(rig, clock, "code.exe", "main.cpp - focus - Visual Studio Code", 120);
    rig.controller.flushActivity();
    REQUIRE_FALSE(savedTitles(rig).empty());

    rig.controller.setTitleSettings(30, {"chrome"});
    CHECK(savedTitles(rig).empty());                                       // gone, on every day
    CHECK(rig.controller.titlesFor("2026-11-23", "chrome").empty());
    CHECK_FALSE(savedTitles(rig, "code").empty());                         // another app is untouched

    watchPage(rig, clock, "chrome.exe", "Bank statement - Google Chrome", 120);
    rig.controller.flushActivity();
    CHECK(savedTitles(rig).empty());                                       // and nothing new is recorded
}

TEST_CASE("titles: settings are clamped, tidied, and remembered across a restart") {
    Rig rig;
    rig.controller.setTitleSettings(0, {"Notepad.exe", "notepad", "  ", "KeePass", "a,b"});
    CHECK(rig.controller.titleSettings().retentionDays == 1);              // at least a day
    CHECK(rig.controller.titleSettings().excludedApps == std::vector<std::string>{"notepad", "keepass"});   // normalised, no repeats

    rig.controller.setTitleSettings(30, {"  Notepad.exe ", " keepass"});    // typed by hand, with spaces around the names
    CHECK(rig.controller.titleSettings().excludedApps == std::vector<std::string>{"notepad", "keepass"});

    rig.controller.setTitleSettings(9999, {});
    CHECK(rig.controller.titleSettings().retentionDays == 365);

    rig.controller.setTitleSettings(14, {"notepad"});
    SessionController reopened(rig.db, rig.source, Configuration::defaults());
    CHECK(reopened.titleSettings().retentionDays == 14);
    CHECK(reopened.titleSettings().excludedApps == std::vector<std::string>{"notepad"});
}

TEST_CASE("titles: by default titles are kept for 30 days") {
    Rig rig;
    CHECK(rig.controller.titleSettings().retentionDays == 30);
    CHECK(rig.controller.titleSettings().excludedApps.empty());
}

TEST_CASE("titles: old titles are deleted once a day, at any level, and a shorter period applies at the next save") {
    Rig rig;                                           // default level: Work, which keeps no titles at all
    TitleRepository titles(rig.db);
    TitleSlice old, recent, middling;
    old.day = "2026-09-01";      old.app = "chrome"; old.title = "ancient";  old.seconds = 60;
    middling.day = "2026-11-10"; middling.app = "chrome"; middling.title = "middling"; middling.seconds = 60;
    recent.day = "2026-11-20";   recent.app = "chrome"; recent.title = "recent"; recent.seconds = 60;
    titles.addTitles({old, middling, recent});

    std::chrono::seconds clock{0};
    trackFor(rig, 9 * 60, 2, clock);                   // the first save of the day applies the 30 day retention
    CHECK(titles.forDay("2026-09-01").empty());
    CHECK(titles.forDay("2026-11-10").size() == 1);    // 13 days old: kept
    CHECK(titles.forDay("2026-11-20").size() == 1);

    rig.controller.setTitleSettings(7, {});
    trackFor(rig, 9 * 60 + 2, 2, clock);               // a shorter period does not wait for tomorrow
    CHECK(titles.forDay("2026-11-10").empty());
    CHECK(titles.forDay("2026-11-20").size() == 1);    // 3 days old: kept
}

TEST_CASE("titles: deleting a day's data deletes its titles too, saved or not yet saved") {
    Rig rig;
    useMode(rig, TrackingMode::Detailed);
    std::chrono::seconds clock{0};
    watchPage(rig, clock, "chrome.exe", "Private matter - Google Chrome", 600);
    REQUIRE_FALSE(rig.controller.titlesFor("2026-11-23", "chrome").empty());

    rig.controller.clearActivity("2026-11-23");
    CHECK(rig.controller.titlesFor("2026-11-23", "chrome").empty());
    CHECK(savedTitles(rig).empty());
    rig.controller.flushActivity();
    CHECK(savedTitles(rig).empty());                   // nothing that was buffered comes back
}

TEST_CASE("titles: the page list shows what is saved and what is still buffered, adding up to the same total") {
    Rig rig;
    useMode(rig, TrackingMode::Detailed);
    std::chrono::seconds clock{0};
    watchPage(rig, clock, "chrome.exe", "Long read - Google Chrome", 600);
    int before = 0;
    for (const auto& t : rig.controller.titlesFor("2026-11-23", "chrome")) before += t.seconds;
    rig.controller.flushActivity();
    int after = 0;
    for (const auto& t : savedTitles(rig)) after += t.seconds;
    CHECK(before == after);
    CHECK(after >= 590);
}

TEST_CASE("page labels: correcting one page fixes it in the page list and in the day's totals, and the next samples follow") {
    Rig rig;
    useMode(rig, TrackingMode::Detailed);
    std::chrono::seconds clock{0};
    watchPage(rig, clock, "chrome.exe", "How to use Claude - YouTube - Google Chrome", 120);   // "claude": guessed to be an AI tool
    watchPage(rig, clock, "chrome.exe", "Claude - Google Chrome", 120);                       // the real assistant
    auto before = rig.controller.daySummary("2026-11-23");
    REQUIRE(secondsIn(before, ActivityCategory::AiAssistant) >= 230);
    CHECK(secondsIn(before, ActivityCategory::Focus) == 0);

    REQUIRE(rig.controller.setTitleCategory("Chrome.exe", "How to use Claude - YouTube", ActivityCategory::Focus, "2026-11-23"));

    auto after = rig.controller.daySummary("2026-11-23");
    CHECK(secondsIn(after, ActivityCategory::Focus) >= 110);                // the lecture moved to Focus...
    CHECK(secondsIn(after, ActivityCategory::Focus) <= 125);
    CHECK(secondsIn(after, ActivityCategory::AiAssistant) >= 110);         // ...the real assistant stayed
    int total = 0, totalBefore = 0;
    for (std::size_t c = 0; c < kActivityCategoryCount; ++c) { total += static_cast<int>(after.secondsByCategory[c]); totalBefore += static_cast<int>(before.secondsByCategory[c]); }
    CHECK(total == totalBefore);                                            // nothing lost, nothing invented

    bool relabelled = false;
    for (const auto& t : rig.controller.titlesFor("2026-11-23", "chrome")) {
        if (t.title == "How to use Claude - YouTube") { relabelled = true; CHECK(t.category == ActivityCategory::Focus); }
        if (t.title == "Claude") CHECK(t.category == ActivityCategory::AiAssistant);
    }
    CHECK(relabelled);

    watchPage(rig, clock, "chrome.exe", "How to use Claude - YouTube - Google Chrome", 120);   // and from now on
    CHECK(secondsIn(rig.controller.daySummary("2026-11-23"), ActivityCategory::Focus) >= 225);
}

TEST_CASE("page labels: a correction is remembered across a restart, and can be taken back") {
    Rig rig;
    useMode(rig, TrackingMode::Detailed);
    REQUIRE(rig.controller.setTitleCategory("chrome", "Lecture 3 - YouTube", ActivityCategory::Focus, "2026-11-23"));
    REQUIRE(rig.controller.titleRules().size() == 1);

    SessionController reopened(rig.db, rig.source, Configuration::defaults());
    REQUIRE(reopened.titleRules().size() == 1);
    CHECK(reopened.titleRules()[0].title == "Lecture 3 - YouTube");
    CHECK(reopened.titleRules()[0].category == ActivityCategory::Focus);

    rig.controller.clearTitleCategory("chrome", "Lecture 3 - YouTube");
    CHECK(rig.controller.titleRules().empty());
    SessionController again(rig.db, rig.source, Configuration::defaults());
    CHECK(again.titleRules().empty());
}

TEST_CASE("page labels: taking a correction back changes future samples, not what was already recorded") {
    Rig rig;
    useMode(rig, TrackingMode::Detailed);
    std::chrono::seconds clock{0};
    rig.controller.setTitleCategory("chrome", "How to use Claude - YouTube", ActivityCategory::Focus, "2026-11-23");
    watchPage(rig, clock, "chrome.exe", "How to use Claude - YouTube - Google Chrome", 120);
    const int focusBefore = static_cast<int>(secondsIn(rig.controller.daySummary("2026-11-23"), ActivityCategory::Focus));
    REQUIRE(focusBefore >= 110);

    rig.controller.clearTitleCategory("chrome", "How to use Claude - YouTube");
    watchPage(rig, clock, "chrome.exe", "How to use Claude - YouTube - Google Chrome", 120);
    auto day = rig.controller.daySummary("2026-11-23");
    CHECK(secondsIn(day, ActivityCategory::Focus) >= focusBefore);         // history keeps its label
    CHECK(secondsIn(day, ActivityCategory::AiAssistant) >= 110);           // the guess is back for new time
}

TEST_CASE("page labels: nonsense corrections are refused and change nothing") {
    Rig rig;
    CHECK_FALSE(rig.controller.setTitleCategory("", "Docs", ActivityCategory::Focus, "2026-11-23"));
    CHECK_FALSE(rig.controller.setTitleCategory("chrome", "", ActivityCategory::Focus, "2026-11-23"));
    CHECK_FALSE(rig.controller.setTitleCategory("chrome", "Docs", ActivityCategory::Away, "2026-11-23"));
    CHECK(rig.controller.titleRules().empty());
}

TEST_CASE("page labels: correcting a page before it has qualified still labels it from then on") {
    Rig rig;
    useMode(rig, TrackingMode::Detailed);
    std::chrono::seconds clock{0};
    watchPage(rig, clock, "chrome.exe", "How to use Claude - YouTube - Google Chrome", 30);   // not a minute yet
    rig.controller.setTitleCategory("chrome", "How to use Claude - YouTube", ActivityCategory::Focus, "2026-11-23");
    watchPage(rig, clock, "chrome.exe", "How to use Claude - YouTube - Google Chrome", 60);
    rig.controller.flushActivity();
    auto got = savedTitles(rig);
    REQUIRE(got.size() == 1);
    CHECK(got[0].category == ActivityCategory::Focus);
    CHECK(got[0].seconds >= 80);                       // the 30 s before the correction count towards qualifying
}

// ---------------------------------------------------------------------------------- doom-scrolling

TEST_CASE("doom: a long stretch of scrolling a feed is found at the highest level") {
    Rig rig;
    useMode(rig, TrackingMode::Detailed);
    std::chrono::seconds clock{0};
    rig.source.window = ForegroundWindow{"chrome.exe", "Funny cats - YouTube - Google Chrome"};
    for (int i = 0; i < 12 * 12; ++i) {                 // twelve minutes, three scrolls every five seconds
        rig.source.counts = InputCounts{3, 0, 0};
        rig.controller.trackActivity(local(9 * 60 + (i * 5) / 60), t0 + clock);
        clock += 5s;
    }
    auto runs = rig.controller.doomScroll("2026-11-23");
    REQUIRE(runs.size() == 1);
    CHECK(runs[0].kind == DoomScrollKind::Scrolling);
    CHECK(runs[0].app == "chrome");
    CHECK(runs[0].category == ActivityCategory::Distraction);
    CHECK(runs[0].minutes >= 10);
}

TEST_CASE("doom: below the highest level scrolling is not counted, so none is found") {
    Rig rig;
    useMode(rig, TrackingMode::Work);
    std::chrono::seconds clock{0};
    rig.source.window = ForegroundWindow{"chrome.exe", "Funny cats - YouTube - Google Chrome"};
    for (int i = 0; i < 12 * 12; ++i) {
        rig.source.counts = InputCounts{3, 0, 0};
        rig.controller.trackActivity(local(9 * 60 + (i * 5) / 60), t0 + clock);
        clock += 5s;
    }
    CHECK(rig.controller.doomScroll("2026-11-23").empty());
}

TEST_CASE("doom: bouncing between pages is found even without scroll counts, and without keeping any title") {
    Rig rig;
    useMode(rig, TrackingMode::Work);
    std::chrono::seconds clock{0};
    for (int i = 0; i < 12 * 10; ++i) {                 // ten minutes, a different page every five seconds
        rig.source.window = ForegroundWindow{"chrome.exe", i % 2 == 0 ? "Page A - Google Chrome" : "Page B - Google Chrome"};
        rig.controller.trackActivity(local(9 * 60 + (i * 5) / 60), t0 + clock);
        clock += 5s;
    }
    auto runs = rig.controller.doomScroll("2026-11-23");
    REQUIRE(runs.size() == 1);
    CHECK(runs[0].kind == DoomScrollKind::TabHopping);
    rig.controller.flushActivity();
    CHECK(TitleRepository(rig.db).forDay("2026-11-23").empty());          // found from counts alone: no title was kept
}

// ---------------------------------------------------------------------------------- what a local model thinks of your pages

namespace {
// Everything the app does around a model, minus the thread: collect what to ask, ask, store what it said.
int review(Rig& rig, ScriptedModel& model, int max = 10) {
    const auto pages = rig.controller.pagesToReview("2026-11-23", model.name(), max);
    std::vector<SessionController::ReviewOutcome> outcomes;
    for (const auto& page : pages) outcomes.push_back({page, model.label(page, rig.controller.modelContext())});
    rig.controller.storeVerdicts("2026-11-23", model.name(), outcomes);
    return static_cast<int>(pages.size());
}

// A day with a few pages that each earned a place, at the highest level.
void pagesDay(Rig& rig, std::chrono::seconds& clock) {
    useMode(rig, TrackingMode::Detailed);
    watchPage(rig, clock, "chrome.exe", "How to use Claude - YouTube - Google Chrome", 300);   // guessed to be AI
    watchPage(rig, clock, "chrome.exe", "Medium page - Google Chrome", 180);
    watchPage(rig, clock, "chrome.exe", "Short page - Google Chrome", 90);                    // earned a place, not a review
    rig.controller.flushActivity();
}
}  // namespace

TEST_CASE("model review: pages are offered most time first, and only those worth asking about") {
    Rig rig;
    std::chrono::seconds clock{0};
    pagesDay(rig, clock);
    auto pages = rig.controller.pagesToReview("2026-11-23", "m1", 10);
    REQUIRE(pages.size() == 2);                         // the 90 second page is kept as a page but is not worth a question
    CHECK(pages[0].title == "How to use Claude - YouTube");
    CHECK(pages[1].title == "Medium page");
    CHECK(pages[0].app == "chrome");
    CHECK(pages[0].current == ActivityCategory::AiAssistant);   // what the built-in guess made of it
    CHECK(pages[0].minutes >= 4.8);
    CHECK(pages[0].minutes <= 5.1);
    CHECK(pages[0].activeShare > 0.5);                  // numbers about how it was used, not what was on it
    CHECK(pages[0].visits == 1);
}

TEST_CASE("model review: at most as many as asked for, and none when asked for none") {
    Rig rig;
    std::chrono::seconds clock{0};
    pagesDay(rig, clock);
    CHECK(rig.controller.pagesToReview("2026-11-23", "m1", 1).size() == 1);
    CHECK(rig.controller.pagesToReview("2026-11-23", "m1", 1)[0].title == "How to use Claude - YouTube");   // the biggest
    CHECK(rig.controller.pagesToReview("2026-11-23", "m1", 0).empty());
    CHECK(rig.controller.pagesToReview("2026-11-23", "m1", -4).empty());
}

TEST_CASE("model review: nothing to review below the highest level, because no pages are kept") {
    Rig rig;
    useMode(rig, TrackingMode::Work);
    std::chrono::seconds clock{0};
    watchPage(rig, clock, "chrome.exe", "Long read - Google Chrome", 600);
    rig.controller.flushActivity();
    CHECK(rig.controller.pagesToReview("2026-11-23", "m1", 10).empty());
}

TEST_CASE("model review: a page the user already labelled, or an app they excluded, is not asked about") {
    Rig rig;
    std::chrono::seconds clock{0};
    pagesDay(rig, clock);
    rig.controller.setTitleCategory("chrome", "Medium page", ActivityCategory::Focus, "2026-11-23");
    auto pages = rig.controller.pagesToReview("2026-11-23", "m1", 10);
    REQUIRE(pages.size() == 1);
    CHECK(pages[0].title == "How to use Claude - YouTube");

    rig.controller.setTitleSettings(30, {"chrome"});    // and an excluded app's pages are gone altogether
    CHECK(rig.controller.pagesToReview("2026-11-23", "m1", 10).empty());
}

TEST_CASE("model review: even a stale row of an excluded app is never offered to a model") {
    Rig rig;
    rig.controller.setTitleSettings(30, {"notepad"});            // excluded first, so nothing of it is recorded...
    TitleSlice stale;                                             // ...but suppose a row for it is there anyway
    stale.day = "2026-11-23"; stale.app = "notepad"; stale.title = "secret plans.txt"; stale.category = ActivityCategory::Neutral;
    stale.seconds = 600; stale.visits = 1;
    TitleRepository(rig.db).addTitles({stale});
    CHECK(rig.controller.pagesToReview("2026-11-23", "m1", 10).empty());

    TitleSlice allowed = stale;
    allowed.app = "wordpad"; allowed.title = "notes.txt";
    TitleRepository(rig.db).addTitles({allowed});
    auto pages = rig.controller.pagesToReview("2026-11-23", "m1", 10);
    REQUIRE(pages.size() == 1);                                   // a row for an app that is not excluded is offered, so the test is real
    CHECK(pages[0].app == "wordpad");
}

TEST_CASE("model review: the model is told who the person is, from their own description") {
    Rig rig;
    std::chrono::seconds clock{0};
    UserProfile profile;
    profile.role = "software engineering intern";
    profile.purpose = "Mostly coding. The browser is for docs.";
    rig.controller.setProfile(profile);
    pagesDay(rig, clock);
    ScriptedModel model;
    review(rig, model);
    CHECK(model.lastContext().role == "software engineering intern");
    CHECK(model.lastContext().purpose == "Mostly coding. The browser is for docs.");
}

TEST_CASE("model review: a confident disagreement becomes a suggestion, and nothing changes yet") {
    Rig rig;
    std::chrono::seconds clock{0};
    pagesDay(rig, clock);
    const auto before = rig.controller.daySummary("2026-11-23");
    ScriptedModel model;
    model.when("claude - youtube", ActivityCategory::Focus);          // a lecture, not an AI tool
    review(rig, model);

    auto pending = rig.controller.suggestionsFor("2026-11-23");
    REQUIRE(pending.size() == 1);
    CHECK(pending[0].title == "How to use Claude - YouTube");
    CHECK(pending[0].category == ActivityCategory::Focus);
    CHECK(pending[0].confidence == doctest::Approx(0.9));
    CHECK(pending[0].model == "scripted");
    CHECK(rig.controller.suggestionFor("chrome", "How to use Claude - YouTube").has_value());

    // the suggestion has changed nothing: no rule, and the day's totals are exactly as they were
    CHECK(rig.controller.titleRules().empty());
    const auto after = rig.controller.daySummary("2026-11-23");
    for (std::size_t c = 0; c < kActivityCategoryCount; ++c) CHECK(after.secondsByCategory[c] == before.secondsByCategory[c]);
}

TEST_CASE("model review: agreement, doubt and silence are remembered, but not shown") {
    Rig rig;
    std::chrono::seconds clock{0};
    pagesDay(rig, clock);
    ScriptedModel model;
    model.when("claude - youtube", ActivityCategory::AiAssistant);    // agrees with the current label
    // "Medium page": the model says nothing at all
    review(rig, model);

    CHECK(rig.controller.suggestionsFor("2026-11-23").empty());
    TitleSuggestionRepository repo(rig.db);
    CHECK(repo.find("chrome", "How to use Claude - YouTube")->status == SuggestionStatus::Agreed);
    CHECK(repo.find("chrome", "Medium page")->status == SuggestionStatus::Unsure);
}

TEST_CASE("model review: 'medium' is sure enough, 'low' is not, and 'away' is not a page label") {
    Rig rig;
    std::chrono::seconds clock{0};
    pagesDay(rig, clock);
    TitleSuggestionRepository repo(rig.db);

    ScriptedModel medium;
    medium.when("claude - youtube", ActivityCategory::Focus, kConfidenceMedium).when("medium page", ActivityCategory::Distraction, kConfidenceLow);
    review(rig, medium);
    CHECK(repo.find("chrome", "How to use Claude - YouTube")->status == SuggestionStatus::Pending);   // 0.6 is enough
    CHECK(repo.find("chrome", "Medium page")->status == SuggestionStatus::Unsure);                      // 0.3 is not

    Rig other;
    std::chrono::seconds clock2{0};
    pagesDay(other, clock2);
    ScriptedModel away;
    away.when("medium page", ActivityCategory::Away);
    review(other, away);
    CHECK(TitleSuggestionRepository(other.db).find("chrome", "Medium page")->status == SuggestionStatus::Unsure);
}

TEST_CASE("model review: a page is not asked about twice by the same model") {
    Rig rig;
    std::chrono::seconds clock{0};
    pagesDay(rig, clock);
    ScriptedModel model;
    model.when("claude - youtube", ActivityCategory::Focus);
    CHECK(review(rig, model) == 2);
    const int asked = model.calls();
    CHECK(review(rig, model) == 0);                     // pending, and unsure: both remembered
    CHECK(model.calls() == asked);
}

TEST_CASE("model review: a different model is asked again where the first was unsure, but not about pending or answered pages") {
    Rig rig;
    std::chrono::seconds clock{0};
    pagesDay(rig, clock);
    ScriptedModel first("model-1");
    first.when("claude - youtube", ActivityCategory::Focus);          // a suggestion; "Medium page" stays unsure
    review(rig, first);

    ScriptedModel second("model-2");
    second.when("medium page", ActivityCategory::Distraction);
    CHECK(review(rig, second) == 1);                    // only the page the first one could not tell
    CHECK(second.seen()[0].title == "Medium page");
    CHECK(TitleSuggestionRepository(rig.db).find("chrome", "Medium page")->status == SuggestionStatus::Pending);
    CHECK(TitleSuggestionRepository(rig.db).find("chrome", "Medium page")->model == "model-2");
}

TEST_CASE("model review: dismissing is final, whatever model comes next") {
    Rig rig;
    std::chrono::seconds clock{0};
    pagesDay(rig, clock);
    ScriptedModel first("model-1");
    first.when("claude - youtube", ActivityCategory::Focus);
    review(rig, first);

    CHECK(rig.controller.dismissSuggestion("chrome", "How to use Claude - YouTube"));
    CHECK(rig.controller.suggestionsFor("2026-11-23").empty());
    CHECK_FALSE(rig.controller.dismissSuggestion("chrome", "How to use Claude - YouTube"));   // already answered

    ScriptedModel second("model-2");
    second.when("claude - youtube", ActivityCategory::Distraction);
    review(rig, second);
    CHECK(TitleSuggestionRepository(rig.db).find("chrome", "How to use Claude - YouTube")->status == SuggestionStatus::Dismissed);
    CHECK(rig.controller.suggestionsFor("2026-11-23").empty());
    CHECK(rig.controller.titleRules().empty());          // and dismissing made no rule
}

TEST_CASE("model review: accepting is exactly what choosing that label yourself does") {
    Rig rig;
    std::chrono::seconds clock{0};
    pagesDay(rig, clock);
    ScriptedModel model;
    model.when("claude - youtube", ActivityCategory::Focus);
    review(rig, model);
    const auto before = rig.controller.daySummary("2026-11-23");
    REQUIRE(secondsIn(before, ActivityCategory::AiAssistant) >= 290);

    CHECK(rig.controller.acceptSuggestion("chrome", "How to use Claude - YouTube", "2026-11-23"));

    const auto after = rig.controller.daySummary("2026-11-23");
    CHECK(secondsIn(after, ActivityCategory::Focus) >= 290);              // its time moved in the day's totals...
    CHECK(secondsIn(after, ActivityCategory::AiAssistant) <= 10);
    REQUIRE(rig.controller.titleRules().size() == 1);                    // ...it is a rule from now on...
    CHECK(rig.controller.titleRules()[0].category == ActivityCategory::Focus);
    CHECK(TitleSuggestionRepository(rig.db).find("chrome", "How to use Claude - YouTube")->status == SuggestionStatus::Accepted);
    CHECK(rig.controller.suggestionsFor("2026-11-23").empty());          // ...and it is no longer waiting
    CHECK_FALSE(rig.controller.acceptSuggestion("chrome", "How to use Claude - YouTube", "2026-11-23"));   // once only
    CHECK_FALSE(rig.controller.acceptSuggestion("chrome", "No such page", "2026-11-23"));
}

TEST_CASE("model review: choosing a label yourself settles a waiting suggestion") {
    for (auto [mine, expected] : {std::pair{ActivityCategory::Focus, SuggestionStatus::Accepted},
                                  std::pair{ActivityCategory::Distraction, SuggestionStatus::Dismissed}}) {
        Rig rig;
        std::chrono::seconds clock{0};
        pagesDay(rig, clock);
        ScriptedModel model;
        model.when("claude - youtube", ActivityCategory::Focus);
        review(rig, model);
        rig.controller.setTitleCategory("chrome", "How to use Claude - YouTube", mine, "2026-11-23");
        CHECK(TitleSuggestionRepository(rig.db).find("chrome", "How to use Claude - YouTube")->status == expected);
        CHECK(rig.controller.suggestionsFor("2026-11-23").empty());
    }
}

TEST_CASE("model review: a page the user labelled while the model was thinking gets no suggestion") {
    Rig rig;
    std::chrono::seconds clock{0};
    pagesDay(rig, clock);
    ScriptedModel model;
    model.when("claude - youtube", ActivityCategory::Focus);
    const auto pages = rig.controller.pagesToReview("2026-11-23", model.name(), 10);
    std::vector<SessionController::ReviewOutcome> outcomes;
    for (const auto& p : pages) outcomes.push_back({p, model.label(p, {})});

    rig.controller.setTitleCategory("chrome", "How to use Claude - YouTube", ActivityCategory::Neutral, "2026-11-23");   // meanwhile
    rig.controller.storeVerdicts("2026-11-23", model.name(), outcomes);
    CHECK(rig.controller.suggestionsFor("2026-11-23").empty());
}

TEST_CASE("model review: a late verdict never overwrites an answer, or a suggestion still waiting") {
    Rig rig;
    std::chrono::seconds clock{0};
    pagesDay(rig, clock);
    ScriptedModel model;
    model.when("claude - youtube", ActivityCategory::Focus);
    review(rig, model);
    PageFacts p;
    p.app = "chrome"; p.title = "How to use Claude - YouTube"; p.current = ActivityCategory::AiAssistant;
    rig.controller.storeVerdicts("2026-11-23", "other-model", {{p, LabelVerdict{ActivityCategory::Distraction, 0.9}}});
    auto waiting = rig.controller.suggestionFor("chrome", "How to use Claude - YouTube");
    REQUIRE(waiting.has_value());
    CHECK(waiting->category == ActivityCategory::Focus);                  // still the first suggestion
    CHECK(waiting->model == "scripted");

    rig.controller.dismissSuggestion("chrome", "How to use Claude - YouTube");
    rig.controller.storeVerdicts("2026-11-23", "other-model", {{p, LabelVerdict{ActivityCategory::Distraction, 0.9}}});
    CHECK(TitleSuggestionRepository(rig.db).find("chrome", "How to use Claude - YouTube")->status == SuggestionStatus::Dismissed);
}

TEST_CASE("model review: a suggestion is gone when its day is deleted, its app excluded, or the retention period passes") {
    {
        Rig rig;
        std::chrono::seconds clock{0};
        pagesDay(rig, clock);
        ScriptedModel model;
        model.when("claude - youtube", ActivityCategory::Focus);
        review(rig, model);
        REQUIRE_FALSE(rig.controller.suggestionsFor("2026-11-23").empty());
        rig.controller.clearActivity("2026-11-23");
        CHECK_FALSE(TitleSuggestionRepository(rig.db).find("chrome", "How to use Claude - YouTube").has_value());
    }
    {
        Rig rig;
        std::chrono::seconds clock{0};
        pagesDay(rig, clock);
        ScriptedModel model;
        model.when("claude - youtube", ActivityCategory::Focus);
        review(rig, model);
        rig.controller.setTitleSettings(30, {"chrome"});
        CHECK_FALSE(TitleSuggestionRepository(rig.db).find("chrome", "How to use Claude - YouTube").has_value());
    }
    {
        Rig rig;
        TitleSuggestion old;
        old.app = "chrome"; old.title = "ancient"; old.day = "2026-09-01"; old.model = "m"; old.status = SuggestionStatus::Agreed; old.createdAt = 1;
        TitleSuggestionRepository(rig.db).put(old);
        std::chrono::seconds clock{0};
        trackFor(rig, 9 * 60, 2, clock);                // the first save of the day applies the retention period
        CHECK_FALSE(TitleSuggestionRepository(rig.db).find("chrome", "ancient").has_value());
    }
}

TEST_CASE("model review: with no model nothing is asked and nothing is suggested") {
    Rig rig;
    std::chrono::seconds clock{0};
    pagesDay(rig, clock);
    NullModel none;
    CHECK_FALSE(none.ready());
    CHECK(rig.controller.suggestionsFor("2026-11-23").empty());          // pages exist, but nobody has looked at them
    CHECK_FALSE(rig.controller.pagesToReview("2026-11-23", none.name(), 10).empty());   // they are waiting for a model, not lost
}
