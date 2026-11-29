#include "core/TitleTracker.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace focus {

void TitleTracker::creditPrevious(Clock::time_point now, const SampleSignals& engagement) {
    if (!prev_ || !prev_->hasTitle) return;
    const auto gap     = now - prev_->time;
    const auto elapsed = std::min<Clock::duration>(gap, options_.maxGap);
    const int seconds  = static_cast<int>(std::lround(std::chrono::duration<double>(elapsed).count()));
    if (seconds <= 0) return;

    // The interval being credited starts `elapsed` before now. After a long gap that is not the previous sample's time.
    const auto start = now - elapsed;
    Entry& e = entries_[prev_->key];
    if (e.firstSeen == Clock::time_point{}) e.firstSeen = start;
    // Not qualified, and first seen too long ago: start measuring again rather than add up seconds spread over hours.
    if (!e.promoted && start - e.firstSeen > options_.window) {
        e.windowSeconds = 0;
        e.unsaved       = Counts{};
        e.firstSeen     = start;
    }

    Counts c;
    c.seconds = seconds;
    if (gap <= options_.maxGap) {  // engagement only describes a normal interval, as in ActivityTracker
        c.active = engagement.input ? seconds : 0;
        c.scroll = engagement.scrollEvents;
        c.keys   = engagement.keyEvents;
        c.clicks = engagement.clickEvents;
    }
    e.unsaved.seconds += c.seconds;
    e.unsaved.active += c.active;
    e.unsaved.scroll += c.scroll;
    e.unsaved.keys += c.keys;
    e.unsaved.clicks += c.clicks;
    e.windowSeconds += seconds;
    if (!e.promoted && e.windowSeconds >= options_.dwell.count()) e.promoted = true;

    credits_.push_back({prev_->key, c, now});
    trimCredits(now);
}

void TitleTracker::trimCredits(Clock::time_point now) {
    while (!credits_.empty() && now - credits_.front().at >= options_.holdBack) credits_.pop_front();
}

void TitleTracker::record(Clock::time_point now, const std::string& day, ActivityCategory category, const std::string& app,
                          const std::string& title, const SampleSignals& engagement) {
    creditPrevious(now, engagement);

    Sample next;
    next.time     = now;
    next.hasTitle = !title.empty();
    if (next.hasTitle) {
        next.key = makeKey(day, app, title, category);
        // Coming back to a title (or arriving at it) is a visit, whether or not it ever qualifies.
        if (!prev_ || !prev_->hasTitle || prev_->away || prev_->key != next.key) {
            Entry& e = entries_[next.key];
            if (e.firstSeen == Clock::time_point{}) e.firstSeen = now;
            ++e.unsaved.visits;
        }
    }
    prev_ = std::move(next);
}

void TitleTracker::recordAway(Clock::time_point now, std::chrono::seconds idleFor) {
    const bool alreadyAway = prev_ && prev_->away;
    creditPrevious(now, SampleSignals{});

    if (!alreadyAway) {
        // Without input the foreground cannot have changed, so the idle stretch went to the newest credits.
        int remaining = static_cast<int>(idleFor.count());
        for (auto it = credits_.rbegin(); it != credits_.rend() && remaining > 0; ++it) {
            const int take = std::min(remaining, it->counts.seconds);
            if (take <= 0) continue;
            auto found = entries_.find(it->key);
            if (found != entries_.end()) {
                Entry& e = found->second;
                e.unsaved.seconds = std::max(e.unsaved.seconds - take, 0);
                e.unsaved.active  = std::min(e.unsaved.active, e.unsaved.seconds);  // input cannot cover more than is left
                e.windowSeconds   = std::max(e.windowSeconds - take, 0);
            }
            it->counts.seconds -= take;
            it->counts.active = std::min(it->counts.active, it->counts.seconds);
            remaining -= take;
        }
        credits_.erase(std::remove_if(credits_.begin(), credits_.end(), [](const Credit& c) { return c.counts.seconds <= 0; }),
                       credits_.end());
    }
    Sample away;
    away.time = now;
    away.away = true;
    prev_     = std::move(away);
}

void TitleTracker::forget() {
    prev_.reset();
    credits_.clear();  // nothing left to take back, so nothing needs holding back either
}

TitleTracker::Counts TitleTracker::heldBack(const Key& key) const {
    Counts held;
    for (const auto& c : credits_) {
        if (c.key != key) continue;
        held.seconds += c.counts.seconds;
        held.active += c.counts.active;
        held.scroll += c.counts.scroll;
        held.keys += c.counts.keys;
        held.clicks += c.counts.clicks;
    }
    return held;
}

