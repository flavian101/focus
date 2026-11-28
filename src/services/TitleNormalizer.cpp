#include "services/TitleNormalizer.h"

#include <algorithm>
#include <array>

#include "services/ActivityClassifier.h"  // isBrowserProcess

namespace focus {

namespace {

std::string lowerAscii(std::string_view in) {
    std::string out(in);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
}

bool isSpace(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }

void trim(std::string& s) {
    while (!s.empty() && isSpace(s.back())) s.pop_back();
    std::size_t i = 0;
    while (i < s.size() && isSpace(s[i])) ++i;
    s.erase(0, i);
}

void eraseAll(std::string& s, std::string_view needle) {
    for (std::size_t pos = s.find(needle); pos != std::string::npos; pos = s.find(needle, pos)) s.erase(pos, needle.size());
}

// Browsers (Edge especially) put invisible marks inside their own name, which would stop it from matching.
void removeInvisibleMarks(std::string& s) {
    eraseAll(s, "\xE2\x80\x8B");  // zero width space
    eraseAll(s, "\xE2\x80\x8E");  // left-to-right mark
    eraseAll(s, "\xE2\x80\x8F");  // right-to-left mark
    eraseAll(s, "\xEF\xBB\xBF");  // byte order mark
}

constexpr std::array<std::string_view, 7> kBrowserNames = {"google chrome", "microsoft edge", "mozilla firefox", "brave",
                                                          "opera",         "vivaldi",        "chromium"};

constexpr std::array<std::string_view, 5> kPrivateMarkers = {"incognito", "inprivate", "private browsing", "(private)", "[private]"};

// "Title - Google Chrome": find the last separator and see whether what follows is a browser's name.
bool stripBrowserName(std::string& s) {
    const std::string lower = lowerAscii(s);
    constexpr std::array<std::string_view, 3> kSeparators = {" - ", " \xE2\x80\x94 ", " \xE2\x80\x93 "};  // hyphen, em dash, en dash
    std::size_t cut = std::string::npos, sepLen = 0;
    for (auto sep : kSeparators) {
        const auto pos = lower.rfind(sep);
        if (pos != std::string::npos && (cut == std::string::npos || pos > cut)) {
            cut    = pos;
            sepLen = sep.size();
        }
    }
    if (cut == std::string::npos) return false;
    std::string tail = lower.substr(cut + sepLen);
    trim(tail);
    if (std::find(kBrowserNames.begin(), kBrowserNames.end(), tail) == kBrowserNames.end()) return false;
    s.erase(cut);
    return true;
}

// Edge: "Title and 3 more pages - Personal". Everything from " and N more page(s)" on is the tab count and the profile.
void stripEdgeTabCount(std::string& s) {
    const std::string lower = lowerAscii(s);
    for (std::size_t pos = lower.rfind(" and "); pos != std::string::npos; pos = pos == 0 ? std::string::npos : lower.rfind(" and ", pos - 1)) {
        std::size_t i = pos + 5;
        const std::size_t digits = i;
        while (i < lower.size() && lower[i] >= '0' && lower[i] <= '9') ++i;
        if (i == digits) continue;
        constexpr std::string_view kMore = " more page";
        if (lower.compare(i, kMore.size(), kMore) != 0) continue;
        i += kMore.size();
        if (i < lower.size() && lower[i] == 's') ++i;
        if (i == lower.size() || lower.compare(i, 3, " - ") == 0) {
            s.erase(pos);
            return;
        }
    }
}

// "(3) " unread counters and "● " / "• " unsaved dots at the start.
void stripLeadingMarkers(std::string& s) {
    for (bool again = true; again;) {
        again = false;
        trim(s);
        if (s.size() > 3 && s[0] == '(') {
            std::size_t i = 1;
            while (i < s.size() && s[i] >= '0' && s[i] <= '9') ++i;
            if (i > 1 && i < s.size() && s[i] == ')') {
                s.erase(0, i + 1);
                again = true;
                continue;
            }
        }
        for (std::string_view dot : {std::string_view("\xE2\x97\x8F"), std::string_view("\xE2\x80\xA2")}) {  // ● •
            if (s.compare(0, dot.size(), dot) == 0) {
                s.erase(0, dot.size());
                again = true;
            }
        }
    }
}

void collapseSpaces(std::string& s) {
    std::string out;
    out.reserve(s.size());
    bool space = false;
    for (char c : s) {
        if (isSpace(c)) {
            space = true;
            continue;
        }
        if (space && !out.empty()) out.push_back(' ');
        space = false;
        out.push_back(c);
    }
    s = std::move(out);
}

void capLength(std::string& s) {
    if (s.size() <= kMaxTitleBytes) return;
    std::size_t n = kMaxTitleBytes;
    while (n > 0 && (static_cast<unsigned char>(s[n]) & 0xC0) == 0x80) --n;  // never cut a multi-byte character in half
    s.resize(n);
    trim(s);
}

}  // namespace

NormalizedTitle normalizeTitle(std::string_view processName, std::string_view rawTitle) {
    NormalizedTitle out;
    std::string s(rawTitle);
    removeInvisibleMarks(s);
    trim(s);

    const bool browser = isBrowserProcess(processName);
    if (browser) {
        const std::string lower = lowerAscii(s);
        for (auto marker : kPrivateMarkers) {
            if (lower.find(marker) != std::string::npos) {
                out.privateWindow = true;  // a false alarm only means a page is not recorded, which is the safe direction
                return out;
            }
        }
        if (stripBrowserName(s)) stripEdgeTabCount(s);
        else if (std::find(kBrowserNames.begin(), kBrowserNames.end(), lowerAscii(s)) != kBrowserNames.end()) s.clear();  // just "Google Chrome"
    }

    stripLeadingMarkers(s);
    collapseSpaces(s);
    capLength(s);
    out.text = std::move(s);
    return out;
}

bool titleNeverRecorded(std::string_view normalizedApp) {
    static constexpr std::array<std::string_view, 11> kNever = {"keepass",  "keepassxc", "1password", "bitwarden", "lastpass", "dashlane",
                                                                "enpass",   "roboform",  "nordpass",  "protonpass", "authy"};
    return std::find(kNever.begin(), kNever.end(), normalizedApp) != kNever.end();
}

}  // namespace focus
