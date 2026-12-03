#pragma once
#include <QObject>
#include <QDateTime>
#include <QString>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>
#include <atomic>
#include <chrono>
#include <future>
#include <memory>
#include <string>

#include "controller/SessionController.h"
#include "core/ActivitySource.h"
#include "core/LocalModel.h"
#include "core/ModelSettings.h"
#include "storage/Database.h"

// The only bridge between QML and C++. QML reads properties and calls the Q_INVOKABLE methods;
// everything that matters (sessions, AI counting, saving) happens in focus::SessionController.
class FocusBackend : public QObject {
    Q_OBJECT

    // --- live session, refreshed about once a second ---------------------------------------
    Q_PROPERTY(QString phase READ phase NOTIFY changed)                // idle | focusing | paused | checkin
    Q_PROPERTY(QString goal READ goal NOTIFY changed)
    Q_PROPERTY(QString approach READ approach NOTIFY changed)
    Q_PROPERTY(QString remainingText READ remainingText NOTIFY changed)  // "24:31"
    Q_PROPERTY(double progress READ progress NOTIFY changed)             // 0..1
    Q_PROPERTY(int aiUsed READ aiUsed NOTIFY changed)
    Q_PROPERTY(int aiBudget READ aiBudget NOTIFY changed)                // -1 = no limit
    Q_PROPERTY(QString aiMode READ aiMode NOTIFY changed)                // solo | assisted | throughout: what was planned
    Q_PROPERTY(bool aiRatingPending READ aiRatingPending NOTIFY changed) // an AI visit nobody has said "did that help?" about
    Q_PROPERTY(bool present READ present NOTIFY changed)
    Q_PROPERTY(QVariantList categories READ categories NOTIFY changed)   // [{key,label,seconds}]
    Q_PROPERTY(QVariantMap summary READ summary NOTIFY changed)          // the session that just ended

    // --- history, refreshed when a session ends -------------------------------------------
    Q_PROPERTY(QVariantMap stats READ stats NOTIFY statsChanged)
    Q_PROPERTY(QVariantList week READ week NOTIFY statsChanged)          // [{label,minutes,today}]
    Q_PROPERTY(QVariantList recent READ recent NOTIFY statsChanged)      // [{goal,when,minutes,outcome,aiVisits}]

    // --- the day plan -------------------------------------------------------------------
    Q_PROPERTY(QString today READ today NOTIFY tasksChanged)             // "YYYY-MM-DD", local
    Q_PROPERTY(QVariantList tasks READ tasks NOTIFY tasksChanged)        // today's tasks, most important first
    Q_PROPERTY(QVariantMap plan READ plan NOTIFY tasksChanged)           // totals for today's plan
    Q_PROPERTY(int carryOverCount READ carryOverCount NOTIFY tasksChanged)  // unfinished tasks from earlier days

    // --- water and meals ----------------------------------------------------------------
    Q_PROPERTY(QVariantMap wellness READ wellness NOTIFY wellnessChanged)  // glasses, goal, pace, meals[]

    // --- all-day activity ----------------------------------------------------------------
    Q_PROPERTY(QVariantMap activityDay READ activityDay NOTIFY activityChanged)   // totals, engagement, hours[], apps[]
    Q_PROPERTY(bool trackingEnabled READ trackingEnabled NOTIFY activityChanged)

    // --- tracking modes and the profile -------------------------------------------------
    Q_PROPERTY(QString trackingMode READ trackingMode NOTIFY trackingChanged)     // detailed | work | private | off, right now
    Q_PROPERTY(QVariantMap trackingPolicy READ trackingPolicy NOTIFY trackingChanged)
    Q_PROPERTY(QVariantMap profile READ profile NOTIFY trackingChanged)           // role, purpose

    // --- appearance (saved between runs) ------------------------------------------------------
    Q_PROPERTY(bool darkMode READ darkMode WRITE setDarkMode NOTIFY appearanceChanged)
    Q_PROPERTY(QString accent READ accent WRITE setAccent NOTIFY appearanceChanged)
    Q_PROPERTY(QString modelStatus READ modelStatus NOTIFY activityChanged)  // "No local model", "Using <name>", or why it cannot run
    Q_PROPERTY(QVariantMap modelSettings READ modelSettings NOTIFY activityChanged)  // path, keepLoaded, idleMinutes, gpuLayers, llamaBuiltIn

public:
    // persistSettings=false keeps tests from writing the user's settings file.
    FocusBackend(const std::string& dbPath, std::unique_ptr<focus::ActivitySource> source,
                 bool persistSettings = true, QObject* parent = nullptr);
    ~FocusBackend() override;  // cancels and waits for a model that is still thinking, so it never outlives what it uses

