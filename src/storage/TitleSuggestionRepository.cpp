#include "storage/TitleSuggestionRepository.h"

#include <algorithm>

namespace focus {

namespace {
constexpr const char* kSelect = "SELECT app, title, day, model, status, category, confidence, created_at FROM title_suggestions";

TitleSuggestion read(Statement& st) {
    TitleSuggestion s;
    s.app        = st.columnText(0);
    s.title      = st.columnText(1);
    s.day        = st.columnText(2);
    s.model      = st.columnText(3);
    s.status     = parseSuggestionStatus(st.columnText(4)).value_or(SuggestionStatus::Unsure);
    s.category   = st.columnIsNull(5) ? ActivityCategory::Neutral : parseCategory(st.columnText(5)).value_or(ActivityCategory::Neutral);
    s.confidence = st.columnReal(6);
    s.createdAt  = st.columnInt(7);
    return s;
}
}  // namespace

std::optional<TitleSuggestion> TitleSuggestionRepository::find(const std::string& app, const std::string& title) {
    auto st = db_.prepare(std::string(kSelect) + " WHERE app = ?1 AND title = ?2;");
    st.bind(1, app).bind(2, title);
    if (!st.step()) return std::nullopt;
    return read(st);
}

void TitleSuggestionRepository::put(const TitleSuggestion& s) {
    auto st = db_.prepare(
        "INSERT INTO title_suggestions (app, title, day, model, status, category, confidence, created_at)"
        " VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8)"
        " ON CONFLICT (app, title) DO UPDATE SET day = excluded.day, model = excluded.model, status = excluded.status,"
        "   category = excluded.category, confidence = excluded.confidence, created_at = excluded.created_at;");
    st.bind(1, s.app).bind(2, s.title).bind(3, s.day).bind(4, s.model).bind(5, std::string(suggestionStatusName(s.status)));
    if (hasSuggestedLabel(s.status)) st.bind(6, std::string(categoryName(s.category))); else st.bindNull(6);
    st.bindReal(7, std::clamp(s.confidence, 0.0, 1.0)).bind(8, s.createdAt);
    st.run();
}

std::vector<TitleSuggestion> TitleSuggestionRepository::pendingForDay(const std::string& day) {
    auto st = db_.prepare(std::string(kSelect) + " WHERE day = ?1 AND status = 'pending' ORDER BY confidence DESC, created_at, title;");
    st.bind(1, day);
    std::vector<TitleSuggestion> out;
    while (st.step()) out.push_back(read(st));
    return out;
}

bool TitleSuggestionRepository::setStatus(const std::string& app, const std::string& title, SuggestionStatus status) {
    const auto existing = find(app, title);
    if (!existing) return false;
    // A status that carries a label needs one: keep the suggested one, which Pending, Dismissed and Accepted all have.
    // Moving to a status without a label (Agreed, Unsure) drops it.
    TitleSuggestion next = *existing;
    next.status = status;
    put(next);
    return true;
}

void TitleSuggestionRepository::purgeBefore(const std::string& day) {
    auto st = db_.prepare("DELETE FROM title_suggestions WHERE day < ?1;");
    st.bind(1, day);
    st.run();
}

void TitleSuggestionRepository::clearDay(const std::string& day) {
    auto st = db_.prepare("DELETE FROM title_suggestions WHERE day = ?1;");
    st.bind(1, day);
    st.run();
}

void TitleSuggestionRepository::clearApp(const std::string& app) {
    auto st = db_.prepare("DELETE FROM title_suggestions WHERE app = ?1;");
    st.bind(1, app);
    st.run();
}

void TitleSuggestionRepository::clearAll() { db_.exec("DELETE FROM title_suggestions;"); }

}  // namespace focus
