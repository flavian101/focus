#include "core/AiAssessment.h"

#include <algorithm>

namespace focus {

namespace {
constexpr std::size_t idx(AiPattern p) { return static_cast<std::size_t>(p); }
}  // namespace

AiUseAssessment assessAiUse(const SessionSummary& s, const std::vector<AiVisit>& unsorted, const AiUseThresholds& t) {
    AiUseAssessment a;
    a.visits = static_cast<int>(unsorted.size());

    // Time present = everything except Away. AI share is the part of that spent inside an AI tool.
    std::int64_t present = 0;
    for (std::size_t i = 0; i < s.secondsByCategory.size(); ++i) {
        if (static_cast<ActivityCategory>(i) != ActivityCategory::Away) present += s.secondsByCategory[i];
    }
    a.aiShare = present > 0 ? static_cast<double>(s.secondsIn(ActivityCategory::AiAssistant)) / static_cast<double>(present) : 0.0;

    // The solo-first window: the shorter of the fixed wait and a share of what was planned, so a ten minute
    // session is not expected to go five minutes before it may ask anything.
    const double byShare = static_cast<double>(s.plannedSeconds) * t.soloFirstMaxShare;
    a.soloWindowSeconds  = static_cast<int>(std::min<double>(static_cast<double>(t.soloFirst.count()), byShare));

    auto visits = unsorted;
    std::stable_sort(visits.begin(), visits.end(),
                     [](const AiVisit& x, const AiVisit& y) { return x.offsetSeconds < y.offsetSeconds; });

    // Ratings. Unrated visits are counted nowhere: unknown is not a verdict.
    for (const auto& v : visits) {
        switch (v.rating) {
            case AiRating::Helped:  ++a.rated; ++a.helped; break;
            case AiRating::Partly:  ++a.rated; ++a.partly; break;
            case AiRating::No:      ++a.rated; ++a.notHelped; break;
            case AiRating::Unrated: break;
        }
    }

    // When did you first reach for it? The session's own record wins; the log is the fallback.
    std::optional<int> first = s.firstAiSeconds;
    if (!first && !visits.empty()) first = visits.front().offsetSeconds;
    a.soloFirstSeconds = first ? *first : static_cast<int>(s.activeSeconds);
    a.soloFirstMet     = !first || a.soloFirstSeconds >= a.soloWindowSeconds;

    // Back-to-back chains: each visit that starts soon after the previous one ended extends the chain.
    int chain = 0;
    for (std::size_t i = 0; i < visits.size(); ++i) {
        if (i == 0) {
            chain = 1;
        } else {
            const auto& prev = visits[i - 1];
            const int gap    = visits[i].offsetSeconds - (prev.offsetSeconds + prev.durationSeconds);
            chain            = gap <= t.backToBack.count() ? chain + 1 : 1;
        }
        a.longestBackToBack = std::max(a.longestBackToBack, chain);
    }

    const bool unhelpful = a.rated >= t.minRatedForVerdict && a.notHelped * 2 > a.rated;

    if (visits.empty()) {
        // AI was used (the session has counts) but there is no log behind them: that is history we never recorded.
        a.pattern = s.aiTotal() > 0 ? AiPattern::Unknown : AiPattern::None;
    } else if (s.aiMode == AiMode::Solo) {
        a.pattern = AiPattern::SoloBroken;
    } else if (s.aiMode == AiMode::Throughout) {
        // AI all the way through is the plan, so asking often is not a flaw. Only "it is not helping" still counts.
        a.pattern = unhelpful ? AiPattern::Unhelpful : AiPattern::OnPlan;
    } else if (a.longestBackToBack >= t.rapidChain) {
        a.pattern = AiPattern::RapidFire;
    } else if (unhelpful) {
        a.pattern = AiPattern::Unhelpful;
    } else if (!a.soloFirstMet) {
        a.pattern = AiPattern::AiEarly;
    } else {
        a.pattern = AiPattern::OnPlan;
    }
    return a;
}

AiReport summarizeAi(const std::vector<SessionSummary>& sessions,
                     const std::map<std::int64_t, std::vector<AiVisit>>& visitsBySession, const AiUseThresholds& t) {
    AiReport r;
    double waitedSeconds = 0;
    for (const auto& s : sessions) {
        ++r.sessions;
        switch (s.aiMode) {
            case AiMode::Solo:       ++r.solo; break;
            case AiMode::Assisted:   ++r.assisted; break;
            case AiMode::Throughout: ++r.throughout; break;
        }

        static const std::vector<AiVisit> kNone;
        const auto found       = visitsBySession.find(s.id);
        const auto& visits     = found != visitsBySession.end() ? found->second : kNone;
        const AiUseAssessment a = assessAiUse(s, visits, t);
        ++r.byPattern[idx(a.pattern)];

        if (a.pattern == AiPattern::Unknown) {
            ++r.unknownHistory;  // counted, but kept out of every rate below: we do not know what happened
            continue;
        }
        if (a.visits == 0) continue;

        ++r.sessionsWithAi;
        r.visits += a.visits;
        r.rated += a.rated;
        r.helped += a.helped;
        r.partly += a.partly;
        r.notHelped += a.notHelped;
        if (s.aiMode == AiMode::Assisted) {
            ++r.assistedWithAi;
            if (a.soloFirstMet) ++r.soloFirstMet;
            waitedSeconds += a.soloFirstSeconds;
        }
    }
    if (r.assistedWithAi > 0) r.avgSoloFirstMinutes = waitedSeconds / r.assistedWithAi / 60.0;
    if (r.rated >= t.minRatedForVerdict) r.helpedShare = static_cast<double>(r.helped) / r.rated;
    return r;
}

}  // namespace focus
