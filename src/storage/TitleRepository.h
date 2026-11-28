#pragma once
#include <string>
#include <vector>

#include "core/Activity.h"
#include "core/TitleTracker.h"
#include "storage/Database.h"

namespace focus {

// Window titles that earned a place (a minute of dwell), one row per day, app, title and label.
// Only the highest tracking level writes here, and rows are purged after the retention period.
//
// Methods that change several rows (relabel) do not open a transaction of their own: transactions here do not
// nest, and a correction also touches other tables, so the caller wraps the whole correction.
class TitleRepository {
public:
    explicit TitleRepository(Database& db) : db_(db) {}

    // Adds the slices' seconds, visits and counts to what is stored for the same day, app, title and label.
    // One transaction, so a batch is saved completely or not at all. Slices without time or title are skipped.
    void addTitles(const std::vector<TitleSlice>& slices);

    std::vector<TitleSlice> forDay(const std::string& day);                         // most time first
    std::vector<TitleSlice> forApp(const std::string& day, const std::string& app); // most time first

    // The user said "this title is <category>": moves the day's rows for that title to the new label (merging with
    // rows it already has there) and returns the rows that moved, so the matching time can be moved in the totals.
    // No transaction of its own.
    std::vector<TitleSlice> relabel(const std::string& day, const std::string& app, const std::string& title, ActivityCategory to);

    // Deletes every row of days before `day` ("2026-11-23" keeps that day and later). Keeps the database small and
    // honours the retention period.
    void purgeBefore(const std::string& day);

    void clearDay(const std::string& day);
    void clearApp(const std::string& app);  // every day: "never record titles for this app" also forgets what was recorded
    void clearAll();

private:
    Database& db_;
};

// The user's own "this exact page is <category>" corrections.
class TitleRuleRepository {
public:
    explicit TitleRuleRepository(Database& db) : db_(db) {}

    std::vector<TitleRule> all();
    void set(const std::string& app, const std::string& title, ActivityCategory category, std::int64_t createdAt);  // replaces
    void remove(const std::string& app, const std::string& title);

private:
    Database& db_;
};

}  // namespace focus
