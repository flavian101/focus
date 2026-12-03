#include "FocusBackend.h"

#include <QDate>
#include <QFileDialog>
#include <QDateTime>
#include <QLocale>
#include <QSettings>
#include <algorithm>

#include "llm/ModelFactory.h"
#include "storage/Migrations.h"

namespace {

QString formatClock(std::int64_t seconds) {
    seconds = std::max<std::int64_t>(seconds, 0);
    const auto h = seconds / 3600, m = (seconds / 60) % 60, s = seconds % 60;
    if (h > 0) return QStringLiteral("%1:%2:%3").arg(h).arg(m, 2, 10, QLatin1Char('0')).arg(s, 2, 10, QLatin1Char('0'));
    return QStringLiteral("%1:%2").arg(m, 2, 10, QLatin1Char('0')).arg(s, 2, 10, QLatin1Char('0'));
}

QString currentDay() { return QDate::currentDate().toString(Qt::ISODate); }

QString minuteClock(int minute) {
    return minute < 0 ? QString() : QString::fromStdString(focus::clockText(minute));
}

QString stateName(focus::MealState s) {
    switch (s) {
        case focus::MealState::Upcoming: return QStringLiteral("upcoming");
        case focus::MealState::Due:      return QStringLiteral("due");
        case focus::MealState::Ate:      return QStringLiteral("ate");
        case focus::MealState::Skipped:  return QStringLiteral("skipped");
        case focus::MealState::Missed:   return QStringLiteral("missed");
    }
    return QStringLiteral("upcoming");
}

QString whenText(qint64 unixSeconds) {
    const auto when  = QDateTime::fromSecsSinceEpoch(unixSeconds);
    const auto days  = when.date().daysTo(QDate::currentDate());
    const auto time  = QLocale().toString(when.time(), QStringLiteral("HH:mm"));
    if (days == 0) return QStringLiteral("Today %1").arg(time);
    if (days == 1) return QStringLiteral("Yesterday %1").arg(time);
    return QStringLiteral("%1 %2").arg(QLocale().toString(when.date(), QStringLiteral("ddd")), time);
}

}  // namespace

FocusBackend::FocusBackend(const std::string& dbPath, std::unique_ptr<focus::ActivitySource> source,
                           bool persistSettings, QObject* parent)
    : QObject(parent),
      db_(focus::Database::open(dbPath)),
      source_(std::move(source)),
      persistSettings_(persistSettings) {
    focus::migrate(db_);

    controller_ = std::make_unique<focus::SessionController>(
        db_, *source_, focus::Configuration::defaults(), [this](const focus::Notification& n) {
            emit notification(QString::fromStdString(n.title), QString::fromStdString(n.body));
        });

    if (persistSettings_) {
        QSettings settings;
        darkMode_ = settings.value(QStringLiteral("darkMode"), true).toBool();
        accent_   = settings.value(QStringLiteral("accent"), accent_).toString();
    }

    today_ = currentDay();

    connect(&timer_, &QTimer::timeout, this, &FocusBackend::onTick);
    timer_.start(1000);
    refreshSnapshot();
    refreshStats();
    refreshTasks();
    refreshWellness();
    refreshActivity();
    refreshTracking();
}

// ------------------------------------------------------------------------------ properties

QString FocusBackend::phase() const {
    switch (snap_.phase) {
        case focus::Phase::Idle:     return QStringLiteral("idle");
        case focus::Phase::Focusing: return QStringLiteral("focusing");
        case focus::Phase::Paused:   return QStringLiteral("paused");
        case focus::Phase::CheckIn:  return QStringLiteral("checkin");
    }
    return QStringLiteral("idle");
}

QString FocusBackend::goal() const { return QString::fromStdString(snap_.goal); }
QString FocusBackend::approach() const { return QString::fromStdString(snap_.approach); }
QString FocusBackend::remainingText() const { return formatClock(snap_.remainingSeconds); }
double FocusBackend::progress() const { return snap_.progress; }
int FocusBackend::aiUsed() const { return snap_.aiUsed; }
int FocusBackend::aiBudget() const { return snap_.aiBudget.value_or(-1); }
QString FocusBackend::aiMode() const {
    const auto name = focus::aiModeName(snap_.aiMode);
    return QString::fromUtf8(name.data(), static_cast<int>(name.size()));
}
bool FocusBackend::aiRatingPending() const { return snap_.aiRatingPending; }
bool FocusBackend::present() const { return snap_.present; }

QVariantList FocusBackend::categories() const {
    using focus::ActivityCategory;
    struct Row { ActivityCategory c; const char* label; };
    static const Row rows[] = {{ActivityCategory::Focus, "Focus"},
                               {ActivityCategory::AiAssistant, "AI"},
                               {ActivityCategory::Neutral, "Other"},
                               {ActivityCategory::Distraction, "Distraction"},
                               {ActivityCategory::Away, "Away"}};
    QVariantList out;
    for (const auto& r : rows) {
        QVariantMap m;
        m[QStringLiteral("key")]     = QString::fromUtf8(focus::categoryName(r.c).data(), static_cast<int>(focus::categoryName(r.c).size()));
        m[QStringLiteral("label")]   = QString::fromUtf8(r.label);
        m[QStringLiteral("seconds")] = static_cast<qlonglong>(snap_.secondsByCategory[static_cast<std::size_t>(r.c)]);
        out.push_back(m);
    }
    return out;
}