    // The local model that suggests labels for pages. None (the default) means nothing is ever asked or suggested. Waits for a
    // question in progress first. The backend asks in the background, never during a focus session, and only ever stores
    // SUGGESTIONS: nothing changes until the user accepts one.
    void setLocalModel(std::unique_ptr<focus::LocalModel> model);

    QString modelStatus() const;
    QVariantMap modelSettings() const;

    // Builds the model the saved settings describe (none by default) and installs it. Call once at start-up, after the backend
    // exists; the model file is only read from disk when the first question is asked, never here.
    void applyModelSettings();
    QString phase() const;
    QString goal() const;
    QString approach() const;
    QString remainingText() const;
    double progress() const;
    int aiUsed() const;
    int aiBudget() const;
    QString aiMode() const;
    bool aiRatingPending() const;
    bool present() const;
    QVariantList categories() const;
    QVariantMap summary() const;
    QVariantMap stats() const { return stats_; }
    QVariantList week() const { return week_; }
    QVariantList recent() const { return recent_; }

    QString trackingMode() const { return trackingMode_; }
    QVariantMap trackingPolicy() const { return trackingPolicy_; }
    QVariantMap profile() const { return profile_; }
    QVariantMap activityDay() const { return activityDay_; }
    bool trackingEnabled() const { return controller_->trackingEnabled(); }
    QVariantMap wellness() const { return wellness_; }
    QString today() const { return today_; }
    QVariantList tasks() const { return tasks_; }
    QVariantMap plan() const { return plan_; }
    int carryOverCount() const { return carryOver_; }

    bool darkMode() const { return darkMode_; }
    QString accent() const { return accent_; }
    void setDarkMode(bool dark);
    void setAccent(const QString& color);

    // taskId 0 = not linked to a planned task. aiMode is "solo", "assisted" or "throughout" (anything else means
    // assisted); aiBudget only applies to "assisted".
    Q_INVOKABLE bool startSession(const QString& goal, const QString& approach, int minutes, int aiBudget,
                                  const QString& aiMode, int mood, int energy, const QString& tag, int taskId = 0);
    Q_INVOKABLE void pause();
    Q_INVOKABLE void resume();
    Q_INVOKABLE void abandon();
    Q_INVOKABLE void logAiUse();
    // "Did that AI visit help?" answer is "helped", "partly" or "no". Optional; false if there is nothing to rate.
    Q_INVOKABLE bool rateLastAiVisit(const QString& rating);
    Q_INVOKABLE void submitCheckIn(int mood, int energy, const QString& tag);
    Q_INVOKABLE void skipCheckIn();
    Q_INVOKABLE void refreshStats();

    // Plan commands. The ones that can be refused return the reason as text ("" = it worked).
    Q_INVOKABLE QString addTask(const QString& title, int priority, int minutes);
    Q_INVOKABLE QString cyclePriority(int taskId);
    Q_INVOKABLE void cycleTaskAiMode(int taskId);  // solo -> assisted -> throughout -> solo
    Q_INVOKABLE void setTaskDone(int taskId, bool done);
    Q_INVOKABLE void dropTask(int taskId);
    Q_INVOKABLE void restoreTask(int taskId);
    Q_INVOKABLE int carryOver();
    Q_INVOKABLE void refreshTasks();

    // Water and meals. setMeal's status is "ate", "skipped" or "clear".
    Q_INVOKABLE void logWater();
    Q_INVOKABLE void undoWater();
    Q_INVOKABLE void setWaterGoal(int glasses);
    Q_INVOKABLE void setMeal(const QString& mealId, const QString& status);
    Q_INVOKABLE void refreshWellness();

