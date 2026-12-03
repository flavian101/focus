#pragma once
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "core/ActivitySource.h"
#include "core/CheckIn.h"
#include "core/ActivityTracker.h"
#include "core/AiAssessment.h"
#include "core/DoomScroll.h"
#include "core/LocalModel.h"
#include "core/ModelSettings.h"
#include "core/Suggestion.h"
#include "core/TitleTracker.h"
#include "core/Configuration.h"
#include "core/DaySummary.h"
#include "core/DayPlan.h"
#include "core/Task.h"
#include "core/Tracking.h"
#include "core/Wellness.h"
#include "core/Scheduler.h"
#include "core/SessionManager.h"
#include "core/Statistics.h"
#include "services/ActivityClassifier.h"
#include "services/TitleNormalizer.h"
#include "storage/Database.h"

namespace focus {

struct Notification {
    std::string title;
    std::string body;
};

// The outcome of a plan edit: either it worked, or `message` says why not, in words for the user.
struct TaskResult {
    bool ok = false;
    std::string message;
    std::int64_t id = 0;  // the task that was created or changed
};

struct MealView {
    std::string id;
    std::string name;
    int startMinute = 0;
    int endMinute   = 0;
    MealState state = MealState::Upcoming;
};

struct WellnessSnapshot {
    int glasses  = 0;
    int goal     = 8;
    int expected = 0;  // where you should be by now to be on pace
    int dayStartMinute = 0;
    int dayEndMinute   = 0;
    std::vector<MealView> meals;
};

enum class Phase {
    Idle,      // nothing running
    Focusing,
    Paused,
    CheckIn,   // the session is over and saved; waiting for the "how was that?" check-in
};

// Everything a screen needs to draw itself, as plain values. A UI polls this about once a second.
struct ControllerSnapshot {
    Phase phase = Phase::Idle;
    std::string goal;
    std::string approach;
    std::int64_t plannedSeconds   = 0;
    std::int64_t remainingSeconds = 0;
    double progress               = 0.0;  // 0..1 of the planned time used
    std::array<std::int64_t, kActivityCategoryCount> secondsByCategory{};
    int aiUsed = 0;
    std::optional<int> aiBudget;
    AiMode aiMode = AiMode::Assisted;  // what was planned for AI in this session
    // True when there is an AI visit you have not said anything about yet ("did that help?"). Optional to answer.
    bool aiRatingPending = false;
    bool present = true;  // false while away from the keyboard
    std::optional<SessionSummary> lastFinished;  // set once a session has ended, until the next start
};

// Orchestrates one session at a time: contract -> sampling -> reminders -> saving -> check-in.
// UI code calls the commands below and draws snapshot(); it never touches SessionManager,
// Scheduler or the database directly. Like the classes under it, it is handed "now".
class SessionController {
public:
    using Clock    = SessionManager::Clock;
    using NotifyFn = std::function<void(const Notification&)>;

    SessionController(Database& db, ActivitySource& source, Configuration config, NotifyFn notify = {});

    // `before` carries mood/energy/tag/note; kind, timestamp and session link are filled in here.
    // Returns false if a session is already running, the plan is invalid, or mood/energy are out of range.
    bool start(SessionPlan plan, CheckIn before, Clock::time_point now);
    void pause(Clock::time_point now);
    void resume(Clock::time_point now);
    void abandon(Clock::time_point now);
    void logAiUse(Clock::time_point now);  // for AI you use where we cannot see it (inside the editor, ...)

    // "Did that AI visit help?" Answers the latest visit, while the session runs or during its check-in.
    // Optional on purpose: an unanswered question leaves the visit unrated, which means unknown, never bad.
    // Returns false if there is nothing to rate right now.
    bool rateLastAiVisit(AiRating rating);

    // Call about once a second. Samples what the user is doing, fires reminders, ends the session on time.
    void tick(Clock::time_point now);

    // The session itself is saved the moment it ends; this adds the closing check-in.
    void submitAfterCheckIn(CheckIn after);
    void skipAfterCheckIn();

    // ---- the day plan. `day` is the caller's local date as "YYYY-MM-DD". ----------------
    TaskResult addTask(const std::string& day, std::string title, Priority priority, int estimateMinutes);
    TaskResult setTaskPriority(std::int64_t id, Priority priority);
    TaskResult setTaskAiMode(std::int64_t id, AiMode mode);  // what you plan for AI on this task
    void setTaskStatus(std::int64_t id, TaskStatus status);
    // Moves unfinished tasks from earlier days onto `today`. If that would break the must-do
    // limit, the extra ones come over as "Should". Returns how many tasks moved.
    int carryOverUnfinished(const std::string& today);
    int unfinishedBefore(const std::string& day);  // how many tasks carryOverUnfinished would move
    std::vector<Task> tasksFor(const std::string& day);
    std::optional<Task> task(std::int64_t id);
    PlanSummary planFor(const std::string& day);

