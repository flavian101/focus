#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "core/Activity.h"

namespace focus {

// What became of a page the model looked at.
enum class SuggestionStatus {
    Pending,    // the model thinks it is something else than it is labelled: waiting for the user to accept or ignore it
    Agreed,     // the model agrees with the current label: nothing to ask, but remembered so it is not asked again
    Unsure,     // the model could not tell, or was not sure enough: remembered, not shown
    Dismissed,  // the user said "no thanks": never suggested again
    Accepted,   // the user took the suggestion (or chose a label themselves): it is now a rule
};

constexpr std::string_view suggestionStatusName(SuggestionStatus s) {
    switch (s) {
        case SuggestionStatus::Pending:   return "pending";
        case SuggestionStatus::Agreed:    return "agreed";
        case SuggestionStatus::Unsure:    return "unsure";
        case SuggestionStatus::Dismissed: return "dismissed";
        case SuggestionStatus::Accepted:  return "accepted";
    }
    return "unsure";
}

constexpr std::optional<SuggestionStatus> parseSuggestionStatus(std::string_view s) {
    if (s == "pending")   return SuggestionStatus::Pending;
    if (s == "agreed")    return SuggestionStatus::Agreed;
    if (s == "unsure")    return SuggestionStatus::Unsure;
    if (s == "dismissed") return SuggestionStatus::Dismissed;
    if (s == "accepted")  return SuggestionStatus::Accepted;
    return std::nullopt;
}

// Does this status carry a suggested label? Pending ones do, and so do the ones the user has already answered.
constexpr bool hasSuggestedLabel(SuggestionStatus s) {
    return s == SuggestionStatus::Pending || s == SuggestionStatus::Dismissed || s == SuggestionStatus::Accepted;
}

// A page is only worth asking the model about once it has had this much of the user's time: a minute is enough to be kept as a
// page at all, but two is enough to be worth a suggestion, and it keeps the model's work (and the user's attention) for the pages
// that matter.
inline constexpr int kMinReviewSeconds = 120;
// A verdict less sure than this is remembered as "unsure" and never shown. "medium" (0.6) is enough, "low" (0.3) is not.
inline constexpr double kMinSuggestConfidence = 0.6;

// The model's verdict on one page, and what the user did about it. One per (app, normalised title).
struct TitleSuggestion {
    std::string app;
    std::string title;
    std::string day;    // the day the page was seen, so deleting a day or the retention period can remove it
    std::string model;  // which model said so (see LocalModel::name)
    SuggestionStatus status = SuggestionStatus::Unsure;
    ActivityCategory category = ActivityCategory::Neutral;  // the suggested label; meaningful when hasSuggestedLabel(status)
    double confidence         = 0;                          // 0..1
    std::int64_t createdAt    = 0;
};

}  // namespace focus
