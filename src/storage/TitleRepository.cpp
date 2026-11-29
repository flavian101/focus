#include "storage/TitleRepository.h"

#include <algorithm>
#include <utility>

namespace focus {

namespace {
constexpr const char* kSelect = "SELECT day, app, title, category, seconds, active_s, visits, scroll_n, key_n, click_n FROM activity_titles";

TitleSlice read(Statement& st) {
    TitleSlice s;
    s.day           = st.columnText(0);
    s.app           = st.columnText(1);
    s.title         = st.columnText(2);
    s.category      = parseCategory(st.columnText(3)).value_or(ActivityCategory::Neutral);
    s.seconds       = static_cast<int>(st.columnInt(4));
    s.activeSeconds = static_cast<int>(st.columnInt(5));
    s.visits        = static_cast<int>(st.columnInt(6));
    s.scrollEvents  = static_cast<int>(st.columnInt(7));
    s.keyEvents     = static_cast<int>(st.columnInt(8));
    s.clickEvents   = static_cast<int>(st.columnInt(9));
    return s;
}

// One upsert, used for new time and for moved rows alike. The caller decides about transactions.
void upsert(Database& db, const TitleSlice& s) {
    auto st = db.prepare(
        "INSERT INTO activity_titles (day, app, title, category, seconds, active_s, visits, scroll_n, key_n, click_n)"
        " VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10)"
        " ON CONFLICT (day, app, title, category) DO UPDATE SET"
        "   seconds  = seconds  + excluded.seconds,"
        "   active_s = active_s + excluded.active_s,"
        "   visits   = visits   + excluded.visits,"
        "   scroll_n = scroll_n + excluded.scroll_n,"
        "   key_n    = key_n    + excluded.key_n,"
        "   click_n  = click_n  + excluded.click_n;");
    st.bind(1, s.day)
        .bind(2, s.app)
        .bind(3, s.title)
        .bind(4, std::string(categoryName(s.category)))
        .bind(5, static_cast<std::int64_t>(s.seconds))
        .bind(6, static_cast<std::int64_t>(std::clamp(s.activeSeconds, 0, s.seconds)))  // input never covers more time than exists
        .bind(7, static_cast<std::int64_t>(std::max(s.visits, 0)))
        .bind(8, static_cast<std::int64_t>(std::max(s.scrollEvents, 0)))
        .bind(9, static_cast<std::int64_t>(std::max(s.keyEvents, 0)))
        .bind(10, static_cast<std::int64_t>(std::max(s.clickEvents, 0)));
    st.run();
}
}  // namespace

void TitleRepository::addTitles(const std::vector<TitleSlice>& slices) {
    Transaction tx(db_);
    bool any = false;
    for (const auto& s : slices) {
        if (s.seconds <= 0 || s.title.empty() || s.category == ActivityCategory::Away) continue;
        upsert(db_, s);
        any = true;
    }
    if (any) tx.commit();  // nothing to save: the destructor rolls back an empty transaction
}

std::vector<TitleSlice> TitleRepository::forDay(const std::string& day) {
    auto st = db_.prepare(std::string(kSelect) + " WHERE day = ?1 ORDER BY seconds DESC, app, title;");
    st.bind(1, day);
    std::vector<TitleSlice> out;
    while (st.step()) out.push_back(read(st));
    return out;
}

std::vector<TitleSlice> TitleRepository::forApp(const std::string& day, const std::string& app) {
    auto st = db_.prepare(std::string(kSelect) + " WHERE day = ?1 AND app = ?2 ORDER BY seconds DESC, title;");
    st.bind(1, day).bind(2, app);
    std::vector<TitleSlice> out;
    while (st.step()) out.push_back(read(st));
    return out;
}

std::vector<TitleSlice> TitleRepository::relabel(const std::string& day, const std::string& app, const std::string& title,
                                                 ActivityCategory to) {
    std::vector<TitleSlice> moved;
    if (to == ActivityCategory::Away) return moved;
    {
        auto st = db_.prepare(std::string(kSelect) + " WHERE day = ?1 AND app = ?2 AND title = ?3 AND category != ?4;");
        st.bind(1, day).bind(2, app).bind(3, title).bind(4, std::string(categoryName(to)));
        while (st.step()) moved.push_back(read(st));
    }
    if (moved.empty()) return moved;

    auto del = db_.prepare("DELETE FROM activity_titles WHERE day = ?1 AND app = ?2 AND title = ?3 AND category = ?4;");
    for (const auto& m : moved) {
        del.bind(1, m.day).bind(2, m.app).bind(3, m.title).bind(4, std::string(categoryName(m.category)));
        del.run();
        del.reset();
    }
    for (auto m : moved) {
        m.category = to;
        if (m.seconds > 0) upsert(db_, m);  // merges with any time the title already had under the new label
    }
    return moved;
}

void TitleRepository::purgeBefore(const std::string& day) {
    auto st = db_.prepare("DELETE FROM activity_titles WHERE day < ?1;");
    st.bind(1, day);
    st.run();
}

void TitleRepository::clearDay(const std::string& day) {
    auto st = db_.prepare("DELETE FROM activity_titles WHERE day = ?1;");
    st.bind(1, day);
    st.run();
}

void TitleRepository::clearApp(const std::string& app) {
    auto st = db_.prepare("DELETE FROM activity_titles WHERE app = ?1;");
    st.bind(1, app);
    st.run();
}

void TitleRepository::clearAll() { db_.exec("DELETE FROM activity_titles;"); }

// ---------------------------------------------------------------------------------- rules

std::vector<TitleRule> TitleRuleRepository::all() {
    auto st = db_.prepare("SELECT app, title, category FROM title_rules ORDER BY app, title;");
    std::vector<TitleRule> out;
    while (st.step()) {
        TitleRule r;
        r.app      = st.columnText(0);
        r.title    = st.columnText(1);
        r.category = parseCategory(st.columnText(2)).value_or(ActivityCategory::Neutral);
        out.push_back(std::move(r));
    }
    return out;
}

void TitleRuleRepository::set(const std::string& app, const std::string& title, ActivityCategory category, std::int64_t createdAt) {
    auto st = db_.prepare(
        "INSERT INTO title_rules (app, title, category, created_at) VALUES (?1, ?2, ?3, ?4)"
        " ON CONFLICT (app, title) DO UPDATE SET category = excluded.category, created_at = excluded.created_at;");
    st.bind(1, app).bind(2, title).bind(3, std::string(categoryName(category))).bind(4, createdAt);
    st.run();
}

void TitleRuleRepository::remove(const std::string& app, const std::string& title) {
    auto st = db_.prepare("DELETE FROM title_rules WHERE app = ?1 AND title = ?2;");
    st.bind(1, app).bind(2, title);
    st.run();
}

}  // namespace focus
