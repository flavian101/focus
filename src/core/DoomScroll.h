#pragma once
#include <string>
#include <vector>

#include "core/ActivityTracker.h"

namespace focus {

// Two ways a stretch of time can look like "something is using you" even though the app on screen sounds fine:
enum class DoomScrollKind {
    Scrolling,   // steady scrolling with almost no typing, outside focus and AI time: a feed
    TabHopping,  // the window or tab changing again and again: channel surfing
};

// A stretch of minutes that looked like that. A signal to look at, never a verdict: reading a long article scrolls too.
struct DoomScrollRun {
    DoomScrollKind kind = DoomScrollKind::Scrolling;
    int startMinute = 0;       // minute of the day, inclusive
    int endMinute   = 0;       // inclusive. The span can include a quiet minute or two that the run tolerated
    int minutes     = 0;       // how many of those minutes actually qualified
    std::string app;           // where most of it happened ("" when app names are not being kept)
    ActivityCategory category = ActivityCategory::Neutral;
    int scrolls  = 0;
    int keys     = 0;
    int switches = 0;
};

struct DoomScrollOptions {
    int scrollFloor        = 15;   // a minute needs at least this many scrolls to count, whatever the baseline...
    double baselineRatio   = 2.0;  // ...and at least this many times what you scroll while focused (your own baseline)
    int baselineMinMinutes = 10;   // fewer focused minutes with scrolling than this: no baseline yet, the floor alone applies
    int keyCeiling         = 5;    // typing more than this in a minute means you are doing something, not scrolling
    int switchFloor        = 4;    // window/tab changes per minute that count as hopping
    int minSecondsInMinute = 30;   // a minute you were hardly there for says nothing
    int minRunMinutes      = 8;    // shorter than this is not worth mentioning
    int maxGapMinutes      = 1;    // a quiet minute (or one with no data) inside a run does not end it
};

// Pure: the day's activity in, the stretches that looked like doom-scrolling or tab-hopping out, oldest first.
// Scrolling needs scroll counts (the highest tracking level); hopping needs only the switch counts every level keeps.
// A minute that is both counts as scrolling. Focus and AI time are never flagged, and neither is Away.
std::vector<DoomScrollRun> detectDoomScroll(const std::vector<ActivityBucket>& day, const DoomScrollOptions& options = {});

}  // namespace focus
