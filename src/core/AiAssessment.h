#pragma once
#include <array>
#include <chrono>
#include <map>
#include <cstdint>
#include <optional>
#include <vector>

#include "core/AiUse.h"
#include "core/SessionManager.h"

namespace focus {

// The numbers behind "did AI help me or take over?". They are deliberately plain and adjustable: a rule you can
// read and disagree with is more useful than a verdict you cannot argue with. A later local model reads the
// SAME signals; it does not replace them.
struct AiUseThresholds {
    std::chrono::seconds soloFirst{300};  // in an Assisted session, work this long on your own before the first AI visit...
    double soloFirstMaxShare = 0.25;      // ...or this share of the planned time, whichever is shorter
    std::chrono::seconds backToBack{120}; // a visit that starts within this long of the previous one ending is "back to back"
    int rapidChain = 3;                   // this many back-to-back visits in a row is rapid fire
    int minRatedForVerdict = 3;           // fewer ratings than this say nothing about whether AI is helping
};

// What the session's AI use looks like. Several can be true at once; the most telling one is reported.
enum class AiPattern {
    Unknown,    // AI was used, but this session predates the visit log: do not guess
    None,       // no AI at all
    OnPlan,     // AI use that matches what you planned
    AiEarly,    // Assisted: reached for AI before the solo-first window was up
    RapidFire,  // Assisted: a chain of back-to-back visits, the "ask, paste, ask again" spiral
    Unhelpful,  // you rated most visits "no", whatever the plan was
    SoloBroken, // you planned this one without AI and used it anyway
};

struct AiUseAssessment {
    AiPattern pattern = AiPattern::None;
    int visits = 0;
    int soloFirstSeconds = 0;     // how long you worked before the first AI visit (the whole session if there was none)
    int soloWindowSeconds = 0;    // how long you were meant to work first
    bool soloFirstMet = true;     // false only if there was AI and the first visit came before the window was up
    int longestBackToBack = 0;    // the most visits in a row, each starting soon after the last
    int rated = 0, helped = 0, partly = 0, notHelped = 0;  // unrated visits are in none of these: unknown is not bad
    double aiShare = 0.0;         // 0..1: share of the time you were present that was spent in AI tools
};

// Pure: data in, numbers out. `visits` is the session's AI log (from the live session or from storage).
AiUseAssessment assessAiUse(const SessionSummary& session, const std::vector<AiVisit>& visits,
                            const AiUseThresholds& thresholds = {});

// Across many sessions, for an overview.
struct AiReport {
    int sessions = 0;
    int solo = 0, assisted = 0, throughout = 0;          // what was planned
    int sessionsWithAi = 0;                              // sessions with a known visit log and at least one visit
    int unknownHistory = 0;                              // used AI, but recorded before visits were logged
    std::array<int, 7> byPattern{};                      // indexed by AiPattern

    int assistedWithAi = 0;
    int soloFirstMet = 0;                                // of those, how many waited long enough
    std::optional<double> avgSoloFirstMinutes;           // average wait before the first visit, Assisted sessions that used AI

    int visits = 0, rated = 0, helped = 0, partly = 0, notHelped = 0;
    std::optional<double> helpedShare;                   // helped / rated, only once enough visits are rated

    int count(AiPattern p) const { return byPattern[static_cast<std::size_t>(p)]; }
};

AiReport summarizeAi(const std::vector<SessionSummary>& sessions,
                     const std::map<std::int64_t, std::vector<AiVisit>>& visitsBySession,
                     const AiUseThresholds& thresholds = {});

}  // namespace focus
