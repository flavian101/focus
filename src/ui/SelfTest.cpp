// Headless self-test: loads the real QML, walks through a whole session, checks the QML
// produced no warnings, and saves screenshots. Run via `ctest` or `focus_ui --self-test <dir>`.
#include <QApplication>
#include <QDate>
#include <QDir>
#include <QEventLoop>
#include <QImage>
#include <QQmlApplicationEngine>
#include <QQuickWindow>
#include <QTimer>
#include <cstdio>
#include <ctime>

#include "FocusBackend.h"
#include "UiApp.h"
#include "core/ActivitySource.h"
#include "storage/ActivityRepository.h"
#include "storage/CheckInRepository.h"
#include "core/ScriptedModel.h"
#include "storage/AiVisitRepository.h"
#include "storage/SessionRepository.h"
#include "storage/TitleRepository.h"
#include "storage/TaskRepository.h"

namespace {

int g_qmlWarnings = 0;
QtMessageHandler g_previousHandler = nullptr;

void messageHandler(QtMsgType type, const QMessageLogContext& ctx, const QString& msg) {
    // Anything QML complains about (missing property, binding loop, bad import...) counts as a failure.
    if (type != QtDebugMsg && type != QtInfoMsg && (msg.contains(QLatin1String(".qml")) || msg.contains(QLatin1String("QML")))) {
        ++g_qmlWarnings;
    }
    if (g_previousHandler) g_previousHandler(type, ctx, msg);
}

void wait(int ms) {
    QEventLoop loop;
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec();
}

int g_failures = 0;
void check(bool ok, const char* what) {
    std::printf("[%s] %s\n", ok ? " ok " : "FAIL", what);
    if (!ok) ++g_failures;
}

void seedHistory(focus::Database& db) {
    focus::SessionRepository sessions(db);
    focus::CheckInRepository checkIns(db);
    const std::int64_t now = std::time(nullptr);

    // mode: 0 solo, 1 assisted, 2 throughout. firstAi / gap are seconds: when the first AI visit began and how far apart they were.
    struct Row { int daysAgo; int hour; const char* goal; int active; bool done; int ai; int budget; int focusPct; int mood0, mood1; const char* tag;
                 int mode; int firstAi; int gap; };
    const Row rows[] = {
        {6, 9,  "Refactor the auth module",     25, true,  1, 3, 80, 3, 4, "calm",    1, 640, 0},
        {5, 14, "Write unit tests for billing", 25, true,  2, 3, 70, 2, 4, "stuck",   1, 520, 400},
        {5, 16, "Fix the flaky CI job",         12, false, 4, 2, 40, 2, 2, "anxious", 1, 60,  45},
        {4, 10, "Read the Spring Security docs", 25, true, 0, 3, 90, 3, 5, "curious", 0, 0,   0},
        {3, 11, "Angular form validation",      25, true,  3, 3, 60, 3, 4, "stuck",   1, 330, 300},
        {2, 15, "Design the dashboard layout",  50, true,  1, 4, 85, 4, 5, "calm",    2, 30,  0},
        {1, 9,  "Implement CheckIn storage",    25, true,  2, 3, 75, 3, 4, "focused", 1, 700, 420},
        {1, 13, "Debug the null pointer crash", 18, false, 5, 2, 35, 2, 3, "stuck",   1, 100, 60},
        {0, 8,  "Plan the week",                25, true,  0, 3, 92, 4, 5, "calm",    0, 0,   0},
    };
    for (const auto& r : rows) {
        focus::SessionSummary s;
        s.goal           = r.goal;
        s.approach       = "Read the code and try it myself first";
        s.plannedSeconds = r.active * 60 + (r.done ? 0 : 600);
        s.activeSeconds  = r.active * 60;
        s.startedAt      = now - r.daysAgo * 86400 - r.hour * 600;
        s.endedAt        = s.startedAt + s.activeSeconds;
        s.outcome        = r.done ? focus::SessionOutcome::Completed : focus::SessionOutcome::Abandoned;
        s.aiBudget       = r.mode == 0 ? std::optional<int>(0) : r.mode == 2 ? std::nullopt : std::optional<int>(r.budget);
        s.aiMode         = static_cast<focus::AiMode>(r.mode);
        s.aiVisits       = r.ai;
        if (r.ai > 0) s.firstAiSeconds = r.firstAi;
        const std::int64_t total = s.activeSeconds;
        using C = focus::ActivityCategory;
        auto at = [&](C c) -> std::int64_t& { return s.secondsByCategory[static_cast<std::size_t>(c)]; };
        at(C::Focus)       = total * r.focusPct / 100;
        at(C::AiAssistant) = total * std::min(r.ai * 6, 30) / 100;
        at(C::Neutral)     = total - at(C::Focus) - at(C::AiAssistant);
        const auto id = sessions.insert(s);

        // The visits behind the count: when each began, how long it lasted, and whether it helped. Sessions that went
        // well say so; the stuck ones are mixed; the last visit of some sessions is left unrated, as it often is.
        std::vector<focus::AiVisit> visits;
        for (int i = 0; i < r.ai; ++i) {
            focus::AiVisit v;
            v.offsetSeconds   = r.firstAi + i * (r.gap + 40);
            v.durationSeconds = 40;
            v.rating = r.mood1 > r.mood0 + 0 && r.mood1 >= 4 ? focus::AiRating::Helped
                       : (i % 2 == 0 ? focus::AiRating::No : focus::AiRating::Partly);
            if (i == r.ai - 1 && r.daysAgo % 2 == 0) v.rating = focus::AiRating::Unrated;
            visits.push_back(v);
        }
        focus::AiVisitRepository(db).insertAll(id, visits);

        focus::CheckIn before, after;
        before.sessionId = after.sessionId = id;
        before.kind = focus::CheckInKind::BeforeSession;
        after.kind  = focus::CheckInKind::AfterSession;
        before.mood = r.mood0;
        after.mood  = r.mood1;
        before.tag  = r.tag;
        before.createdAt = s.startedAt;
        after.createdAt  = s.endedAt;
        checkIns.insert(before);
        checkIns.insert(after);
    }
}

void seedPlan(focus::Database& db) {
    focus::TaskRepository tasks(db);
    const std::string today     = QDate::currentDate().toString(Qt::ISODate).toStdString();
    const std::string yesterday = QDate::currentDate().addDays(-1).toString(Qt::ISODate).toStdString();
    const std::int64_t now      = std::time(nullptr);

    auto add = [&](const char* title, focus::Priority p, int minutes, const std::string& day, focus::TaskStatus st) {
        focus::Task t;
        t.title = title; t.priority = p; t.estimateMinutes = minutes; t.day = day; t.status = st; t.createdAt = now;
        if (st == focus::TaskStatus::Done) t.completedAt = now;
        return tasks.insert(t);
    };
    using P = focus::Priority;
    using S = focus::TaskStatus;
    add("Review the pull request",        P::Should, 30, yesterday, S::Todo);   // left over from yesterday
    add("Write the release notes",        P::Must,   45, yesterday, S::Todo);
    add("Finish the login endpoint",      P::Must,   60, today,     S::Todo);
    add("Write unit tests for billing",   P::Must,   45, today,     S::Done);
    tasks.setAiMode(add("Read the Spring Security docs", P::Should, 30, today, S::Todo), focus::AiMode::Solo);  // learning it: no AI
    add("Reply to emails",                P::Could,  20, today,     S::Todo);
    add("Rename the old config keys",     P::Could,  15, today,     S::Dropped);
}

// A believable day at the computer, one row per minute.
void seedActivity(focus::Database& db) {
    using C = focus::ActivityCategory;
    const std::string today = QDate::currentDate().toString(Qt::ISODate).toStdString();
    std::vector<focus::ActivityBucket> buckets;
    auto seg = [&](int fromHour, int fromMin, int toHour, int toMin, C category, const char* app) {
        for (int m = fromHour * 60 + fromMin; m < toHour * 60 + toMin; ++m) {
            focus::ActivityBucket b{today, m, category, category == C::Away ? "" : app, 60};
            // How the keyboard and mouse were used: typing while focused, mostly scrolling while distracted.
            switch (category) {
                case C::Focus:       b.activeSeconds = 50; b.keyEvents = 110; b.clickEvents = 3;  b.scrollEvents = 2;  break;
                case C::AiAssistant: b.activeSeconds = 40; b.keyEvents = 45;  b.clickEvents = 2;  b.scrollEvents = 8;  break;
                case C::Distraction: b.activeSeconds = 20; b.keyEvents = 1;   b.clickEvents = 1;  b.scrollEvents = 24; b.switches = 2; break;
                case C::Neutral:     b.activeSeconds = 30; b.keyEvents = 20;  b.clickEvents = 4;  b.scrollEvents = 5;  break;
                case C::Away:        break;
            }
            buckets.push_back(b);
        }
    };
    seg(8, 40, 9, 5,    C::Neutral,     "outlook");
    seg(9, 5,  9, 50,   C::Focus,       "code");
    seg(9, 50, 9, 58,   C::AiAssistant, "chrome");
    seg(9, 58, 10, 35,  C::Focus,       "code");
    seg(10, 35, 10, 50, C::Distraction, "chrome");
    seg(10, 50, 12, 10, C::Focus,       "devenv");
    seg(12, 10, 12, 55, C::Away,        "");
    seg(12, 55, 13, 20, C::Neutral,     "slack");
    seg(13, 20, 13, 40, C::Focus,       "code");
    seg(13, 40, 13, 46, C::AiAssistant, "chrome");
    seg(13, 46, 14, 10, C::Focus,       "code");
    seg(14, 10, 14, 25, C::Distraction, "chrome");
    seg(14, 25, 15, 40, C::Focus,       "code");
    seg(15, 40, 16, 0,  C::AiAssistant, "chrome");
    seg(16, 0, 16, 30,  C::Neutral,     "explorer");
    // A long tail of small apps, to prove the list scrolls instead of spilling out of its card.
    const char* small[] = {"notepad", "calc", "teams", "zoom", "figma", "postman", "terminal", "wt", "git", "docker", "slack-helper",
                           "spotify", "steam", "discord", "obs", "vlc", "word", "excel", "powerpoint", "onenote", "mspaint", "snip",
                           "settings", "taskmgr", "regedit"};
    int minute = 16 * 60 + 30;
    for (const char* app : small) { seg(minute / 60, minute % 60, (minute + 2) / 60, (minute + 2) % 60, C::Neutral, app); minute += 2; }
    focus::ActivityRepository(db).addSeconds(buckets);

    // The pages behind the browser's time (the highest level keeps those that had a minute). The seconds stay within what
    // the day's browser time under each label adds up to, as they would for real data.
    auto page = [&](const char* title, C c, int minutes, int visits) {
        focus::TitleSlice t;
        t.day = today; t.app = "chrome"; t.title = title; t.category = c;
        t.seconds = minutes * 60; t.activeSeconds = minutes * 40; t.visits = visits;
        t.scrollEvents = c == C::Distraction ? minutes * 24 : minutes * 6;
        return t;
    };
    focus::TitleRepository(db).addTitles({page("Claude", C::AiAssistant, 20, 4),
                                          page("How to use Claude - YouTube", C::AiAssistant, 12, 2),   // guessed to be AI: it is a lecture
                                          page("Funny cats - YouTube", C::Distraction, 18, 3),
                                          page("Feed - Reddit", C::Distraction, 10, 5)});
}

int mustCount(const QVariantList& tasks) {
    int n = 0;
    for (const auto& v : tasks) {
        const auto m = v.toMap();
        if (m.value(QStringLiteral("priority")).toInt() == 1 && !m.value(QStringLiteral("dropped")).toBool()) ++n;
    }
    return n;
}

int taskIdByTitle(const QVariantList& tasks, const QString& title) {
    for (const auto& v : tasks) {
        const auto m = v.toMap();
        if (m.value(QStringLiteral("title")).toString() == title) return m.value(QStringLiteral("taskId")).toInt();
    }
    return 0;
}

QVariantMap taskById(const QVariantList& tasks, int id) {
    for (const auto& v : tasks) {
        if (v.toMap().value(QStringLiteral("taskId")).toInt() == id) return v.toMap();
    }
    return {};
}

void shot(QQuickWindow* window, const QString& dir, const char* name) {
    if (dir.isEmpty()) return;
    const QImage image = window->grabWindow();
    check(!image.isNull() && image.width() > 100, name);
    image.save(QDir(dir).filePath(QString::fromLatin1(name) + QStringLiteral(".png")));
}

}  // namespace

