#pragma once
#include <chrono>
#include <cstddef>
#include <deque>
#include <map>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

#include "core/Activity.h"
#include "core/ActivityTracker.h"  // SampleSignals

namespace focus {

// Time spent on one window title (one page, one document) on one day. Only what qualified is ever saved.
struct TitleSlice {
    std::string day;
    std::string app;     // normalised app name ("chrome")
    std::string title;   // normalised title ("Inbox - Mail"), never empty
    ActivityCategory category = ActivityCategory::Neutral;
    int seconds       = 0;
    int activeSeconds = 0;  // seconds with keyboard/mouse input
    int visits        = 0;  // how many times you came back to it
    int scrollEvents  = 0;
    int keyEvents     = 0;
    int clickEvents   = 0;
};

struct TitleTrackerOptions {
    // A title earns a place in the list once it has had this much time...
    std::chrono::seconds dwell{60};
    // ...within this long of first being seen. A page glanced at for 20 s now and 20 s an hour later is not "a page
    // you spent time on"; a few minutes of hopping back and forth between two tabs is.
    std::chrono::seconds window{600};
    // The newest seconds are held back from saving, so an idle stretch noticed later can still take them back.
    std::chrono::seconds holdBack{360};
    std::chrono::seconds maxGap{15};  // like ActivityTracker: a longer gap (sleep, lock screen) is not credited
};

// Decides which window titles are worth remembering, and for how long you were on each.
//
//  * Dwell: a title only appears once it has had `dwell` of your time within `window`. Brief hops never make it, so
//    flicking through thirty tabs leaves no list of thirty pages. (They still show up as a count of switches.)
//  * Once a title qualifies, everything it had so far is credited, including the seconds before it qualified.
//  * Same sample-and-hold rule as ActivityTracker: the interval since the previous sample goes to the PREVIOUS state.
//  * Samples with an empty title (a private window, an excluded app, no title at all) credit nobody.
class TitleTracker {
public:
    using Clock = std::chrono::steady_clock;
    explicit TitleTracker(TitleTrackerOptions options = {}) : options_(options) {}

    void record(Clock::time_point now, const std::string& day, ActivityCategory category, const std::string& app,
                const std::string& title, const SampleSignals& engagement = {});

    // The user was away for `idleFor`: take that stretch back from the titles it was credited to.
    void recordAway(Clock::time_point now, std::chrono::seconds idleFor);

    // Tracking paused or switched off: nothing is credited across the gap, and nothing is held back any more.
    void forget();

    // Qualified titles' time, except the newest `holdBack`. Also tidies away titles that never qualified.
    std::vector<TitleSlice> takeFlushable(Clock::time_point now);
    // Everything qualified so far, nothing held back: when quitting, pausing, or before correcting a label.
    std::vector<TitleSlice> takeAll();

    // What has qualified but is not saved yet, including the newest seconds held back. Changes nothing, so a screen can
    // show it next to what is already saved.
    std::vector<TitleSlice> pending() const;

    // The user deleted a day: forget everything measured for it.
    void discardDay(const std::string& day);
    // The user said never to record this app's titles: forget what has been measured for it, on every day.
    void discardApp(const std::string& app);

    // The user said "this title is <category>": titles still being measured follow that label too.
    void recategorize(const std::string& day, const std::string& app, const std::string& title, ActivityCategory to);

    std::size_t trackedTitles() const { return entries_.size(); }  // for tests and sanity checks

private:
    using Key = std::tuple<std::string, std::string, std::string, int>;  // day, app, title, category

    struct Counts {
        int seconds = 0, active = 0, scroll = 0, keys = 0, clicks = 0, visits = 0;
    };
    struct Entry {
        Counts unsaved;                 // not saved yet
        int windowSeconds = 0;          // time since firstSeen, for the dwell test
        bool promoted     = false;
        Clock::time_point firstSeen{};
    };
    struct Sample {
        Clock::time_point time;
        Key key;
        bool hasTitle = false;
        bool away     = false;
    };
    struct Credit {  // one interval's worth, so it can be taken back or held back
        Key key;
        Counts counts;
        Clock::time_point at;
    };

    static Key makeKey(const std::string& day, const std::string& app, const std::string& title, ActivityCategory c) {
        return {day, app, title, static_cast<int>(c)};
    }
    void creditPrevious(Clock::time_point now, const SampleSignals& engagement);
    void trimCredits(Clock::time_point now);
    Counts heldBack(const Key& key) const;
    std::vector<TitleSlice> drain(bool all, Clock::time_point now);

    TitleTrackerOptions options_;
    std::map<Key, Entry> entries_;
    std::deque<Credit> credits_;
    std::optional<Sample> prev_;
};

}  // namespace focus