    // ---- water and meals: all day, with or without a session. `local` is the caller's clock. ----
    void logWater(const LocalTime& local);
    bool undoWater(const LocalTime& local);
    void setMeal(const LocalTime& local, const std::string& mealId, std::optional<MealStatus> status);  // nullopt = clear
    void setWaterGoal(int glasses);  // saved between runs
    WellnessSnapshot wellness(const LocalTime& local);
    // Call about once a second. It looks at most every 30 seconds, and shows reminders through the
    // notify callback only while the user is at the keyboard.
    void tickWellness(const LocalTime& local, Clock::time_point now);

    // ---- all-day activity: category and app name per minute, with or without a session ----------
    // Call about once a second. It samples every few seconds and saves finished minutes every minute.
    void trackActivity(const LocalTime& local, Clock::time_point now);
    void flushActivity();  // save everything still buffered: call when the app quits
    bool trackingEnabled() const { return trackingEnabled_; }  // the master pause switch

    // How much detail is kept right now: the pause switch wins (Off), otherwise the policy decides by the clock.
    TrackingMode currentTrackingMode(const LocalTime& local) const;
    const TrackingPolicy& trackingPolicy() const { return policy_; }
    bool setTrackingPolicy(const TrackingPolicy& policy);  // false (and unchanged) if it does not make sense; saved otherwise

    // Free text about the user, kept on this computer. Gives later features context.
    const UserProfile& profile() const { return profile_; }
    void setProfile(UserProfile profile);

    // "This app is <category>". Applies from now on and re-labels today's recorded time.
    // `appName` may be "Code.exe" or "code". Setting a category of Away is ignored.
    void setAppCategory(const std::string& appName, ActivityCategory category, const std::string& day);
    void clearAppCategory(const std::string& appName);
    const std::map<std::string, ActivityCategory>& appRules() const { return appRules_; }
    void setTrackingEnabled(bool enabled);  // saved; pausing does not credit the time it was off
    DaySummary daySummary(const std::string& day);  // what is saved plus what is still buffered
    void clearActivity(const std::string& day);     // also forgets the day's window titles

    // ---- window titles (kept only at the highest tracking level) ------------------------------------
    // How long saved titles are kept, and apps whose titles are never recorded (on top of password managers, which are
    // always excluded). Retention is clamped to 1..365 days. Adding an app also forgets the titles already saved for it.
    const TitleSettings& titleSettings() const { return titleSettings_; }
    void setTitleSettings(int retentionDays, const std::vector<std::string>& excludedApps);

    // The titles that earned a place for one app on one day, most time first: what is saved plus what is still buffered.
    std::vector<TitleSlice> titlesFor(const std::string& day, const std::string& app);

    // "This exact page is <category>": remembered for the future, and today's recorded time for that page moves with it
    // (in the page list AND in the day's totals). Returns false for an empty app or title, or for Away.
    bool setTitleCategory(const std::string& appName, const std::string& title, ActivityCategory category, const std::string& day);
    void clearTitleCategory(const std::string& appName, const std::string& title);  // from now on; history keeps its label
    const std::vector<TitleRule>& titleRules() const { return titleRules_; }

    // Stretches of the day that looked like doom-scrolling or tab-hopping (a signal to look at, not a verdict).
    std::vector<DoomScrollRun> doomScroll(const std::string& day);

    // ---- what a local model thinks of your pages -----------------------------------------------------------
    // The model only ever SUGGESTS a label; nothing changes until the user accepts one. The controller does not own a model
    // and never calls one, because a model can take seconds and the database must stay on one thread. The caller does:
    //   1. pagesToReview()    (here, reads the database)  -> pages worth asking about
    //   2. model.label(...)   (anywhere, e.g. a worker thread)
    //   3. storeVerdicts()    (here, writes the database)
    struct ReviewOutcome {
        PageFacts page;
        std::optional<LabelVerdict> verdict;  // nullopt = the model could not tell
    };

