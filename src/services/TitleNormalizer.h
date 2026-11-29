#pragma once
#include <cstddef>
#include <string>
#include <string_view>

namespace focus {

// A window title reduced to the part that says WHAT you were looking at, so the same page is the same entry
// every time: "(3) Inbox - Mail - Google Chrome" and "(7) Inbox - Mail - Google Chrome" both become "Inbox - Mail".
struct NormalizedTitle {
    std::string text;           // empty when there is nothing worth keeping (no title, or a private window)
    bool privateWindow = false; // an incognito / InPrivate / private-browsing window: record nothing about it
};

// Pure and cheap, so it can run on every sample. What it does:
//  * browsers: drops the browser's own name ("... - Google Chrome", "... - Microsoft Edge", "... - Mozilla Firefox"),
//    Edge's "and 3 more pages" tab count and profile name, and notices private windows;
//  * every app: drops invisible marks, leading unread counters like "(3) " and unsaved dots, collapses spaces,
//    and caps the length so one enormous title cannot bloat the database.
// It never invents text: what comes back is always a piece of the original title.
NormalizedTitle normalizeTitle(std::string_view processName, std::string_view title);

constexpr std::size_t kMaxTitleBytes = 120;

// Apps whose window titles are NEVER recorded, whatever the tracking level or the user's own list: password managers
// and authenticators, whose titles can name accounts and sites. Takes a normalised app name ("keepass").
bool titleNeverRecorded(std::string_view normalizedApp);

}  // namespace focus
