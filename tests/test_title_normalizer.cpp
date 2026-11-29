#include <doctest/doctest.h>

#include <utility>

#include "services/TitleNormalizer.h"

using namespace focus;

namespace {
std::string text(const char* process, const char* title) { return normalizeTitle(process, title).text; }
}  // namespace

TEST_CASE("titles: a browser's own name is dropped, whichever browser") {
    CHECK(text("chrome.exe", "Inbox - Mail - Google Chrome") == "Inbox - Mail");
    CHECK(text("msedge.exe", "Rust docs - Microsoft Edge") == "Rust docs");
    CHECK(text("firefox.exe", "Rust docs \xE2\x80\x94 Mozilla Firefox") == "Rust docs");   // Firefox uses an em dash
    CHECK(text("brave.exe", "Lecture 3 - YouTube - Brave") == "Lecture 3 - YouTube");
    CHECK(text("vivaldi.exe", "Docs - Vivaldi") == "Docs");
}

TEST_CASE("titles: Edge's tab count, profile name and invisible marks do not make a new entry") {
    CHECK(text("msedge.exe", "Design doc and 12 more pages - Work - Microsoft Edge") == "Design doc");
    CHECK(text("msedge.exe", "Design doc and 1 more page - Personal - Microsoft Edge") == "Design doc");
    CHECK(text("msedge.exe", "Design doc - Microsoft\xE2\x80\x8B Edge") == "Design doc");   // a zero width space inside "Microsoft Edge"
    CHECK(text("msedge.exe", "Design doc - Work - Microsoft Edge") == "Design doc - Work"); // a plain dash in a title is kept
}

TEST_CASE("titles: a page title that happens to say 'and 3 more' is not cut") {
    CHECK(text("chrome.exe", "Dogs and 3 more reasons to nap - Google Chrome") == "Dogs and 3 more reasons to nap");
}

TEST_CASE("titles: the tab count needs a real number") {
    CHECK(text("chrome.exe", "Salt and  more pages - Google Chrome") == "Salt and more pages");   // no number: nothing to strip
}

TEST_CASE("titles: unread counters and unsaved dots do not split one page into many") {
    CHECK(text("chrome.exe", "(3) Inbox - Mail - Google Chrome") == "Inbox - Mail");
    CHECK(text("chrome.exe", "(12) Inbox - Mail - Google Chrome") == "Inbox - Mail");
    CHECK(text("slack.exe", "(7) team-chat | Slack") == "team-chat | Slack");
    CHECK(text("code.exe", "\xE2\x97\x8F main.cpp - focus - Visual Studio Code") == "main.cpp - focus - Visual Studio Code");
    CHECK(text("code.exe", "(draft) notes") == "(draft) notes");                            // not a counter: kept
    CHECK(text("slack.exe", "(3)") == "(3)");                                                // nothing else to show: kept
}

TEST_CASE("titles: apps that are not browsers keep their own name in the title") {
    CHECK(text("code.exe", "main.cpp - focus - Visual Studio Code") == "main.cpp - focus - Visual Studio Code");
    CHECK(text("Chromeless.exe", "Notes - Google Chrome") == "Notes - Google Chrome");
}

TEST_CASE("titles: private windows are recognised and nothing is kept about them") {
    for (auto [process, title] : {std::pair{"chrome.exe", "New Incognito tab - Google Chrome"},
                                  std::pair{"msedge.exe", "Bank - [InPrivate] - Microsoft Edge"},
                                  std::pair{"firefox.exe", "Mail \xE2\x80\x94 Mozilla Firefox (Private Browsing)"},
                                  std::pair{"brave.exe", "Maps - Brave (Private)"},
                                  std::pair{"opera.exe", "Mail - [Private] - Opera"}}) {
        auto n = normalizeTitle(process, title);
        CHECK(n.privateWindow);
        CHECK(n.text.empty());
    }
}

TEST_CASE("titles: the word 'incognito' in a non-browser is just a word") {
    auto n = normalizeTitle("code.exe", "incognito.cpp - focus");
    CHECK_FALSE(n.privateWindow);
    CHECK(n.text == "incognito.cpp - focus");
}

TEST_CASE("titles: nothing to keep means an empty result") {
    CHECK(text("chrome.exe", "").empty());
    CHECK(text("chrome.exe", "   ").empty());
    CHECK(text("chrome.exe", "Google Chrome").empty());           // a new window with no page yet
    CHECK(text("chrome.exe", "New Tab - Google Chrome") == "New Tab");
}

TEST_CASE("titles: spaces are collapsed") {
    CHECK(text("code.exe", "  a    b\t c  ") == "a b c");
}

TEST_CASE("titles: a very long title is capped, and never in the middle of a character") {
    CHECK(text("code.exe", std::string(300, 'a').c_str()).size() == kMaxTitleBytes);

    std::string wide = "a";
    for (int i = 0; i < 50; ++i) wide += "\xE6\x97\xA5";           // 3-byte characters, so byte 120 falls inside one
    const auto capped = text("code.exe", wide.c_str());
    CHECK(capped.size() == 118);                                   // 1 + 39 whole characters, nothing cut in half
    CHECK((static_cast<unsigned char>(capped.back()) & 0xC0) == 0x80);   // it ends on the last byte of a whole character
}

TEST_CASE("titles: the same page is the same entry however many times it is seen") {
    CHECK(text("chrome.exe", "(1) Inbox - Mail - Google Chrome") == text("chrome.exe", "(9) Inbox - Mail  - Google Chrome"));
    CHECK(text("msedge.exe", "Plan and 2 more pages - A - Microsoft Edge") == text("msedge.exe", "Plan and 14 more pages - B - Microsoft Edge"));
}
