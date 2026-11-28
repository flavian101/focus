#include <doctest/doctest.h>

#include "services/ActivityClassifier.h"
#include "services/TitleNormalizer.h"

using namespace focus;
using Cat = ActivityCategory;

namespace {
ForegroundWindow page(const char* process, const char* title) { return ForegroundWindow{process, title}; }
}  // namespace

TEST_CASE("page rules: the built-in guess is wrong for one video, and one correction fixes just that video") {
    ActivityClassifier c;
    const auto lecture = page("chrome.exe", "How to use Claude - YouTube - Google Chrome");
    CHECK(c.classify(lecture) == Cat::AiAssistant);                       // "claude" in the title: the guess

    c.setTitleRules({{"chrome", "How to use Claude - YouTube", Cat::Focus}});
    CHECK(c.classify(lecture) == Cat::Focus);                             // the user said: this one is work
    CHECK(c.classify(page("chrome.exe", "Claude - Google Chrome")) == Cat::AiAssistant);            // the real assistant is untouched
    CHECK(c.classify(page("chrome.exe", "Funny cats - YouTube - Google Chrome")) == Cat::Distraction); // so is everything else
}

TEST_CASE("page rules: the same page matches however many unread messages its title claims") {
    ActivityClassifier c;
    c.setTitleRules({{"chrome", "Inbox - Mail", Cat::Focus}});
    CHECK(c.classify(page("chrome.exe", "(3) Inbox - Mail - Google Chrome")) == Cat::Focus);
    CHECK(c.classify(page("chrome.exe", "(41) Inbox - Mail - Google Chrome")) == Cat::Focus);
    CHECK(c.classify(page("Chrome.exe", "Inbox - Mail - Google Chrome")) == Cat::Focus);               // however the process is written
}

TEST_CASE("page rules: a page rule beats an app rule, including the browser exception") {
    ActivityClassifier c;
    c.setOverrides({{"chrome", Cat::Focus}});                              // "chrome is work", but AI/distraction tabs still show
    const auto video = page("chrome.exe", "Funny cats - YouTube - Google Chrome");
    CHECK(c.classify(video) == Cat::Distraction);                          // the browser exception keeps the feed a distraction
    c.setTitleRules({{"chrome", "Funny cats - YouTube", Cat::Neutral}});
    CHECK(c.classify(video) == Cat::Neutral);                              // but the user pointed at this very video
}

TEST_CASE("page rules: another app with the same title is not affected") {
    ActivityClassifier c;
    c.setTitleRules({{"chrome", "Docs", Cat::Focus}});
    CHECK(c.classify(page("msedge.exe", "Docs - Microsoft Edge")) == Cat::Neutral);
    CHECK(c.classify(page("chrome.exe", "Docs - Google Chrome")) == Cat::Focus);
}

TEST_CASE("page rules: a private window is never matched, whatever it is called") {
    ActivityClassifier c;
    c.setTitleRules({{"chrome", "Funny cats - YouTube", Cat::Focus}});
    CHECK(c.classify(page("chrome.exe", "Funny cats - YouTube - Google Chrome (Incognito)")) != Cat::Focus);
}

TEST_CASE("page rules: setting a new list replaces the old one, and an empty list changes nothing") {
    ActivityClassifier c;
    const auto video = page("chrome.exe", "Funny cats - YouTube - Google Chrome");
    c.setTitleRules({{"chrome", "Funny cats - YouTube", Cat::Focus}});
    CHECK(c.classify(video) == Cat::Focus);
    c.setTitleRules({{"chrome", "Something else", Cat::Focus}});
    CHECK(c.classify(video) == Cat::Distraction);                         // the old rule is gone
    c.setTitleRules({});
    CHECK(c.classify(video) == Cat::Distraction);
}

TEST_CASE("page rules: unusable rules are ignored instead of matching everything") {
    ActivityClassifier c;
    c.setTitleRules({{"", "Docs", Cat::Focus}, {"chrome", "", Cat::Focus}, {"chrome", "Docs", Cat::Away}});
    CHECK(c.classify(page("chrome.exe", "Docs - Google Chrome")) == Cat::Neutral);
    CHECK(c.classify(page("chrome.exe", "Google Chrome")) == Cat::Neutral);
}

TEST_CASE("titles never recorded: password managers and authenticators, by their normalised name") {
    for (auto app : {"keepass", "keepassxc", "1password", "bitwarden", "lastpass", "dashlane", "enpass", "roboform", "nordpass",
                     "protonpass", "authy"}) {
        CHECK(titleNeverRecorded(app));
    }
    for (auto app : {"chrome", "code", "slack", "keepassdemo", ""}) CHECK_FALSE(titleNeverRecorded(app));
}