QVariantMap FocusBackend::summary() const {
    QVariantMap m;
    if (!snap_.lastFinished) return m;
    const auto& s = *snap_.lastFinished;
    m[QStringLiteral("goal")]           = QString::fromStdString(s.goal);
    m[QStringLiteral("completed")]      = s.outcome == focus::SessionOutcome::Completed;
    m[QStringLiteral("activeMinutes")]  = static_cast<int>(s.activeSeconds / 60);
    m[QStringLiteral("plannedMinutes")] = static_cast<int>(s.plannedSeconds / 60);
    m[QStringLiteral("aiVisits")]       = s.aiTotal();
    m[QStringLiteral("aiBudget")]       = s.aiBudget.value_or(-1);
    m[QStringLiteral("awayMinutes")]    = static_cast<int>(s.secondsIn(focus::ActivityCategory::Away) / 60);
    m[QStringLiteral("taskId")]         = 0;
    m[QStringLiteral("taskTitle")]      = QString();
    m[QStringLiteral("taskDone")]       = false;
    if (s.taskId) {
        if (const auto t = controller_->task(*s.taskId)) {
            m[QStringLiteral("taskId")]    = static_cast<int>(t->id);
            m[QStringLiteral("taskTitle")] = QString::fromStdString(t->title);
            m[QStringLiteral("taskDone")]  = t->status == focus::TaskStatus::Done;
        }
    }
    return m;
}

void FocusBackend::setDarkMode(bool dark) {
    if (darkMode_ == dark) return;
    darkMode_ = dark;
    if (persistSettings_) QSettings().setValue(QStringLiteral("darkMode"), dark);
    emit appearanceChanged();
}

void FocusBackend::setAccent(const QString& color) {
    if (accent_ == color) return;
    accent_ = color;
    if (persistSettings_) QSettings().setValue(QStringLiteral("accent"), color);
    emit appearanceChanged();
}

// ------------------------------------------------------------------------------- commands

bool FocusBackend::startSession(const QString& goal, const QString& approach, int minutes, int aiBudget,
                                const QString& aiMode, int mood, int energy, const QString& tag, int taskId) {
    focus::SessionPlan plan;
    plan.goal     = goal.trimmed().toStdString();
    plan.approach = approach.trimmed().toStdString();
    plan.duration = std::chrono::minutes(std::clamp(minutes, 1, 240));
    plan.aiMode   = focus::parseAiMode(aiMode.toStdString()).value_or(focus::AiMode::Assisted);
    if (aiBudget >= 0) plan.aiBudget = aiBudget;
    if (taskId > 0) plan.taskId = taskId;

    focus::CheckIn before;
    before.mood   = mood;
    before.energy = energy;
    before.tag    = tag.trimmed().left(32).toStdString();

    bool ok = false;
    try {
        ok = controller_->start(plan, before, now());
    } catch (const focus::StorageError& e) {
        emit errorOccurred(QString::fromUtf8(e.what()));
    }
    refreshSnapshot();
    return ok;
}

void FocusBackend::pause() { controller_->pause(now()); refreshSnapshot(); }
void FocusBackend::resume() { controller_->resume(now()); refreshSnapshot(); }
void FocusBackend::logAiUse() { controller_->logAiUse(now()); refreshSnapshot(); }

void FocusBackend::abandon() {
    try {
        controller_->abandon(now());
    } catch (const focus::StorageError& e) {
        emit errorOccurred(QString::fromUtf8(e.what()));
    }
    refreshSnapshot();
    refreshStats();
    refreshTasks();
}

void FocusBackend::submitCheckIn(int mood, int energy, const QString& tag) {
    focus::CheckIn after;
    after.mood   = mood;
    after.energy = energy;
    after.tag    = tag.trimmed().left(32).toStdString();
    try {
        controller_->submitAfterCheckIn(after);
    } catch (const focus::StorageError& e) {
        emit errorOccurred(QString::fromUtf8(e.what()));
    }
    refreshSnapshot();
    refreshStats();
    refreshTasks();
}

void FocusBackend::skipCheckIn() {
    controller_->skipAfterCheckIn();
    refreshSnapshot();
    refreshStats();
    refreshTasks();
}

// ------------------------------------------------------------------------------- day plan

QString FocusBackend::addTask(const QString& title, int priority, int minutes) {
    const auto p = static_cast<focus::Priority>(std::clamp(priority, 1, 3));
    QString message;
    try {
        const auto result = controller_->addTask(today_.toStdString(), title.trimmed().toStdString(), p, minutes);
        if (!result.ok) message = QString::fromStdString(result.message);
    } catch (const focus::StorageError& e) {
        message = QString::fromUtf8(e.what());
    }
    refreshTasks();
    return message;
}