    // modes are "work", "private" or "off"; daysMask has bit 0 = Monday ... bit 6 = Sunday. Returns false if it does not make sense.
    Q_INVOKABLE bool setTrackingPolicy(const QString& workMode, const QString& otherMode, int daysMask, int startMinute, int endMinute);
    Q_INVOKABLE void setProfile(const QString& role, const QString& purpose);
    // Saves the model file and how to keep it, and installs it. Nothing happens if nothing changed (a model that is loaded stays
    // loaded). Waits for a question in progress, like setLocalModel. idleMinutes: free the model after this long unused;
    // gpuLayers: 0 = CPU and RAM, 999 = as much as fits in VRAM (needs a llama.cpp built with a GPU backend).
    Q_INVOKABLE void setModelSettings(const QString& path, bool keepLoaded, int idleMinutes, int gpuLayers);
    // Opens the system file dialog for a .gguf file; "" if cancelled.
    Q_INVOKABLE QString chooseModelFile();
    // "This app is <category>": category is "focus", "neutral", "distraction" or "ai"; "" resets the correction.
    Q_INVOKABLE void setAppCategory(const QString& app, const QString& category);

    // ---- window titles (kept only at the highest tracking level) ---------------------------
    // The pages of one app today that earned a place (a minute of time), most time first: title, minutes, category, visits,
    // and "corrected" (the category the user chose for it, or empty).
    Q_INVOKABLE QVariantList titlesFor(const QString& app);
    // "This exact page is <category>"; an empty category takes the correction back (from now on).
    Q_INVOKABLE void setTitleCategory(const QString& app, const QString& title, const QString& category);
    // How long saved titles are kept, and apps whose titles are never recorded ("notepad, whatsapp").
    Q_INVOKABLE void setTitleSettings(int retentionDays, const QString& excludedApps);

    // ---- suggestions from the local model ----------------------------------------------------
    Q_INVOKABLE bool acceptSuggestion(const QString& app, const QString& title);   // same as choosing that label yourself
    Q_INVOKABLE bool dismissSuggestion(const QString& app, const QString& title);  // never suggested again
    // Asks the model about the waiting pages now and waits for the answer (normally this happens in the background).
    Q_INVOKABLE void reviewPagesNow();
    Q_INVOKABLE void refreshTracking();

    Q_INVOKABLE void setTrackingEnabled(bool enabled);
    Q_INVOKABLE void clearTodayActivity();
    Q_INVOKABLE void refreshActivity();

    // Called when the app quits: a running session is ended and saved rather than lost.
    void shutdown();

    focus::Database& database() { return db_; }
    void advanceClockForTesting(int seconds);  // shifts "now" so a test can skip minutes in milliseconds
    void tickNow() { onTick(); }
    void setLocalTimeForTesting(const QDateTime& when) { fixedLocal_ = when; }  // freezes "what time is it" for wellness

signals:
    void changed();
    void statsChanged();
    void tasksChanged();
    void wellnessChanged();
    void activityChanged();
    void trackingChanged();
    void appearanceChanged();
    void notification(const QString& title, const QString& body);
    void errorOccurred(const QString& message);

private:
    using Clock = focus::SessionController::Clock;
    Clock::time_point now() const { return Clock::now() + offset_; }
    void onTick();
    void refreshSnapshot();
    focus::LocalTime localTime() const;

    focus::Database db_;
    std::unique_ptr<focus::ActivitySource> source_;
    std::unique_ptr<focus::SessionController> controller_;
    focus::ControllerSnapshot snap_;
    QTimer timer_;

    // The local model and the question it is working on. The model is asked on a worker thread; everything that touches the
    // database stays on this one. Polled from onTick, so no signal has to cross threads.
    void startReviewPass();
    void collectReviewPass();
    void stopReviewPass();  // cancel what is running and wait for it
    std::unique_ptr<focus::LocalModel> model_;
    QString modelNote_;  // why no model is running (no file, not built with llama.cpp...), shown in settings
    std::future<std::vector<focus::SessionController::ReviewOutcome>> pass_;
    std::shared_ptr<std::atomic<bool>> cancelPass_ = std::make_shared<std::atomic<bool>>(false);
    std::string passModel_, passDay_;
    std::chrono::seconds offset_{0};

    QDateTime fixedLocal_;  // only set by tests
    int tickCount_ = 0;
    QVariantMap wellness_;
    QVariantMap activityDay_;
    QString trackingMode_ = QStringLiteral("work");
    QVariantMap trackingPolicy_;
    QVariantMap profile_;

    QString today_;
    QVariantList tasks_;
    QVariantMap plan_;
    int carryOver_ = 0;

    QVariantMap stats_;
    QVariantList week_;
    QVariantList recent_;

    bool persistSettings_;
    bool darkMode_ = true;
    QString accent_ = QStringLiteral("#7C5CFF");
};
