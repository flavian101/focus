#include "core/DoomScroll.h"

#include <algorithm>
#include <array>
#include <map>
#include <utility>

namespace focus {

namespace {

struct Minute {
    int seconds = 0;  // present time, Away excluded
    int scrolls = 0, keys = 0, switches = 0;
    std::array<int, kActivityCategoryCount> byCategory{};
    std::map<std::string, int> byApp;
};

enum class Verdict { None, Scrolling, Hopping };

ActivityCategory dominantCategory(const Minute& m) {
    std::size_t best = 0;
    for (std::size_t i = 0; i < m.byCategory.size(); ++i) {
        if (m.byCategory[i] > m.byCategory[best]) best = i;
    }
    return static_cast<ActivityCategory>(best);
}

}  // namespace

std::vector<DoomScrollRun> detectDoomScroll(const std::vector<ActivityBucket>& day, const DoomScrollOptions& o) {
    std::map<int, Minute> minutes;
    for (const auto& b : day) {
        if (b.category == ActivityCategory::Away || b.seconds <= 0) continue;
        Minute& m = minutes[b.minuteOfDay];
        m.seconds += b.seconds;
        m.scrolls += std::max(b.scrollEvents, 0);
        m.keys += std::max(b.keyEvents, 0);
        m.switches += std::max(b.switches, 0);
        m.byCategory[static_cast<std::size_t>(b.category)] += b.seconds;
        if (!b.app.empty()) m.byApp[b.app] += b.seconds;
    }

    // Your own baseline: how much you scroll in minutes that were focused work. A touchpad and a mouse wheel
    // produce very different counts, so a fixed number would flag one person all day and another never.
    std::vector<int> focusedScrolls;
    for (const auto& [minute, m] : minutes) {
        if (m.seconds >= o.minSecondsInMinute && m.scrolls > 0 && dominantCategory(m) == ActivityCategory::Focus) focusedScrolls.push_back(m.scrolls);
    }
    int threshold = o.scrollFloor;
    if (static_cast<int>(focusedScrolls.size()) >= o.baselineMinMinutes) {
        std::sort(focusedScrolls.begin(), focusedScrolls.end());
        const double median = focusedScrolls[focusedScrolls.size() / 2];
        threshold           = std::max(threshold, static_cast<int>(median * o.baselineRatio));
    }

    std::map<int, Verdict> verdicts;
    for (const auto& [minute, m] : minutes) {
        if (m.seconds < o.minSecondsInMinute) continue;
        const ActivityCategory c = dominantCategory(m);
        if (c == ActivityCategory::Focus || c == ActivityCategory::AiAssistant) continue;  // work is not doom-scrolling
        if (m.scrolls >= threshold && m.keys <= o.keyCeiling) verdicts[minute] = Verdict::Scrolling;
        else if (m.switches >= o.switchFloor) verdicts[minute] = Verdict::Hopping;
    }

    std::vector<DoomScrollRun> runs;
    for (auto kind : {DoomScrollKind::Scrolling, DoomScrollKind::TabHopping}) {
        const Verdict want = kind == DoomScrollKind::Scrolling ? Verdict::Scrolling : Verdict::Hopping;
        std::vector<int> hits;
        for (const auto& [minute, v] : verdicts) {
            if (v == want) hits.push_back(minute);  // std::map keeps them in order
        }

        std::size_t i = 0;
        while (i < hits.size()) {
            std::size_t j = i;
            while (j + 1 < hits.size() && hits[j + 1] - hits[j] - 1 <= o.maxGapMinutes) ++j;  // gap = minutes in between

            const int count = static_cast<int>(j - i + 1);
            if (count >= o.minRunMinutes) {
                DoomScrollRun r;
                r.kind        = kind;
                r.startMinute = hits[i];
                r.endMinute   = hits[j];
                r.minutes     = count;
                std::map<std::string, int> apps;
                std::array<int, kActivityCategoryCount> cats{};
                for (std::size_t k = i; k <= j; ++k) {
                    const Minute& m = minutes[hits[k]];
                    r.scrolls += m.scrolls;
                    r.keys += m.keys;
                    r.switches += m.switches;
                    for (const auto& [app, s] : m.byApp) apps[app] += s;
                    for (std::size_t c = 0; c < cats.size(); ++c) cats[c] += m.byCategory[c];
                }
                int best = 0;
                for (const auto& [app, s] : apps) {
                    if (s > best) {
                        best  = s;
                        r.app = app;
                    }
                }
                std::size_t bestCat = 0;
                for (std::size_t c = 0; c < cats.size(); ++c) {
                    if (cats[c] > cats[bestCat]) bestCat = c;
                }
                r.category = static_cast<ActivityCategory>(bestCat);
                runs.push_back(std::move(r));
            }
            i = j + 1;
        }
    }
    std::sort(runs.begin(), runs.end(), [](const DoomScrollRun& a, const DoomScrollRun& b) { return a.startMinute < b.startMinute; });
    return runs;
}

}  // namespace focus
