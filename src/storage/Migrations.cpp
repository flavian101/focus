#include "storage/Migrations.h"

#include <algorithm>
#include <array>

namespace focus {

namespace {

// Rule: never edit a step that has shipped. To change the schema, append a new step.
// Step N takes the database from version N to version N+1.
constexpr std::array<const char*, 10> kSteps = {
    // v0 -> v1
    R"sql(
    CREATE TABLE sessions (
        id            INTEGER PRIMARY KEY AUTOINCREMENT,
        goal          TEXT    NOT NULL,
        approach      TEXT    NOT NULL DEFAULT '',
        planned_s     INTEGER NOT NULL,
        active_s      INTEGER NOT NULL,
        started_at    INTEGER NOT NULL,
        ended_at      INTEGER NOT NULL,
        outcome       TEXT    NOT NULL CHECK (outcome IN ('completed', 'abandoned')),
        ai_budget     INTEGER,                      -- NULL = no limit
        ai_visits     INTEGER NOT NULL DEFAULT 0,
        ai_manual     INTEGER NOT NULL DEFAULT 0,
        focus_s       INTEGER NOT NULL DEFAULT 0,
        neutral_s     INTEGER NOT NULL DEFAULT 0,
        distraction_s INTEGER NOT NULL DEFAULT 0,
        ai_s          INTEGER NOT NULL DEFAULT 0
    );
    CREATE INDEX idx_sessions_started ON sessions (started_at);

    CREATE TABLE checkins (
        id         INTEGER PRIMARY KEY AUTOINCREMENT,
        session_id INTEGER REFERENCES sessions (id) ON DELETE CASCADE,
        kind       TEXT    NOT NULL CHECK (kind IN ('before', 'after', 'manual')),
        mood       INTEGER NOT NULL CHECK (mood   BETWEEN 1 AND 5),
        energy     INTEGER NOT NULL CHECK (energy BETWEEN 1 AND 5),
        tag        TEXT    NOT NULL DEFAULT '',
        note       TEXT    NOT NULL DEFAULT '',
        created_at INTEGER NOT NULL
    );
    CREATE INDEX idx_checkins_session ON checkins (session_id);
    CREATE INDEX idx_checkins_created ON checkins (created_at);
    )sql",
    // v1 -> v2: time with no keyboard/mouse input. DEFAULT 0 gives every existing row a valid value.
    R"sql(
    ALTER TABLE sessions ADD COLUMN away_s INTEGER NOT NULL DEFAULT 0;
    )sql",
    // v2 -> v3: the day plan. A session may point at the task it worked on; if the task is
    // ever deleted the session stays and simply loses the link (ON DELETE SET NULL).
    R"sql(
    CREATE TABLE tasks (
        id           INTEGER PRIMARY KEY AUTOINCREMENT,
        title        TEXT    NOT NULL,
        priority     INTEGER NOT NULL CHECK (priority BETWEEN 1 AND 3),
        estimate_min INTEGER NOT NULL CHECK (estimate_min > 0),
        status       TEXT    NOT NULL DEFAULT 'todo' CHECK (status IN ('todo', 'done', 'dropped')),
        day          TEXT    NOT NULL,              -- local calendar day, 'YYYY-MM-DD'
        created_at   INTEGER NOT NULL,
        completed_at INTEGER                        -- NULL until done
    );
    CREATE INDEX idx_tasks_day ON tasks (day);

