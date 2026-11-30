#pragma once
#include <atomic>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "core/LocalModel.h"

namespace focus {

// A model that answers from a script instead of thinking: "if the title contains X, say Y". For tests and demos, and to
// develop everything around a model before a real one is plugged in. It records what it was asked, so a test can check
// both what the app does with an answer and what it asked in the first place.
// Safe to call from a worker thread while the test reads it from another.
class ScriptedModel final : public LocalModel {
public:
    explicit ScriptedModel(std::string name = "scripted") : name_(std::move(name)) {}

    // The first rule whose text appears in the title (ignoring case) decides. No rule matches: "cannot tell".
    ScriptedModel& when(std::string titleContains, ActivityCategory category, double confidence = kHigh) {
        std::lock_guard<std::mutex> lock(mutex_);
        rules_.push_back({lower(std::move(titleContains)), category, confidence});
        return *this;
    }
    void setReady(bool ready) { ready_ = ready; }
    void setName(std::string name) {
        std::lock_guard<std::mutex> lock(mutex_);
        name_ = std::move(name);
    }

    int calls() const { return calls_; }
    std::vector<PageFacts> seen() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return seen_;
    }
    ModelContext lastContext() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return lastContext_;
    }

    std::string name() const override {
        std::lock_guard<std::mutex> lock(mutex_);
        return name_;
    }
    bool ready() const override { return ready_; }
    std::optional<LabelVerdict> label(const PageFacts& page, const ModelContext& context) override {
        std::lock_guard<std::mutex> lock(mutex_);
        ++calls_;
        seen_.push_back(page);
        lastContext_ = context;
        const std::string title = lower(page.title);
        for (const auto& r : rules_) {
            if (title.find(r.text) != std::string::npos) return LabelVerdict{r.category, r.confidence};
        }
        return std::nullopt;
    }

private:
    static constexpr double kHigh = 0.9;
    struct Rule {
        std::string text;
        ActivityCategory category;
        double confidence;
    };
    static std::string lower(std::string s) {
        for (char& c : s) {
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        }
        return s;
    }

    mutable std::mutex mutex_;
    std::string name_;
    std::vector<Rule> rules_;
    std::vector<PageFacts> seen_;
    ModelContext lastContext_;
    std::atomic<int> calls_{0};
    std::atomic<bool> ready_{true};
};

}  // namespace focus
