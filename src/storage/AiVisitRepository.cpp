#include "storage/AiVisitRepository.h"

#include <algorithm>

namespace focus {

namespace {
constexpr const char* kColumns = "id, session_id, offset_s, duration_s, source, rating";

AiVisit readVisit(Statement& st) {
    AiVisit v;
    v.id              = st.columnInt(0);
    v.sessionId       = st.columnInt(1);
    v.offsetSeconds   = static_cast<int>(st.columnInt(2));
    v.durationSeconds = static_cast<int>(st.columnInt(3));
    v.source          = parseAiSource(st.columnText(4)).value_or(AiVisitSource::Detected);
    v.rating          = st.columnIsNull(5) ? AiRating::Unrated : parseAiRating(st.columnText(5)).value_or(AiRating::Unrated);
    return v;
}
}  // namespace

void AiVisitRepository::insertAll(std::int64_t sessionId, const std::vector<AiVisit>& visits) {
    if (visits.empty()) return;
    // No transaction of its own: transactions here do not nest, and the caller saves the session and its visits
    // together, so a failure part-way leaves neither behind.
    auto st = db_.prepare(
        "INSERT INTO ai_visits (session_id, offset_s, duration_s, source, rating) VALUES (?1, ?2, ?3, ?4, ?5);");
    for (const auto& v : visits) {
        st.bind(1, sessionId)
            .bind(2, static_cast<std::int64_t>(std::max(v.offsetSeconds, 0)))
            .bind(3, static_cast<std::int64_t>(std::max(v.durationSeconds, 0)))
            .bind(4, std::string(aiSourceName(v.source)));
        if (v.rating == AiRating::Unrated) st.bindNull(5); else st.bind(5, std::string(aiRatingName(v.rating)));
        st.run();
        st.reset();
    }
}

std::vector<AiVisit> AiVisitRepository::forSession(std::int64_t sessionId) {
    auto st = db_.prepare(std::string("SELECT ") + kColumns + " FROM ai_visits WHERE session_id = ?1 ORDER BY offset_s, id;");
    st.bind(1, sessionId);
    std::vector<AiVisit> out;
    while (st.step()) out.push_back(readVisit(st));
    return out;
}

std::map<std::int64_t, std::vector<AiVisit>> AiVisitRepository::forSessionsStartedSince(std::int64_t unixSeconds) {
    auto st = db_.prepare(
        "SELECT v.id, v.session_id, v.offset_s, v.duration_s, v.source, v.rating FROM ai_visits v"
        " JOIN sessions s ON s.id = v.session_id WHERE s.started_at >= ?1 ORDER BY v.session_id, v.offset_s, v.id;");
    st.bind(1, unixSeconds);
    std::map<std::int64_t, std::vector<AiVisit>> out;
    while (st.step()) {
        AiVisit v = readVisit(st);
        out[v.sessionId].push_back(v);
    }
    return out;
}

bool AiVisitRepository::rateLast(std::int64_t sessionId, AiRating rating) {
    if (rating == AiRating::Unrated) return false;
    const auto visits = forSession(sessionId);
    if (visits.empty() || visits.back().rating != AiRating::Unrated) return false;
    auto st = db_.prepare("UPDATE ai_visits SET rating = ?1 WHERE id = ?2;");
    st.bind(1, std::string(aiRatingName(rating))).bind(2, visits.back().id);
    st.run();
    return true;
}

}  // namespace focus