bool FocusBackend::rateLastAiVisit(const QString& rating) {
    const auto parsed = focus::parseAiRating(rating.toStdString());
    if (!parsed) return false;
    const bool ok = controller_->rateLastAiVisit(*parsed);
    refreshSnapshot();
    if (ok) refreshStats();
    return ok;
}

void FocusBackend::cycleTaskAiMode(int taskId) {
    const auto task = controller_->task(taskId);
    if (!task) return;
    using focus::AiMode;
    const AiMode next = task->aiMode == AiMode::Solo ? AiMode::Assisted : task->aiMode == AiMode::Assisted ? AiMode::Throughout : AiMode::Solo;
    controller_->setTaskAiMode(taskId, next);
    refreshTasks();
}

// Must -> Should -> Could -> Must. If the next step is refused (the must-do limit), try the one after it.
QString FocusBackend::cyclePriority(int taskId) {
    int current = 0;
    for (const auto& v : tasks_) {
        const auto m = v.toMap();
        if (m.value(QStringLiteral("taskId")).toInt() == taskId) current = m.value(QStringLiteral("priority")).toInt();
    }
    if (current == 0) return {};

    QString message;
    for (int step = 1; step <= 2; ++step) {
        const int next = (current - 1 + step) % 3 + 1;
        const auto result = controller_->setTaskPriority(taskId, static_cast<focus::Priority>(next));
        if (result.ok) break;
        message = QString::fromStdString(result.message);  // explain why a step was skipped
    }
    refreshTasks();
    return message;
}

void FocusBackend::setTaskDone(int taskId, bool done) {
    controller_->setTaskStatus(taskId, done ? focus::TaskStatus::Done : focus::TaskStatus::Todo);
    refreshTasks();
}

void FocusBackend::dropTask(int taskId) {
    controller_->setTaskStatus(taskId, focus::TaskStatus::Dropped);
    refreshTasks();
}

void FocusBackend::restoreTask(int taskId) {
    controller_->setTaskStatus(taskId, focus::TaskStatus::Todo);
    refreshTasks();
}

int FocusBackend::carryOver() {
    int moved = 0;
    try {
        moved = controller_->carryOverUnfinished(today_.toStdString());
    } catch (const focus::StorageError& e) {
        emit errorOccurred(QString::fromUtf8(e.what()));
    }
    refreshTasks();
    return moved;
}

void FocusBackend::refreshTasks() {
    const std::string day = today_.toStdString();
    tasks_.clear();
    for (const auto& t : controller_->tasksFor(day)) {
        QVariantMap m;
        m[QStringLiteral("taskId")]        = static_cast<int>(t.id);
        m[QStringLiteral("title")]         = QString::fromStdString(t.title);
        m[QStringLiteral("priority")]      = static_cast<int>(t.priority);
        m[QStringLiteral("priorityLabel")] = QString::fromUtf8(focus::priorityLabel(t.priority).data(),
                                                               static_cast<int>(focus::priorityLabel(t.priority).size()));
        m[QStringLiteral("estimate")]      = t.estimateMinutes;
        m[QStringLiteral("actualMinutes")] = static_cast<int>(t.actualSeconds / 60);
        const auto mode = focus::aiModeName(t.aiMode);
        m[QStringLiteral("aiMode")]        = QString::fromUtf8(mode.data(), static_cast<int>(mode.size()));
        // How much of the time on this task went to AI tools; -1 until there is time to measure it against.
        m[QStringLiteral("aiPercent")]     = t.actualSeconds > 0 ? static_cast<int>((t.aiSeconds * 100 + t.actualSeconds / 2) / t.actualSeconds) : -1;
        m[QStringLiteral("done")]          = t.status == focus::TaskStatus::Done;
        m[QStringLiteral("dropped")]       = t.status == focus::TaskStatus::Dropped;
        tasks_.push_back(m);
    }

    const auto s = controller_->planFor(day);
    QVariantMap p;
    p[QStringLiteral("total")]           = s.total;
    p[QStringLiteral("done")]            = s.done;
    p[QStringLiteral("dropped")]         = s.dropped;
    p[QStringLiteral("mustTotal")]       = s.mustTotal;
    p[QStringLiteral("mustDone")]        = s.mustDone;
    p[QStringLiteral("maxMust")]         = controller_->config().maxMustPerDay;
    p[QStringLiteral("plannedMinutes")]  = s.plannedMinutes;
    p[QStringLiteral("doneMinutes")]     = s.doneMinutes;
    p[QStringLiteral("actualMinutes")]   = s.actualMinutes;
    p[QStringLiteral("capacityMinutes")] = s.capacityMinutes;
    p[QStringLiteral("overcommitted")]   = s.overcommitted;
    p[QStringLiteral("completion")]      = s.completion;
    plan_ = p;

    carryOver_ = controller_->unfinishedBefore(day);
    emit tasksChanged();
}

