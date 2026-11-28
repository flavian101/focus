#include "services/ActivityClassifier.h"

#include "services/TitleNormalizer.h"

#include <algorithm>
#include <array>
#include <string_view>

namespace focus {

namespace {

std::string lowerAscii(std::string_view in) {
    std::string out(in);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
}

// Browsers only show the ACTIVE tab's title, which is exactly what we want to match on.
constexpr std::array<std::string_view, 6> kBrowsers = {"chrome", "msedge", "firefox", "brave", "opera", "vivaldi"};

constexpr std::array<std::string_view, 6> kAiSites = {"chatgpt", "claude", "gemini", "perplexity", "deepseek", "copilot"};
constexpr std::array<std::string_view, 2> kAiApps = {"claude", "chatgpt"};

constexpr std::array<std::string_view, 8> kDistractionSites = {
    "youtube", "netflix", "reddit", "tiktok", "instagram", "facebook", "twitch", "twitter"};

constexpr std::array<std::string_view, 12> kFocusApps = {
    "code", "devenv", "clion64", "rider64", "idea64", "pycharm64",
    "windowsterminal", "wt", "cmd", "powershell", "pwsh", "notepad++"};

}  // namespace

std::string normalizedProcessName(std::string_view name) {
    std::string s = lowerAscii(name);
    constexpr std::string_view kExe = ".exe";
    if (s.size() >= kExe.size() && s.compare(s.size() - kExe.size(), kExe.size(), kExe) == 0) {
        s.resize(s.size() - kExe.size());
    }
    return s;
}

bool isBrowserProcess(std::string_view processName) {
    const std::string name = normalizedProcessName(processName);
    return std::find(kBrowsers.begin(), kBrowsers.end(), name) != kBrowsers.end();
}

ActivityClassifier::ActivityClassifier(std::vector<ActivityRule> rules) : rules_(std::move(rules)) {
    // Normalize once up front so classify() can compare cheaply.
    for (auto& r : rules_) {
        r.process       = normalizedProcessName(r.process);
        r.titleContains = lowerAscii(r.titleContains);
    }
}

void ActivityClassifier::setTitleRules(const std::vector<TitleRule>& rules) {
    titleRules_.clear();
    for (const auto& r : rules) {
        if (!r.app.empty() && !r.title.empty() && r.category != ActivityCategory::Away) titleRules_[{r.app, r.title}] = r.category;
    }
}

ActivityCategory ActivityClassifier::classify(const ForegroundWindow& window) const {
    const std::string process = normalizedProcessName(window.processName);
    const std::string title   = lowerAscii(window.title);

    if (!titleRules_.empty()) {
        const NormalizedTitle page = normalizeTitle(window.processName, window.title);
        if (!page.privateWindow && !page.text.empty()) {
            const auto rule = titleRules_.find({process, page.text});
            if (rule != titleRules_.end()) return rule->second;  // the user pointed at this very page
        }
    }

    ActivityCategory fromRules = ActivityCategory::Neutral;
    for (const auto& r : rules_) {
        if (r.process.empty() && r.titleContains.empty()) continue;
        if (!r.process.empty() && r.process != process) continue;
        if (!r.titleContains.empty() && title.find(r.titleContains) == std::string::npos) continue;
        fromRules = r.category;
        break;
    }

    const auto custom = overrides_.find(process);
    if (custom == overrides_.end()) return fromRules;
    if (isBrowserProcess(process) && fromRules != ActivityCategory::Neutral) return fromRules;  // keep AI / distraction tabs
    return custom->second;
}

std::vector<ActivityRule> ActivityClassifier::defaultRules() {
    std::vector<ActivityRule> rules;

    // 1) AI assistants: native apps, then browser tabs.
    for (auto app : kAiApps) {
        rules.push_back({ActivityCategory::AiAssistant, std::string(app), ""});
    }
    for (auto browser : kBrowsers) {
        for (auto site : kAiSites) {
            rules.push_back({ActivityCategory::AiAssistant, std::string(browser), std::string(site)});
        }
    }
    // 2) Distractions in browsers.
    for (auto browser : kBrowsers) {
        for (auto site : kDistractionSites) {
            rules.push_back({ActivityCategory::Distraction, std::string(browser), std::string(site)});
        }
    }
    // 3) Tools you chose for the job.
    for (auto app : kFocusApps) {
        rules.push_back({ActivityCategory::Focus, std::string(app), ""});
    }
    return rules;
}

}  // namespace focus