std::vector<TitleSlice> TitleTracker::drain(bool all, Clock::time_point now) {
    std::vector<TitleSlice> out;
    for (auto it = entries_.begin(); it != entries_.end();) {
        auto& [key, e] = *it;
        const bool isCurrent = prev_ && prev_->hasTitle && prev_->key == key;

        if (e.promoted) {
            const Counts held = all ? Counts{} : heldBack(key);
            const int seconds = e.unsaved.seconds - held.seconds;
            if (seconds > 0) {
                TitleSlice s;
                s.day           = std::get<0>(key);
                s.app           = std::get<1>(key);
                s.title         = std::get<2>(key);
                s.category      = static_cast<ActivityCategory>(std::get<3>(key));
                s.seconds       = seconds;
                s.activeSeconds = std::clamp(e.unsaved.active - held.active, 0, seconds);
                s.scrollEvents  = std::max(e.unsaved.scroll - held.scroll, 0);
                s.keyEvents     = std::max(e.unsaved.keys - held.keys, 0);
                s.clickEvents   = std::max(e.unsaved.clicks - held.clicks, 0);
                s.visits        = e.unsaved.visits;
                e.unsaved.seconds -= seconds;  // what is being handed over is no longer waiting to be saved
                e.unsaved.active -= s.activeSeconds;
                e.unsaved.scroll -= s.scrollEvents;
                e.unsaved.keys -= s.keyEvents;
                e.unsaved.clicks -= s.clickEvents;
                e.unsaved.visits = 0;
                out.push_back(std::move(s));
            }
        }

        // Tidy up: a title that never qualified and has gone stale, or a saved one from an earlier day.
        const bool stale = !e.promoted && !isCurrent && now - e.firstSeen > options_.window;
        const bool settled = e.promoted && !isCurrent && e.unsaved.seconds == 0 && heldBack(key).seconds == 0 &&
                             prev_ && std::get<0>(key) != std::get<0>(prev_->key);
        if (stale || (settled && e.unsaved.visits == 0)) it = entries_.erase(it);
        else ++it;
    }
    return out;
}

std::vector<TitleSlice> TitleTracker::takeFlushable(Clock::time_point now) {
    trimCredits(now);
    return drain(false, now);
}

std::vector<TitleSlice> TitleTracker::takeAll() {
    credits_.clear();  // everything is being saved now, so there is nothing left to take back
    return drain(true, prev_ ? prev_->time : Clock::time_point{});
}

std::vector<TitleSlice> TitleTracker::pending() const {
    std::vector<TitleSlice> out;
    for (const auto& [key, e] : entries_) {
        if (!e.promoted || e.unsaved.seconds <= 0) continue;
        TitleSlice s;
        s.day           = std::get<0>(key);
        s.app           = std::get<1>(key);
        s.title         = std::get<2>(key);
        s.category      = static_cast<ActivityCategory>(std::get<3>(key));
        s.seconds       = e.unsaved.seconds;
        s.activeSeconds = std::min(e.unsaved.active, e.unsaved.seconds);
        s.visits        = e.unsaved.visits;
        s.scrollEvents  = e.unsaved.scroll;
        s.keyEvents     = e.unsaved.keys;
        s.clickEvents   = e.unsaved.clicks;
        out.push_back(std::move(s));
    }
    return out;
}

void TitleTracker::discardDay(const std::string& day) {
    for (auto it = entries_.begin(); it != entries_.end();) {
        if (std::get<0>(it->first) == day) it = entries_.erase(it);
        else ++it;
    }
    credits_.erase(std::remove_if(credits_.begin(), credits_.end(), [&](const Credit& c) { return std::get<0>(c.key) == day; }),
                   credits_.end());
    if (prev_ && prev_->hasTitle && std::get<0>(prev_->key) == day) prev_.reset();
}

void TitleTracker::discardApp(const std::string& app) {
    for (auto it = entries_.begin(); it != entries_.end();) {
        if (std::get<1>(it->first) == app) it = entries_.erase(it);
        else ++it;
    }
    credits_.erase(std::remove_if(credits_.begin(), credits_.end(), [&](const Credit& c) { return std::get<1>(c.key) == app; }),
                   credits_.end());
    if (prev_ && prev_->hasTitle && std::get<1>(prev_->key) == app) prev_.reset();
}

void TitleTracker::recategorize(const std::string& day, const std::string& app, const std::string& title, ActivityCategory to) {
    const int target = static_cast<int>(to);
    std::vector<std::pair<Key, Entry>> moved;
    for (auto it = entries_.begin(); it != entries_.end();) {
        const auto& key = it->first;
        if (std::get<0>(key) == day && std::get<1>(key) == app && std::get<2>(key) == title && std::get<3>(key) != target) {
            moved.emplace_back(key, it->second);
            it = entries_.erase(it);
        } else {
            ++it;
        }
    }
    for (auto& [key, entry] : moved) {
        Key relabelled   = key;
        std::get<3>(relabelled) = target;
        Entry& into      = entries_[relabelled];  // merges with what the title already had under the new label
        into.unsaved.seconds += entry.unsaved.seconds;
        into.unsaved.active += entry.unsaved.active;
        into.unsaved.scroll += entry.unsaved.scroll;
        into.unsaved.keys += entry.unsaved.keys;
        into.unsaved.clicks += entry.unsaved.clicks;
        into.unsaved.visits += entry.unsaved.visits;
        into.windowSeconds += entry.windowSeconds;
        into.promoted = into.promoted || entry.promoted;
        if (into.firstSeen == Clock::time_point{} || (entry.firstSeen != Clock::time_point{} && entry.firstSeen < into.firstSeen)) into.firstSeen = entry.firstSeen;
        if (prev_ && prev_->key == key) prev_->key = relabelled;  // the title in front now follows the new label
        for (auto& c : credits_) {
            if (c.key == key) c.key = relabelled;
        }
    }
}

}  // namespace focus