void FocusBackend::shutdown() {
    if (snap_.phase == focus::Phase::Focusing || snap_.phase == focus::Phase::Paused) abandon();
    try {
        controller_->flushActivity();  // minutes still held in memory must reach the database
    } catch (const focus::StorageError& e) {
        qWarning("Could not save activity on exit: %s", e.what());
    }
}

void FocusBackend::advanceClockForTesting(int seconds) { offset_ += std::chrono::seconds(seconds); }

// ----------------------------------------------------------------------------- refreshing

focus::LocalTime FocusBackend::localTime() const {
    const QDateTime t = fixedLocal_.isValid() ? fixedLocal_ : QDateTime::currentDateTime();
    return focus::LocalTime{t.date().toString(Qt::ISODate).toStdString(), t.time().hour() * 60 + t.time().minute()};
}

// ------------------------------------------------------------------------------ all-day activity

void FocusBackend::setTrackingEnabled(bool enabled) {
    controller_->setTrackingEnabled(enabled);
    refreshActivity();
    refreshTracking();
}

// ------------------------------------------------------------------ tracking modes and the profile

bool FocusBackend::setTrackingPolicy(const QString& workMode, const QString& otherMode, int daysMask, int startMinute, int endMinute) {
    const auto work  = focus::parseMode(workMode.toStdString());
    const auto other = focus::parseMode(otherMode.toStdString());
    if (!work || !other) return false;

    focus::TrackingPolicy p;
    p.duringWork = *work;
    p.otherwise  = *other;
    p.schedule.days        = static_cast<unsigned>(daysMask);
    p.schedule.startMinute = startMinute;
    p.schedule.endMinute   = endMinute;
    const bool ok = controller_->setTrackingPolicy(p);
    refreshTracking();
    return ok;
}

void FocusBackend::setProfile(const QString& role, const QString& purpose) {
    controller_->setProfile({role.toStdString(), purpose.toStdString()});
    refreshTracking();
}

FocusBackend::~FocusBackend() { stopReviewPass(); }

QString FocusBackend::modelStatus() const {
    if (model_ && model_->ready()) return QStringLiteral("Using ") + QString::fromStdString(model_->name());
    if (model_) {
        const QString why = QString::fromStdString(model_->problem());  // e.g. the file would not load
        if (!why.isEmpty()) return why;
    }
    if (!modelNote_.isEmpty()) return modelNote_;
    return QStringLiteral("No local model");
}

QVariantMap FocusBackend::modelSettings() const {
    const auto& s = controller_->modelSettings();
    QVariantMap m;
    m[QStringLiteral("path")]        = QString::fromStdString(s.path);
    m[QStringLiteral("keepLoaded")]  = s.keepLoaded;
    m[QStringLiteral("idleMinutes")] = s.idleMinutes;
    m[QStringLiteral("gpuLayers")]   = s.gpuLayers;
    m[QStringLiteral("llamaBuiltIn")] = focus::llamaAvailable();
    return m;
}

void FocusBackend::applyModelSettings() {
    auto choice = focus::makeLocalModel(controller_->modelSettings());
    setLocalModel(std::move(choice.model));  // waits for a question still running on the old model
    modelNote_ = QString::fromStdString(choice.note);
    emit activityChanged();
}

void FocusBackend::setModelSettings(const QString& path, bool keepLoaded, int idleMinutes, int gpuLayers) {
    focus::ModelSettings next;
    next.path        = path.toStdString();
    next.keepLoaded  = keepLoaded;
    next.idleMinutes = idleMinutes;
    next.gpuLayers   = gpuLayers;
    next             = focus::sanitized(std::move(next));
    if (next == controller_->modelSettings()) return;  // unchanged: leave a loaded model alone
    controller_->setModelSettings(next);
    applyModelSettings();
}

QString FocusBackend::chooseModelFile() {
    return QFileDialog::getOpenFileName(nullptr, QStringLiteral("Choose a model file"), QString(),
                                        QStringLiteral("GGUF models (*.gguf);;All files (*)"));
}

void FocusBackend::stopReviewPass() {
    cancelPass_->store(true);
    if (pass_.valid()) pass_.wait();  // the worker checks the flag between pages, so this is at most one answer
    pass_ = {};
    cancelPass_ = std::make_shared<std::atomic<bool>>(false);
}

void FocusBackend::setLocalModel(std::unique_ptr<focus::LocalModel> model) {
    stopReviewPass();  // a question in progress belongs to the old model
    model_ = std::move(model);
    emit activityChanged();
}

void FocusBackend::startReviewPass() {
    if (!model_ || !model_->ready() || pass_.valid()) return;
    // Focus time is when you need the machine: the model waits until the session is over.
    if (snap_.phase == focus::Phase::Focusing || snap_.phase == focus::Phase::Paused) return;

    passModel_ = model_->name();
    passDay_   = today_.toStdString();
    auto pages = controller_->pagesToReview(passDay_, passModel_, 3);  // a few at a time keeps the machine free for you
    if (pages.empty()) return;

    focus::LocalModel* model = model_.get();
    const auto context       = controller_->modelContext();
    const auto cancel        = cancelPass_;
    pass_ = std::async(std::launch::async, [model, pages = std::move(pages), context, cancel] {
        std::vector<focus::SessionController::ReviewOutcome> outcomes;
        for (const auto& page : pages) {
            if (cancel->load()) break;
            outcomes.push_back({page, model->label(page, context)});
        }
        return outcomes;
    });
}

