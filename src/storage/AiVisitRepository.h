#pragma once
#include <cstdint>
#include <map>
#include <optional>
#include <vector>

#include "core/AiUse.h"
#include "storage/Database.h"

namespace focus {

// One row per trip to an AI tool: when, how long and whether it helped. Never what was asked or answered.
class AiVisitRepository {
public:
    explicit AiVisitRepository(Database& db) : db_(db) {}

    // Saves a session's visits (in order). The caller wraps this and the session insert in one transaction.
    void insertAll(std::int64_t sessionId, const std::vector<AiVisit>& visits);

    std::vector<AiVisit> forSession(std::int64_t sessionId);  // in the order they happened

    // The visits of every session that started at or after `unixSeconds`, grouped by session id.
    // A session with no per-visit rows (it predates this table, or had no AI) is simply absent.
    std::map<std::int64_t, std::vector<AiVisit>> forSessionsStartedSince(std::int64_t unixSeconds);

    // Answers "did that help?" for the latest visit of a finished session, if it is still unanswered.
    // Returns false when there is nothing to rate (no visits, or the latest is already rated).
    bool rateLast(std::int64_t sessionId, AiRating rating);

private:
    Database& db_;
};

}  // namespace focus
