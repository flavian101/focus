#pragma once
#include <optional>
#include <string>
#include <vector>

#include "core/Suggestion.h"
#include "storage/Database.h"

namespace focus {

// What the local model made of each page, and what the user did about it. Titles are in here, so this follows the same
// deletion rules as the saved titles: by day, by retention period, and per app.
class TitleSuggestionRepository {
public:
    explicit TitleSuggestionRepository(Database& db) : db_(db) {}

    std::optional<TitleSuggestion> find(const std::string& app, const std::string& title);

    // Saves a verdict, replacing what was there for the same app and title. What may replace what is the caller's policy
    // (for instance an answer the user gave must never be overwritten by a later model verdict); this only stores.
    // A confidence outside 0..1 is clamped, and a status that carries no label stores none.
    void put(const TitleSuggestion& suggestion);

    // The suggestions still waiting for an answer for pages seen on `day`, most sure first.
    std::vector<TitleSuggestion> pendingForDay(const std::string& day);

    // Records the user's answer. Returns false if there is no suggestion for that page.
    bool setStatus(const std::string& app, const std::string& title, SuggestionStatus status);

    void purgeBefore(const std::string& day);  // days before `day`; "2026-11-23" keeps that day and later
    void clearDay(const std::string& day);
    void clearApp(const std::string& app);
    void clearAll();

private:
    Database& db_;
};

}  // namespace focus