int runSelfTest(QApplication&, const QString& screenshotDir) {
    g_previousHandler = qInstallMessageHandler(messageHandler);
    if (!screenshotDir.isEmpty()) QDir().mkpath(screenshotDir);

    // In-memory database + no real window detection: the test never touches your data.
    FocusBackend backend(":memory:", std::make_unique<focus::NullActivitySource>(), /*persistSettings=*/false);
    // Freeze "what time is it" for water and meals at 09:50, so the test does not depend on when it runs.
    backend.setLocalTimeForTesting(QDateTime(QDate::currentDate(), QTime(9, 50)));
    QStringList notes;
    QObject::connect(&backend, &FocusBackend::notification, [&notes](const QString& title, const QString&) { notes << title; });
    seedHistory(backend.database());
    seedPlan(backend.database());
    seedActivity(backend.database());
    backend.refreshStats();
    backend.refreshTasks();
    backend.refreshActivity();

    QQmlApplicationEngine engine;
    auto* window = qobject_cast<QQuickWindow*>(loadMainWindow(engine, backend));
    check(window != nullptr, "Main.qml loads");
    if (!window) return 1;
    window->resize(1200, 720);
    window->show();
    wait(1600);  // let the entrance animations finish

    check(backend.phase() == QLatin1String("idle"), "starts idle");
    check(backend.stats().value(QStringLiteral("completed")).toInt() == 7, "history shows 7 completed sessions");
    check(backend.tasks().size() == 5, "today has 5 tasks (one dropped)");
    check(backend.plan().value(QStringLiteral("done")).toInt() == 1, "one task is already done");
    check(backend.carryOverCount() == 2, "two unfinished tasks wait from yesterday");
    shot(window, screenshotDir, "1-today-dark");

    // ---- the must-do limit -------------------------------------------------------------------
    check(backend.addTask(QStringLiteral("Third must-do"), 1, 30).isEmpty(), "a third must-do is accepted");
    check(!backend.addTask(QStringLiteral("One must-do too many"), 1, 30).isEmpty(), "a fourth must-do is refused with a reason");
    check(!backend.addTask(QString(), 2, 30).isEmpty(), "a task without a name is refused");
    check(backend.addTask(QStringLiteral("A should-do is still fine"), 2, 25).isEmpty(), "other priorities are not limited");

    const int emailsId = taskIdByTitle(backend.tasks(), QStringLiteral("Reply to emails"));
    const QString msg  = backend.cyclePriority(emailsId);  // Could -> Must is refused, so it lands on Should
    check(!msg.isEmpty(), "cycling past a full must-do list explains why");
    check(taskById(backend.tasks(), emailsId).value(QStringLiteral("priority")).toInt() == 2, "priority skipped to Should");

    // ---- carrying over ---------------------------------------------------------------------------
    check(backend.carryOver() == 2, "two tasks carried over to today");
    check(backend.carryOverCount() == 0, "nothing left to carry over");
    check(mustCount(backend.tasks()) <= 3, "the must-do limit still holds after carrying over");
    wait(900);
    shot(window, screenshotDir, "1b-today-planned");

    backend.setTaskDone(taskIdByTitle(backend.tasks(), QStringLiteral("Read the Spring Security docs")), true);
    wait(700);

    window->setProperty("tab", QStringLiteral("insights"));
    wait(900);
    shot(window, screenshotDir, "2-insights");
    window->setProperty("tab", QStringLiteral("today"));
    wait(600);

    backend.setDarkMode(false);
    wait(700);
    shot(window, screenshotDir, "3-today-light");
    backend.setDarkMode(true);
    backend.setAccent(QStringLiteral("#14B8A6"));
    wait(600);
    shot(window, screenshotDir, "3b-today-teal");
    backend.setAccent(QStringLiteral("#7C5CFF"));

    // ---- water and meals --------------------------------------------------------------------
    check(notes.contains(QStringLiteral("Time for water")), "at 09:50 with no water logged, a water reminder fires");
    check(backend.wellness().value(QStringLiteral("glasses")).toInt() == 0, "no glasses logged yet");
    backend.logWater();
    backend.logWater();
    backend.logWater();
    check(backend.wellness().value(QStringLiteral("glasses")).toInt() == 3, "three glasses logged");
    backend.undoWater();
    check(backend.wellness().value(QStringLiteral("glasses")).toInt() == 2, "undo removes one");
    backend.setWaterGoal(10);
    check(backend.wellness().value(QStringLiteral("goal")).toInt() == 10, "the water goal can be changed");
    backend.setWaterGoal(8);

    backend.setLocalTimeForTesting(QDateTime(QDate::currentDate(), QTime(12, 40)));  // lunch window is open
    backend.advanceClockForTesting(60);
    backend.tickNow();
    backend.refreshWellness();
    check(notes.contains(QStringLiteral("Lunch time")), "a meal reminder fires when its window is open");
    const auto mealsBefore = backend.wellness().value(QStringLiteral("meals")).toList();
    check(mealsBefore.size() == 3 && mealsBefore[1].toMap().value(QStringLiteral("state")).toString() == QLatin1String("due"), "lunch is due");
    backend.setMeal(QStringLiteral("lunch"), QStringLiteral("ate"));
    const auto mealsAfter = backend.wellness().value(QStringLiteral("meals")).toList();
    check(mealsAfter[1].toMap().value(QStringLiteral("state")).toString() == QLatin1String("ate"), "lunch can be marked as eaten");
    backend.setMeal(QStringLiteral("dinner"), QStringLiteral("ate"));
    backend.setMeal(QStringLiteral("dinner"), QStringLiteral("clear"));
    backend.logWater();
    backend.setMeal(QStringLiteral("lunch"), QStringLiteral("clear"));  // leave lunch "due" for the screenshot

    window->setProperty("tab", QStringLiteral("health"));
    wait(1500);
    shot(window, screenshotDir, "8-health");
    window->setProperty("tab", QStringLiteral("today"));
    wait(500);

    // ---- all-day activity ----------------------------------------------------------------------
    backend.refreshActivity();
    const auto day = backend.activityDay();
    check(day.value(QStringLiteral("activeMinutes")).toDouble() > 300, "the day shows hours of activity");
    check(day.value(QStringLiteral("longestFocus")).toInt() >= 60, "there is a long focus block");
    check(day.value(QStringLiteral("aiMinutes")).toDouble() > 25, "AI time is counted");
    check(day.value(QStringLiteral("awayMinutes")).toDouble() >= 44, "the lunch break shows as away");
    check(day.value(QStringLiteral("hasEngagement")).toBool(), "the day has engagement data");
    const double handsOn = day.value(QStringLiteral("handsOnFocusPercent")).toDouble();
    check(handsOn > 80 && handsOn < 90, "hands-on focus is the share of focus time with input (50 of 60 s)");
    check(day.value(QStringLiteral("hasInputCounts")).toBool() && day.value(QStringLiteral("keys")).toInt() > 10000,
          "key presses are counted as numbers");
    check(day.value(QStringLiteral("hours")).toList().size() == 24, "24 hour columns");
    check(day.value(QStringLiteral("apps")).toList().size() > 20, "dozens of apps are kept (the list scrolls)");
    check(!day.value(QStringLiteral("apps")).toList().isEmpty() &&
          day.value(QStringLiteral("apps")).toList().first().toMap().value(QStringLiteral("app")).toString() == QLatin1String("code"),
          "code is the most used app");
    check(!day.value(QStringLiteral("restless")).toList().isEmpty() &&
              day.value(QStringLiteral("restless")).toList().first().toMap().value(QStringLiteral("kind")).toString() == QLatin1String("scrolling"),
          "a fifteen minute stretch of scrolling a feed is flagged");
    window->setProperty("tab", QStringLiteral("activity"));
    wait(1700);
    shot(window, screenshotDir, "9-activity");

    // ---- correcting an app: click it, pick a category ------------------------------------
    if (auto* page = window->findChild<QObject*>(QStringLiteral("activityPage"))) {
        QMetaObject::invokeMethod(page, "expandApp", Q_ARG(QVariant, 4));  // a row far enough down to be a small app
        wait(700);
        shot(window, screenshotDir, "9c-activity-row-open");
    }
    // ---- the pages inside an app, and correcting one ------------------------------------
    const auto pages = backend.titlesFor(QStringLiteral("chrome"));
    check(pages.size() == 4, "the browser's pages are listed");
    check(!pages.isEmpty() && pages.first().toMap().value(QStringLiteral("title")).toString() == QLatin1String("Claude"),
          "the page with the most time comes first");
    check(backend.titlesFor(QString()).isEmpty() && backend.titlesFor(QStringLiteral("explorer")).isEmpty(), "an app with no pages has none");
    if (auto* page = window->findChild<QObject*>(QStringLiteral("activityPage"))) {
        QMetaObject::invokeMethod(page, "expandPage", Q_ARG(QVariant, 2), Q_ARG(QVariant, QStringLiteral("How to use Claude - YouTube")));
        wait(900);
        shot(window, screenshotDir, "9d-activity-pages");
    }

    // ---- a local model suggests labels (a scripted one here: it answers from a list instead of thinking) ----
    check(backend.modelStatus() == QLatin1String("No local model"), "with no model installed, none is claimed");
    backend.reviewPagesNow();
    check(backend.activityDay().value(QStringLiteral("suggestionCount")).toInt() == 0, "and with none, nothing is suggested");

    auto scripted = std::make_unique<focus::ScriptedModel>("scripted-demo");
    scripted->when("how to use claude", focus::ActivityCategory::Focus)            // a lecture, not an AI tool
        .when("funny cats", focus::ActivityCategory::Distraction)                  // agrees with the current label
        .when("reddit", focus::ActivityCategory::Neutral, 0.6);                    // a fairly sure disagreement
    backend.setLocalModel(std::move(scripted));
    check(backend.modelStatus() == QLatin1String("Using scripted-demo"), "the model in use is named");
    backend.reviewPagesNow();
    wait(600);
    check(backend.activityDay().value(QStringLiteral("suggestionCount")).toInt() == 2, "two pages get a suggestion; the one it agreed with and the one it could not tell do not");
    {
        QString lecture;
        double sure = 0;
        for (const auto& p : backend.titlesFor(QStringLiteral("chrome"))) {
            const auto m = p.toMap();
            if (m.value(QStringLiteral("title")).toString() == QLatin1String("How to use Claude - YouTube")) {
                lecture = m.value(QStringLiteral("suggested")).toString();
                sure    = m.value(QStringLiteral("suggestedConfidence")).toDouble();
            }
        }
        check(lecture == QLatin1String("focus") && sure > 0.85, "the lecture is suggested as Focus, and the page list says how sure the model was");
    }
    if (auto* page = window->findChild<QObject*>(QStringLiteral("activityPage"))) {
        QMetaObject::invokeMethod(page, "expandPage", Q_ARG(QVariant, 2), Q_ARG(QVariant, QStringLiteral("How to use Claude - YouTube")));
        wait(900);
        shot(window, screenshotDir, "9f-activity-suggestion");
    }

    const double aiBefore    = backend.activityDay().value(QStringLiteral("aiMinutes")).toDouble();
    const double focusBefore = backend.activityDay().value(QStringLiteral("focusMinutes")).toDouble();
    check(!backend.acceptSuggestion(QStringLiteral("chrome"), QStringLiteral("Claude")), "a page with no suggestion cannot be accepted");
    check(backend.acceptSuggestion(QStringLiteral("chrome"), QStringLiteral("How to use Claude - YouTube")), "accepting the suggestion works");
    wait(900);
    check(backend.activityDay().value(QStringLiteral("aiMinutes")).toDouble() < aiBefore - 11 &&
              backend.activityDay().value(QStringLiteral("focusMinutes")).toDouble() > focusBefore + 11,
          "accepting it moves the video's twelve minutes from AI to Focus in the day's totals");
    check(backend.activityDay().value(QStringLiteral("suggestionCount")).toInt() == 1, "and one suggestion is left");
    check(backend.dismissSuggestion(QStringLiteral("chrome"), QStringLiteral("Feed - Reddit")) &&
              backend.activityDay().value(QStringLiteral("suggestionCount")).toInt() == 0,
          "ignoring the other clears it");
    backend.reviewPagesNow();
    check(backend.activityDay().value(QStringLiteral("suggestionCount")).toInt() == 0, "an ignored page is not suggested again");
    bool corrected = false;
    for (const auto& p : backend.titlesFor(QStringLiteral("chrome"))) {
        const auto m = p.toMap();
        if (m.value(QStringLiteral("title")).toString() == QLatin1String("How to use Claude - YouTube"))
            corrected = m.value(QStringLiteral("corrected")).toString() == QLatin1String("focus") && m.value(QStringLiteral("category")).toString() == QLatin1String("focus");
    }
    check(corrected, "the page shows as corrected, and as Focus");
    shot(window, screenshotDir, "9e-activity-corrected");

    check(backend.trackingPolicy().value(QStringLiteral("titleRetentionDays")).toInt() == 30, "titles are kept for 30 days by default");
    backend.setTitleSettings(14, QStringLiteral(" notepad , whatsapp ,, "));
    check(backend.trackingPolicy().value(QStringLiteral("titleRetentionDays")).toInt() == 14 &&
              backend.trackingPolicy().value(QStringLiteral("titleExcludedApps")).toString() == QLatin1String("notepad, whatsapp"),
          "title settings are saved, tidied and shown back");
    backend.setTitleSettings(30, QString());
    check(backend.trackingPolicy().value(QStringLiteral("titleExcludedApps")).toString().isEmpty(), "and the list can be cleared");
    // 'chrome' is the third row of the list; the pages above are about it, so reopen the plain app correction below on another app

    const double distractionBefore = backend.activityDay().value(QStringLiteral("distractionMinutes")).toDouble();
    backend.setAppCategory(QStringLiteral("explorer"), QStringLiteral("distraction"));
    const double distractionAfter = backend.activityDay().value(QStringLiteral("distractionMinutes")).toDouble();
    check(distractionAfter - distractionBefore >= 29.0, "marking an app as distraction re-labels today's recorded time");
    bool foundRule = false;
    for (const auto& v : backend.activityDay().value(QStringLiteral("apps")).toList()) {
        const auto m = v.toMap();
        if (m.value(QStringLiteral("name")).toString() == QLatin1String("explorer")) {
            foundRule = m.value(QStringLiteral("rule")).toString() == QLatin1String("distraction");
        }
    }
    check(foundRule, "the corrected app shows its correction");
    backend.setAppCategory(QStringLiteral("explorer"), QString());   // reset the rule
    wait(300);

    // ---- profile and tracking modes -----------------------------------------------------------
    backend.setProfile(QStringLiteral("  software engineering intern "), QStringLiteral("Mostly coding. The browser is for docs."));
    check(backend.profile().value(QStringLiteral("role")).toString() == QLatin1String("software engineering intern"), "the profile is saved and trimmed");
    check(!backend.setTrackingPolicy(QStringLiteral("work"), QStringLiteral("private"), 127, 17 * 60, 9 * 60), "work hours that end before they start are refused");
    check(!backend.setTrackingPolicy(QStringLiteral("everything"), QStringLiteral("private"), 127, 9 * 60, 17 * 60), "an unknown mode is refused");
    check(backend.setTrackingPolicy(QStringLiteral("work"), QStringLiteral("private"), 127, 9 * 60, 17 * 60), "a valid policy is accepted");
    check(backend.trackingMode() == QLatin1String("work"), "at 12:40 on a work day the mode is work (full detail)");
    check(backend.setTrackingPolicy(QStringLiteral("work"), QStringLiteral("private"), 127, 14 * 60, 17 * 60), "work hours can move");
    check(backend.trackingMode() == QLatin1String("private"), "at 12:40 that is outside work hours, so only categories are kept");
    check(backend.setTrackingPolicy(QStringLiteral("work"), QStringLiteral("off"), 127, 14 * 60, 17 * 60) && backend.trackingMode() == QLatin1String("off"),
          "outside work hours can be switched off entirely");
    check(backend.setTrackingPolicy(QStringLiteral("detailed"), QStringLiteral("private"), 127, 9 * 60, 17 * 60) &&
              backend.trackingMode() == QLatin1String("detailed"),
          "the highest level (full detail plus input counts) can be chosen");
    backend.setTrackingPolicy(QStringLiteral("work"), QStringLiteral("private"), 31, 9 * 60, 17 * 60);  // back to the default

    QMetaObject::invokeMethod(window, "openSettings");
    wait(800);
    shot(window, screenshotDir, "10-settings");
    if (auto* sheet = window->findChild<QObject*>(QStringLiteral("settingsSheet"))) sheet->setProperty("open", false);
    wait(400);

    backend.setTrackingEnabled(false);
    check(!backend.trackingEnabled(), "tracking can be paused");
    backend.setTrackingEnabled(true);
    check(backend.trackingEnabled(), "and resumed");
    backend.clearTodayActivity();
    check(backend.activityDay().value(QStringLiteral("activeMinutes")).toDouble() < 1.0, "today's activity can be deleted");
    wait(500);
    shot(window, screenshotDir, "9b-activity-empty");
    window->setProperty("tab", QStringLiteral("today"));
    wait(500);

    // ---- start a session from a planned task ----------------------------------------------
    const int loginId = taskIdByTitle(backend.tasks(), QStringLiteral("Finish the login endpoint"));
    QMetaObject::invokeMethod(window, "openStartSheetFor", Q_ARG(QVariant, loginId),
                              Q_ARG(QVariant, QStringLiteral("Finish the login endpoint")), Q_ARG(QVariant, 60));
    wait(800);
    shot(window, screenshotDir, "4-start-sheet");

    check(!backend.startSession(QString(), QStringLiteral("x"), 25, 3, QStringLiteral("assisted"), 3, 3, QString()),
          "a session without a goal is refused");
    check(backend.startSession(QStringLiteral("Finish the login endpoint"), QStringLiteral("Sketch it on paper"), 25, 3,
                               QStringLiteral("assisted"), 2, 4, QStringLiteral("eager"), loginId),
          "session starts, linked to the task");
    wait(900);
    check(backend.phase() == QLatin1String("focusing"), "phase is focusing");

    check(backend.aiMode() == QLatin1String("assisted"), "the session's AI plan is shown");
    backend.advanceClockForTesting(9 * 60 + 20);
    backend.logAiUse();
    backend.logAiUse();
    backend.tickNow();
    wait(1400);
    check(backend.aiUsed() == 2, "AI uses are counted");
    check(backend.aiRatingPending(), "after an AI visit the session asks whether it helped");
    shot(window, screenshotDir, "5-session");
    check(backend.rateLastAiVisit(QStringLiteral("helped")) && !backend.aiRatingPending(), "one tap answers it");
    check(!backend.rateLastAiVisit(QStringLiteral("great")), "an unknown answer is refused");
    wait(300);

    backend.advanceClockForTesting(20 * 60);  // past the end of the 25 minute session
    backend.tickNow();
    wait(1200);
    check(backend.phase() == QLatin1String("checkin"), "session ends and asks for a check-in");
    check(backend.summary().value(QStringLiteral("taskId")).toInt() == loginId, "the check-in knows which task it worked on");
    shot(window, screenshotDir, "6-checkin");

    backend.submitCheckIn(4, 3, QStringLiteral("proud"));
    backend.setTaskDone(loginId, true);
    wait(1200);
    check(backend.phase() == QLatin1String("idle"), "back to idle after the check-in");
    check(backend.stats().value(QStringLiteral("completed")).toInt() == 8, "new session appears in the stats");
    const auto login = taskById(backend.tasks(), loginId);
    check(login.value(QStringLiteral("actualMinutes")).toInt() >= 24, "the session's time landed on the task");
    check(login.value(QStringLiteral("done")).toBool(), "the task is ticked off");
    shot(window, screenshotDir, "7-today-after");

    check(g_qmlWarnings == 0, "QML printed no warnings or errors");
    std::printf("%s\n", g_failures == 0 ? "SELF-TEST PASSED" : "SELF-TEST FAILED");
    return g_failures == 0 ? 0 : 1;
}
