#pragma once
#include <optional>
#include <string>
#include <vector>

#include "core/ActivityTracker.h"
#include "storage/Database.h"

namespace focus {

class ActivityRepository {
public:
    explicit ActivityRepository(Database& db) : db_(db) {}

    // Adds the buckets' seconds to what is already stored for the same minute, category and app.
    // One transaction, so a batch is saved completely or not at all.
    void addSeconds(const std::vector<ActivityBucket>& buckets);

    std::vector<ActivityBucket> forDay(const std::string& day);  // oldest minute first
    // Re-label saved time for one app on one day. With onlyFrom set, only time in that category moves.
    // A minute that already has time under the new category is merged, not duplicated.
    void recategorize(const std::string& day, const std::string& app, std::optional<ActivityCategory> onlyFrom, ActivityCategory to);

    // Moves up to `seconds` of one app's time on one day from one label to another, taking from the earliest minutes
    // first, and returns how much actually moved. Input seconds and counts move in proportion, so nothing is lost or
    // invented and a minute's input never exceeds its time. Used when a single PAGE is corrected: its time moves, the
    // rest of the app's time stays. No transaction of its own (a correction touches other tables too).
    int moveSeconds(const std::string& day, const std::string& app, ActivityCategory from, ActivityCategory to, int seconds);

    void clearDay(const std::string& day);
    void clearAll();

private:
    Database& db_;
};

}  // namespace focus
