#pragma once
#include <cstdint>
#include <optional>
#include <string_view>

namespace focus {

// What you PLANNED for AI in a session (or a task). Planned versus actual is the whole point:
// the same ten AI minutes are fine in one session and a slip in another.
enum class AiMode {
    Solo,        // no AI planned: any AI use is a deviation worth noticing
    Assisted,    // work on your own first; AI when stuck, within a budget (the original behaviour)
    Throughout,  // AI is part of how this session works, so no budget and no nudges
};

constexpr std::string_view aiModeName(AiMode m) {
    switch (m) {
        case AiMode::Solo:       return "solo";
        case AiMode::Assisted:   return "assisted";
        case AiMode::Throughout: return "throughout";
    }
    return "assisted";
}

constexpr std::optional<AiMode> parseAiMode(std::string_view s) {
    if (s == "solo")       return AiMode::Solo;
    if (s == "assisted")   return AiMode::Assisted;
    if (s == "throughout") return AiMode::Throughout;
    return std::nullopt;
}

// How an AI visit was noticed.
enum class AiVisitSource {
    Detected,  // we saw you switch to an AI tool window; the duration is known
    Manual,    // you logged it yourself (AI inside the editor, which we cannot see); the duration is unknown
};

constexpr std::string_view aiSourceName(AiVisitSource s) { return s == AiVisitSource::Manual ? "manual" : "detected"; }

constexpr std::optional<AiVisitSource> parseAiSource(std::string_view s) {
    if (s == "detected") return AiVisitSource::Detected;
    if (s == "manual")   return AiVisitSource::Manual;
    return std::nullopt;
}

// "Did that help?" Optional on purpose: people forget, and an unrated visit means "unknown",
// never "bad". Nothing downstream may treat Unrated as a verdict.
enum class AiRating { Unrated, Helped, Partly, No };

constexpr std::string_view aiRatingName(AiRating r) {
    switch (r) {
        case AiRating::Unrated: return "unrated";
        case AiRating::Helped:  return "helped";
        case AiRating::Partly:  return "partly";
        case AiRating::No:      return "no";
    }
    return "unrated";
}

constexpr std::optional<AiRating> parseAiRating(std::string_view s) {
    if (s == "unrated") return AiRating::Unrated;
    if (s == "helped")  return AiRating::Helped;
    if (s == "partly")  return AiRating::Partly;
    if (s == "no")      return AiRating::No;
    return std::nullopt;
}

// One trip to an AI tool. Only WHEN and for how long, never what was asked or answered.
struct AiVisit {
    std::int64_t id        = 0;  // set by storage
    std::int64_t sessionId = 0;  // set by storage
    int offsetSeconds      = 0;  // how far into the session (pauses excluded) the visit began
    int durationSeconds    = 0;  // time spent in the AI tool; 0 for a manual log
    AiVisitSource source   = AiVisitSource::Detected;
    AiRating rating        = AiRating::Unrated;
};

}  // namespace focus