    // Pages seen on `day` that earned a place, have had at least two minutes, have no label chosen by the user, and that this
    // model has not looked at yet, most time first, at most `max`. (A model that is installed later is asked again about the
    // pages its predecessor was unsure about, but never about ones the user has answered.)
    std::vector<PageFacts> pagesToReview(const std::string& day, const std::string& modelName, int max);
    // Which model file to use and how to keep it (saved). The controller only stores this: src/llm turns it into a model.
    // Values are clamped, not rejected. Nothing is ever downloaded: the path is a file the user chose.
    const ModelSettings& modelSettings() const { return modelSettings_; }
    void setModelSettings(ModelSettings settings);
    // What the user has said about themselves, for the model's question.
    ModelContext modelContext() const { return ModelContext{profile_.role, profile_.purpose}; }
    // Remembers what the model said. A verdict becomes a pending suggestion only if the model is sure enough and disagrees with
    // the current label; otherwise it is remembered as "agreed" or "unsure" so the page is not asked about again. An answer the
    // user has already given, or a page they have since labelled themselves, is never overwritten.
    void storeVerdicts(const std::string& day, const std::string& modelName, const std::vector<ReviewOutcome>& outcomes);

    std::vector<TitleSuggestion> suggestionsFor(const std::string& day);  // waiting for an answer, most sure first
    std::optional<TitleSuggestion> suggestionFor(const std::string& app, const std::string& title);  // only if still pending
    // Takes the suggestion: exactly the same as the user choosing that label for the page themselves (it becomes a rule, and the
    // page's time moves in the day's totals). False if there is no pending suggestion for that page.
    bool acceptSuggestion(const std::string& app, const std::string& title, const std::string& day);
    // "No thanks": never suggested again. False if there is no pending suggestion for that page.
    bool dismissSuggestion(const std::string& app, const std::string& title);

    ControllerSnapshot snapshot(Clock::time_point now) const;
    StatsReport stats(int days);
    // How your AI use looks over the last `days`: planned versus actual, how long you wait before asking, and how
    // often it helped. Sessions from before visits were logged are counted separately and never guessed at.
    AiReport aiReport(int days);
    std::vector<SessionSummary> recentSessions(int limit);

    const Configuration& config() const { return config_; }
    PlanRules planRules() const;

private:
    void onSessionEvent(const SessionEvent& event);
    void loadTrackingSettings();
    void updateInputCounting(bool wanted);  // tells the source to start or stop counting scrolls, keys and clicks
    void sampleActivity(Clock::time_point now);
    void persistIfFinished();
    void notify(std::string title, std::string body) const;

    Database& db_;
    ActivitySource& source_;
    Configuration config_;
    NotifyFn notify_;

    TrackingPolicy policy_;
    UserProfile profile_;
    ModelSettings modelSettings_;
    std::map<std::string, ActivityCategory> appRules_;

    std::vector<ActivityBucket> bucketsFor(const std::string& day);  // saved plus still buffered
    void saveTitles(const std::vector<TitleSlice>& slices);
    void purgeOldTitles(const std::string& today);
    bool titlesExcluded(const std::string& app) const;
    void stopTitles();  // save what is buffered and stop measuring titles (mode dropped, tracking paused)

    ActivityTracker tracker_;
    TitleTracker titles_;
    TitleSettings titleSettings_;
    std::vector<TitleRule> titleRules_;
    bool titlesLive_ = false;      // titles_ has been fed since it was last stopped
    std::string lastPurgeDay_;     // the day retention was last applied, so it runs once a day
    bool trackingEnabled_ = true;
    bool lastSessionRatingPending_ = false;  // the session that just ended has a last AI visit nobody has rated yet
    bool inputCounting_   = false;  // whether the source has been asked to count input events
    bool haveForegroundKey_ = false;
    std::size_t foregroundKey_ = 0;  // hash of the last foreground window, only to notice a change; never stored, never logged
    bool ambientSampled_  = false;
    Clock::time_point lastAmbient_{};
    Clock::time_point lastFlush_{};

    WellnessEngine wellness_;
    bool wellnessChecked_ = false;
    Clock::time_point lastWellnessCheck_{};

    ActivityClassifier classifier_;
    SessionManager session_;
    Scheduler scheduler_;

    CheckIn before_;
    bool present_            = true;
    bool finishedUnsaved_    = false;  // set by the session event, handled right after the call returns
    bool awaitingCheckIn_    = false;
    std::int64_t lastSessionId_ = 0;
    std::optional<SessionSummary> lastFinished_;
    Clock::time_point lastSampleAt_{};
    Clock::time_point eventNow_{};  // the "now" of the command being executed, for event handlers
};

}  // namespace focus