    ALTER TABLE sessions ADD COLUMN task_id INTEGER REFERENCES tasks (id) ON DELETE SET NULL;
    CREATE INDEX idx_sessions_task ON sessions (task_id);
    )sql",
    // v3 -> v4: water and meals, plus a small key/value table for user settings.
    R"sql(
    CREATE TABLE water_log (
        id            INTEGER PRIMARY KEY AUTOINCREMENT,
        day           TEXT    NOT NULL,             -- local calendar day, 'YYYY-MM-DD'
        glasses       INTEGER NOT NULL CHECK (glasses > 0),
        minute_of_day INTEGER NOT NULL CHECK (minute_of_day BETWEEN 0 AND 1439),
        logged_at     INTEGER NOT NULL
    );
    CREATE INDEX idx_water_day ON water_log (day);

    CREATE TABLE meal_log (
        id        INTEGER PRIMARY KEY AUTOINCREMENT,
        day       TEXT    NOT NULL,
        meal_id   TEXT    NOT NULL,
        status    TEXT    NOT NULL CHECK (status IN ('ate', 'skipped')),
        logged_at INTEGER NOT NULL,
        UNIQUE (day, meal_id)                       -- one answer per meal per day; changing it replaces it
    );

    CREATE TABLE settings (
        key   TEXT PRIMARY KEY,
        value TEXT NOT NULL
    );
    )sql",
    // v4 -> v5: all-day activity, one row per minute, category and app. App NAMES only (never window
    // titles). The primary key makes "add seconds to this minute" a single upsert.
    R"sql(
    CREATE TABLE activity_minutes (
        day           TEXT    NOT NULL,             -- local calendar day, 'YYYY-MM-DD'
        minute_of_day INTEGER NOT NULL CHECK (minute_of_day BETWEEN 0 AND 1439),
        category      TEXT    NOT NULL CHECK (category IN ('focus', 'neutral', 'distraction', 'ai', 'away')),
        app           TEXT    NOT NULL,             -- e.g. 'code', 'chrome'; empty for 'away'
        seconds       INTEGER NOT NULL CHECK (seconds > 0),
        PRIMARY KEY (day, minute_of_day, category, app)
    ) WITHOUT ROWID;
    )sql",
    // v5 -> v6: the user's own corrections ("this app is focus work"). App names only.
    R"sql(
    CREATE TABLE app_rules (
        app        TEXT PRIMARY KEY,
        category   TEXT    NOT NULL CHECK (category IN ('focus', 'neutral', 'distraction', 'ai')),
        created_at INTEGER NOT NULL
    );
    )sql",
    // v6 -> v7: engagement per minute. Numbers only: seconds with input, foreground changes, and (Detailed
    // mode only) scroll / key / click counts. ADD COLUMN with DEFAULT 0 keeps every existing row valid.
    R"sql(
    ALTER TABLE activity_minutes ADD COLUMN active_s  INTEGER NOT NULL DEFAULT 0;
    ALTER TABLE activity_minutes ADD COLUMN switches  INTEGER NOT NULL DEFAULT 0;
    ALTER TABLE activity_minutes ADD COLUMN scroll_n  INTEGER NOT NULL DEFAULT 0;
    ALTER TABLE activity_minutes ADD COLUMN key_n     INTEGER NOT NULL DEFAULT 0;
    ALTER TABLE activity_minutes ADD COLUMN click_n   INTEGER NOT NULL DEFAULT 0;
    )sql",
    // v7 -> v8: AI versus solo. What was PLANNED for AI (per session and per task), when you first reached for it,
    // and one row per AI visit: when, how long, and whether it helped. Never what was asked or answered.
    // Sessions and tasks from before this keep the original behaviour ('assisted'), and old sessions have no
    // per-visit rows (only their counts), which is how the app knows not to guess about them.
    R"sql(
    ALTER TABLE sessions ADD COLUMN ai_mode TEXT NOT NULL DEFAULT 'assisted'
        CHECK (ai_mode IN ('solo', 'assisted', 'throughout'));
    ALTER TABLE sessions ADD COLUMN first_ai_s INTEGER CHECK (first_ai_s IS NULL OR first_ai_s >= 0);
    ALTER TABLE tasks ADD COLUMN ai_mode TEXT NOT NULL DEFAULT 'assisted'
        CHECK (ai_mode IN ('solo', 'assisted', 'throughout'));
    CREATE TABLE ai_visits (
        id          INTEGER PRIMARY KEY AUTOINCREMENT,
        session_id  INTEGER NOT NULL REFERENCES sessions (id) ON DELETE CASCADE,
        offset_s    INTEGER NOT NULL CHECK (offset_s >= 0),
        duration_s  INTEGER NOT NULL DEFAULT 0 CHECK (duration_s >= 0),
        source      TEXT    NOT NULL CHECK (source IN ('detected', 'manual')),
        rating      TEXT             CHECK (rating IS NULL OR rating IN ('helped', 'partly', 'no'))
    );
    CREATE INDEX idx_ai_visits_session ON ai_visits (session_id);
    )sql",
    // v8 -> v9: window titles, and the user's corrections to them. activity_titles is only written at the highest
    // tracking level, for titles that earned a place (a minute of dwell), and is purged after a retention period.
    // One row per day, app, title and label, so it stays small. title_rules are the user's own "this exact page is
    // <category>" corrections; they matter to the classifier whatever level is chosen.
    R"sql(
    CREATE TABLE activity_titles (
        day        TEXT    NOT NULL,
        app        TEXT    NOT NULL,
        title      TEXT    NOT NULL CHECK (length(title) > 0),
        category   TEXT    NOT NULL CHECK (category IN ('focus', 'neutral', 'distraction', 'ai')),
        seconds    INTEGER NOT NULL DEFAULT 0 CHECK (seconds >= 0),
        active_s   INTEGER NOT NULL DEFAULT 0 CHECK (active_s >= 0),
        visits     INTEGER NOT NULL DEFAULT 0 CHECK (visits >= 0),
        scroll_n   INTEGER NOT NULL DEFAULT 0 CHECK (scroll_n >= 0),
        key_n      INTEGER NOT NULL DEFAULT 0 CHECK (key_n >= 0),
        click_n    INTEGER NOT NULL DEFAULT 0 CHECK (click_n >= 0),
        PRIMARY KEY (day, app, title, category)
    ) WITHOUT ROWID;
    CREATE TABLE title_rules (
        app        TEXT    NOT NULL,
        title      TEXT    NOT NULL CHECK (length(title) > 0),
        category   TEXT    NOT NULL CHECK (category IN ('focus', 'neutral', 'distraction', 'ai')),
        created_at INTEGER NOT NULL,
        PRIMARY KEY (app, title)
    ) WITHOUT ROWID;
    )sql",
    // v9 -> v10: what the local model made of each page, and what the user did about it. The model only ever SUGGESTS a
    // label; nothing changes until the user accepts one. Every verdict is remembered with the model that gave it, so a page
    // is not asked about twice. `day` is the day the page was seen: suggestions contain titles, so they are deleted with that
    // day, with the retention period, and when an app's titles are excluded, exactly like the titles themselves.
    R"sql(
    CREATE TABLE title_suggestions (
        app        TEXT    NOT NULL,
        title      TEXT    NOT NULL CHECK (length(title) > 0),
        day        TEXT    NOT NULL,
        model      TEXT    NOT NULL,
        status     TEXT    NOT NULL CHECK (status IN ('pending', 'agreed', 'unsure', 'dismissed', 'accepted')),
        category   TEXT             CHECK (category IS NULL OR category IN ('focus', 'neutral', 'distraction', 'ai')),
        confidence REAL    NOT NULL DEFAULT 0 CHECK (confidence >= 0 AND confidence <= 1),
        created_at INTEGER NOT NULL,
        CHECK ((status IN ('pending', 'dismissed', 'accepted')) = (category IS NOT NULL)),
        PRIMARY KEY (app, title)
    ) WITHOUT ROWID;
    )sql",
};

}  // namespace

void migrate(Database& db, std::optional<int> upTo) {
    const int current = db.userVersion();
    const int latest  = static_cast<int>(kSteps.size());
    if (current > latest) {
        throw StorageError("database schema v" + std::to_string(current) +
                           " is newer than this app understands (v" + std::to_string(latest) + ")");
    }
    const int target = upTo ? std::min(*upTo, latest) : latest;
    for (int v = current; v < target; ++v) {
        Transaction tx(db);  // a step either fully applies, or not at all
        db.exec(kSteps[static_cast<std::size_t>(v)]);
        db.setUserVersion(v + 1);
        tx.commit();
    }
}

}  // namespace focus