void FocusBackend::collectReviewPass() {
    if (!pass_.valid() || pass_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
    try {
        const auto outcomes = pass_.get();
        controller_->storeVerdicts(passDay_, passModel_, outcomes);
    } catch (const std::exception&) {
        // a model that fails leaves the pages unasked, to be tried again later; it must never take the app down
    }
    pass_ = {};
    refreshActivity();
}

void FocusBackend::reviewPagesNow() {
    if (!model_ || !model_->ready()) return;
    if (pass_.valid()) {
        pass_.wait();
        collectReviewPass();
    }
    const std::string day = today_.toStdString();
    std::vector<focus::SessionController::ReviewOutcome> outcomes;
    for (const auto& page : controller_->pagesToReview(day, model_->name(), 20)) outcomes.push_back({page, model_->label(page, controller_->modelContext())});
    controller_->storeVerdicts(day, model_->name(), outcomes);
    refreshActivity();
}

bool FocusBackend::acceptSuggestion(const QString& app, const QString& title) {
    const bool ok = controller_->acceptSuggestion(app.toStdString(), title.toStdString(), today_.toStdString());
    refreshActivity();
    return ok;
}

bool FocusBackend::dismissSuggestion(const QString& app, const QString& title) {
    const bool ok = controller_->dismissSuggestion(app.toStdString(), title.toStdString());
    refreshActivity();
    return ok;
}

QVariantList FocusBackend::titlesFor(const QString& app) {
    QVariantList out;
    if (app.isEmpty()) return out;
    const std::string key = app.toStdString();
    int shown = 0;
    for (const auto& t : controller_->titlesFor(today_.toStdString(), key)) {
        if (shown++ >= 8) break;  // the most used pages: a list of thirty is not a list anyone reads
        QVariantMap m;
        m[QStringLiteral("title")]    = QString::fromStdString(t.title);
        m[QStringLiteral("minutes")]  = t.seconds / 60.0;
        m[QStringLiteral("visits")]   = t.visits;
        m[QStringLiteral("category")] = QString::fromUtf8(focus::categoryName(t.category).data(), static_cast<int>(focus::categoryName(t.category).size()));
        QString corrected;
        for (const auto& r : controller_->titleRules()) {
            if (r.app == t.app && r.title == t.title) corrected = QString::fromUtf8(focus::categoryName(r.category).data(), static_cast<int>(focus::categoryName(r.category).size()));
        }
        m[QStringLiteral("corrected")] = corrected;
        // What the local model thinks it is, if it disagrees and is sure enough. The user decides: nothing has changed.
        QString suggested;
        double suggestedConfidence = 0;
        if (const auto s = controller_->suggestionFor(t.app, t.title)) {
            suggested           = QString::fromUtf8(focus::categoryName(s->category).data(), static_cast<int>(focus::categoryName(s->category).size()));
            suggestedConfidence = s->confidence;
        }
        m[QStringLiteral("suggested")]           = suggested;
        m[QStringLiteral("suggestedConfidence")] = suggestedConfidence;
        out.push_back(m);
    }
    return out;
}

void FocusBackend::setTitleCategory(const QString& app, const QString& title, const QString& category) {
    if (category.isEmpty()) {
        controller_->clearTitleCategory(app.toStdString(), title.toStdString());
    } else if (const auto c = focus::parseCategory(category.toStdString())) {
        controller_->setTitleCategory(app.toStdString(), title.toStdString(), *c, today_.toStdString());
    }
    refreshActivity();
}

void FocusBackend::setTitleSettings(int retentionDays, const QString& excludedApps) {
    std::vector<std::string> apps;
    for (const QString& part : excludedApps.split(QLatin1Char(','), Qt::SkipEmptyParts)) apps.push_back(part.trimmed().toStdString());
    controller_->setTitleSettings(retentionDays, apps);
    refreshTracking();
    refreshActivity();  // an app that was just excluded loses its pages from the list
}

void FocusBackend::setAppCategory(const QString& app, const QString& category) {
    if (category.isEmpty()) {
        controller_->clearAppCategory(app.toStdString());
    } else if (const auto c = focus::parseCategory(category.toStdString())) {
        controller_->setAppCategory(app.toStdString(), *c, today_.toStdString());
    }
    refreshActivity();
}

void FocusBackend::refreshTracking() {
    const auto mode = controller_->currentTrackingMode(localTime());
    const auto name = focus::modeName(mode);
    trackingMode_   = QString::fromUtf8(name.data(), static_cast<int>(name.size()));

    const auto& p = controller_->trackingPolicy();
    QVariantMap m;
    auto modeText = [](focus::TrackingMode x) { const auto n = focus::modeName(x); return QString::fromUtf8(n.data(), static_cast<int>(n.size())); };
    m[QStringLiteral("workMode")] = modeText(p.duringWork);
    m[QStringLiteral("otherMode")] = modeText(p.otherwise);
    m[QStringLiteral("daysMask")] = static_cast<int>(p.schedule.days);
    QVariantList days;
    for (int i = 0; i < 7; ++i) days.push_back((p.schedule.days & (1u << i)) != 0);
    m[QStringLiteral("days")]        = days;
    m[QStringLiteral("startMinute")] = p.schedule.startMinute;
    m[QStringLiteral("endMinute")]   = p.schedule.endMinute;
    // what happens to saved window titles
    const auto& titles = controller_->titleSettings();
    m[QStringLiteral("titleRetentionDays")] = titles.retentionDays;
    QStringList excluded;
    for (const auto& app : titles.excludedApps) excluded << QString::fromStdString(app);
    m[QStringLiteral("titleExcludedApps")]  = excluded.join(QStringLiteral(", "));
    m[QStringLiteral("startText")]   = QString::fromStdString(focus::clockText(p.schedule.startMinute));
    m[QStringLiteral("endText")]     = QString::fromStdString(focus::clockText(p.schedule.endMinute));
    trackingPolicy_ = m;

    QVariantMap pr;
    pr[QStringLiteral("role")]    = QString::fromStdString(controller_->profile().role);
    pr[QStringLiteral("purpose")] = QString::fromStdString(controller_->profile().purpose);
    profile_ = pr;
    emit trackingChanged();
}

void FocusBackend::clearTodayActivity() {
    controller_->clearActivity(today_.toStdString());
    refreshActivity();
}

void FocusBackend::refreshActivity() {
    using focus::ActivityCategory;
    const auto d = controller_->daySummary(today_.toStdString());
    auto minutes = [&](ActivityCategory c) { return static_cast<double>(d.secondsByCategory[static_cast<std::size_t>(c)]) / 60.0; };

    QVariantMap m;
    m[QStringLiteral("activeMinutes")]      = d.activeSeconds / 60.0;
    m[QStringLiteral("focusMinutes")]       = minutes(ActivityCategory::Focus);
    m[QStringLiteral("aiMinutes")]          = minutes(ActivityCategory::AiAssistant);
    m[QStringLiteral("distractionMinutes")] = minutes(ActivityCategory::Distraction);
    m[QStringLiteral("awayMinutes")]        = minutes(ActivityCategory::Away);
    m[QStringLiteral("longestFocus")]       = d.longestFocusMinutes;
    m[QStringLiteral("switches")]           = d.contextSwitches;
    m[QStringLiteral("switchesPerHour")]    = d.switchesPerActiveHour;
    m[QStringLiteral("firstText")]          = minuteClock(d.firstActiveMinute);
    m[QStringLiteral("lastText")]           = minuteClock(d.lastActiveMinute);

    // Engagement: how much of the time had real input. A day recorded before this existed says so, so the page
    // can show a dash instead of claiming 0%.
    m[QStringLiteral("hasEngagement")]      = d.hasEngagementData;
    m[QStringLiteral("handsOnFocusPercent")] = d.engagedShare(ActivityCategory::Focus) * 100.0;
    m[QStringLiteral("engagedMinutes")]     = d.engagedSeconds / 60.0;
    m[QStringLiteral("foregroundChanges")]  = d.foregroundChanges;
    m[QStringLiteral("scrolls")]            = d.scrollEvents;
    m[QStringLiteral("keys")]               = d.keyEvents;
    m[QStringLiteral("clicks")]             = d.clickEvents;
    m[QStringLiteral("hasInputCounts")]     = (d.scrollEvents + d.keyEvents + d.clickEvents) > 0;

    QVariantList hours;
    for (const auto& h : d.hours) {
        QVariantMap hm;
        auto at = [&](ActivityCategory c) { return h.seconds[static_cast<std::size_t>(c)] / 60.0; };
        hm[QStringLiteral("hour")]        = h.hour;
        hm[QStringLiteral("focus")]       = at(ActivityCategory::Focus);
        hm[QStringLiteral("ai")]          = at(ActivityCategory::AiAssistant);
        hm[QStringLiteral("neutral")]     = at(ActivityCategory::Neutral);
        hm[QStringLiteral("distraction")] = at(ActivityCategory::Distraction);
        hm[QStringLiteral("away")]        = at(ActivityCategory::Away);
        hours.push_back(hm);
    }
    m[QStringLiteral("hours")] = hours;

    QVariantList apps;
    const double top = d.topApps.empty() ? 1.0 : static_cast<double>(d.topApps.front().seconds);
    for (const auto& a : d.topApps) {
        if (a.seconds < 30) continue;  // under half a minute is noise, not a row in a list
        QVariantMap am;
        const bool isPrivate = a.app.empty();   // recorded in private mode: category only, no app name
        am[QStringLiteral("app")]      = isPrivate ? QStringLiteral("Private time") : QString::fromStdString(a.app);
        am[QStringLiteral("name")]     = QString::fromStdString(a.app);   // the real key (empty when private)
        am[QStringLiteral("private")]  = isPrivate;
        const auto rule = controller_->appRules().find(a.app);
        am[QStringLiteral("rule")]     = rule == controller_->appRules().end() ? QString()
                                         : QString::fromUtf8(focus::categoryName(rule->second).data(), static_cast<int>(focus::categoryName(rule->second).size()));
        am[QStringLiteral("category")] = QString::fromUtf8(focus::categoryName(a.category).data(), static_cast<int>(focus::categoryName(a.category).size()));
        am[QStringLiteral("minutes")]  = a.seconds / 60.0;
        am[QStringLiteral("share")]    = a.seconds / top;  // 1.0 for the most used app: for drawing proportional bars
        apps.push_back(am);
    }
    m[QStringLiteral("apps")] = apps;

    // Stretches that looked like doom-scrolling or tab-hopping: a signal to look at, never a verdict. Longest first.
    auto runs = controller_->doomScroll(today_.toStdString());
    std::stable_sort(runs.begin(), runs.end(), [](const focus::DoomScrollRun& a, const focus::DoomScrollRun& b) { return a.minutes > b.minutes; });
    QVariantList restless;
    for (const auto& r : runs) {
        QVariantMap rm;
        rm[QStringLiteral("kind")]     = r.kind == focus::DoomScrollKind::Scrolling ? QStringLiteral("scrolling") : QStringLiteral("hopping");
        rm[QStringLiteral("start")]    = minuteClock(r.startMinute);
        rm[QStringLiteral("end")]      = minuteClock(r.endMinute + 1);
        rm[QStringLiteral("minutes")]  = r.minutes;
        rm[QStringLiteral("app")]      = QString::fromStdString(r.app);
        rm[QStringLiteral("scrolls")]  = r.scrolls;
        rm[QStringLiteral("switches")] = r.switches;
        restless.push_back(rm);
    }
    m[QStringLiteral("restless")] = restless;
    m[QStringLiteral("suggestionCount")] = static_cast<int>(controller_->suggestionsFor(today_.toStdString()).size());
    activityDay_ = m;
    emit activityChanged();
}

// -------------------------------------------------------------------------- water and meals

void FocusBackend::logWater() {
    controller_->logWater(localTime());
    refreshWellness();
}

void FocusBackend::undoWater() {
    controller_->undoWater(localTime());
    refreshWellness();
}

void FocusBackend::setWaterGoal(int glasses) {
    controller_->setWaterGoal(glasses);
    refreshWellness();
}

void FocusBackend::setMeal(const QString& mealId, const QString& status) {
    std::optional<focus::MealStatus> s;
    if (status == QLatin1String("ate")) s = focus::MealStatus::Ate;
    else if (status == QLatin1String("skipped")) s = focus::MealStatus::Skipped;
    controller_->setMeal(localTime(), mealId.toStdString(), s);  // anything else clears the answer
    refreshWellness();
}

void FocusBackend::refreshWellness() {
    const auto w = controller_->wellness(localTime());
    QVariantMap m;
    m[QStringLiteral("glasses")]   = w.glasses;
    m[QStringLiteral("goal")]      = w.goal;
    m[QStringLiteral("expected")]  = w.expected;
    m[QStringLiteral("behind")]    = std::max(0, w.expected - w.glasses);
    m[QStringLiteral("onPace")]    = w.glasses >= w.expected;
    m[QStringLiteral("startText")] = QString::fromStdString(focus::clockText(w.dayStartMinute));
    m[QStringLiteral("endText")]   = QString::fromStdString(focus::clockText(w.dayEndMinute));
    QVariantList meals;
    for (const auto& meal : w.meals) {
        QVariantMap mm;
        mm[QStringLiteral("id")]     = QString::fromStdString(meal.id);
        mm[QStringLiteral("name")]   = QString::fromStdString(meal.name);
        mm[QStringLiteral("window")] = QStringLiteral("%1 \u2013 %2").arg(QString::fromStdString(focus::clockText(meal.startMinute)),
                                                                          QString::fromStdString(focus::clockText(meal.endMinute)));
        mm[QStringLiteral("state")]  = stateName(meal.state);
        meals.push_back(mm);
    }
    m[QStringLiteral("meals")] = meals;
    wellness_ = m;
    emit wellnessChanged();
}

void FocusBackend::onTick() {
    if (const QString day = currentDay(); day != today_) {  // the app was left running past midnight
        today_ = day;
        refreshTasks();
        refreshStats();
    }
    try {
        controller_->trackActivity(localTime(), now());  // all-day activity, session or not
    } catch (const focus::StorageError& e) {
        emit errorOccurred(QString::fromUtf8(e.what()));
    }
    collectReviewPass();  // cheap: only looks whether the model has finished
    if (tickCount_ % 120 == 60) startReviewPass();  // every couple of minutes, a few pages at a time
    if (tickCount_ % 30 == 0) {
        refreshActivity();
        refreshTracking();  // the mode follows the clock: work hours end, private time begins
    }
    controller_->tickWellness(localTime(), now());  // water and meals run all day, session or not
    if (++tickCount_ % 15 == 0) refreshWellness();  // pace and meal states drift with the clock

    const auto before = snap_.phase;
    try {
        controller_->tick(now());
    } catch (const focus::StorageError& e) {
        emit errorOccurred(QString::fromUtf8(e.what()));
    }
    refreshSnapshot();
    if (before != snap_.phase && snap_.phase == focus::Phase::CheckIn) {  // a session just ended
        refreshStats();
        refreshTasks();  // time spent on the linked task changed
    }
}

void FocusBackend::refreshSnapshot() {
    snap_ = controller_->snapshot(now());
    emit changed();
}

void FocusBackend::refreshStats() {
    const auto r = controller_->stats(7);
    QVariantMap m;
    m[QStringLiteral("completed")]    = r.sessionsCompleted;
    m[QStringLiteral("abandoned")]    = r.sessionsAbandoned;
    m[QStringLiteral("focusMinutes")] = static_cast<double>(r.focusSeconds) / 60.0;
    m[QStringLiteral("awayMinutes")]  = static_cast<double>(r.awaySeconds) / 60.0;
    m[QStringLiteral("aiPerSession")] = r.aiVisitsPerSession;
    m[QStringLiteral("aiSharePct")]   = r.aiTimeShare * 100.0;
    m[QStringLiteral("overBudget")]   = r.sessionsOverAiBudget;
    m[QStringLiteral("hasMood")]      = r.avgMoodBefore.has_value() && r.avgMoodAfter.has_value();
    m[QStringLiteral("moodBefore")]   = r.avgMoodBefore.value_or(0.0);
    m[QStringLiteral("moodAfter")]    = r.avgMoodAfter.value_or(0.0);
    m[QStringLiteral("moodChange")]   = r.avgMoodChange.value_or(0.0);
    // AI versus solo, over the same 7 days. -1 means "not enough to say", so the page can show a dash.
    const auto ai = controller_->aiReport(7);
    m[QStringLiteral("aiSessionsWithAi")]  = ai.sessionsWithAi;
    m[QStringLiteral("aiAssistedWithAi")]  = ai.assistedWithAi;
    m[QStringLiteral("aiSoloFirstMet")]    = ai.soloFirstMet;
    m[QStringLiteral("aiAvgWaitMinutes")]  = ai.avgSoloFirstMinutes.value_or(-1.0);
    m[QStringLiteral("aiRated")]           = ai.rated;
    m[QStringLiteral("aiHelpedPercent")]   = ai.helpedShare ? *ai.helpedShare * 100.0 : -1.0;
    m[QStringLiteral("aiRapidFire")]       = ai.count(focus::AiPattern::RapidFire);
    m[QStringLiteral("aiSoloBroken")]      = ai.count(focus::AiPattern::SoloBroken);
    m[QStringLiteral("aiEarly")]           = ai.count(focus::AiPattern::AiEarly);
    m[QStringLiteral("aiUnhelpful")]       = ai.count(focus::AiPattern::Unhelpful);
    m[QStringLiteral("aiUnknownHistory")]  = ai.unknownHistory;
    QStringList tags;
    for (const auto& [tag, count] : r.topTags) tags << QStringLiteral("%1 (%2)").arg(QString::fromStdString(tag)).arg(count);
    m[QStringLiteral("tags")] = tags.join(QStringLiteral(", "));
    stats_ = m;

    // Focus minutes per local calendar day for the last 7 days, oldest first.
    const auto sessions = controller_->recentSessions(500);
    const QDate today   = QDate::currentDate();
    week_.clear();
    for (int back = 6; back >= 0; --back) {
        const QDate day = today.addDays(-back);
        double minutes  = 0;
        for (const auto& s : sessions) {
            if (QDateTime::fromSecsSinceEpoch(s.startedAt).date() == day) minutes += static_cast<double>(s.activeSeconds) / 60.0;
        }
        QVariantMap d;
        d[QStringLiteral("label")]   = QLocale().toString(day, QStringLiteral("ddd"));
        d[QStringLiteral("minutes")] = minutes;
        d[QStringLiteral("today")]   = back == 0;
        week_.push_back(d);
    }

    recent_.clear();
    for (std::size_t i = 0; i < sessions.size() && i < 6; ++i) {
        const auto& s = sessions[i];
        QVariantMap d;
        d[QStringLiteral("goal")]      = QString::fromStdString(s.goal);
        d[QStringLiteral("when")]      = whenText(s.startedAt);
        d[QStringLiteral("minutes")]   = static_cast<int>(s.activeSeconds / 60);
        d[QStringLiteral("completed")] = s.outcome == focus::SessionOutcome::Completed;
        d[QStringLiteral("aiVisits")]  = s.aiTotal();
        d[QStringLiteral("overBudget")] = s.aiBudget.has_value() && s.aiTotal() > *s.aiBudget;
        const auto mode = focus::aiModeName(s.aiMode);
        d[QStringLiteral("aiMode")]     = QString::fromUtf8(mode.data(), static_cast<int>(mode.size()));
        recent_.push_back(d);
    }
    emit statsChanged();
}
