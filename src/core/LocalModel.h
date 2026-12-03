#pragma once
#include <optional>
#include <string>

#include "core/Activity.h"

namespace focus {

// What a page looks like to the model. Apart from the (already stored, already normalised) title, only numbers: it never
// sees page content, typed text or anything the app does not already keep.
struct PageFacts {
    std::string app;                                   // normalised app name ("chrome")
    std::string title;                                 // normalised title ("How to use Claude - YouTube")
    ActivityCategory current = ActivityCategory::Neutral;  // what it is labelled now
    double minutes          = 0;                       // time spent on it
    double activeShare      = 0;                       // 0..1: share of that time with keyboard or mouse input
    double scrollsPerMinute = 0;                       // 0 when scrolls are not counted
    int visits              = 0;                       // how many times you came back to it
};

// What the user has told the app about themselves, so "docs" can be told from "docs for fun".
struct ModelContext {
    std::string role;     // "software engineering intern"
    std::string purpose;  // "Mostly coding. Browser is for docs and research."
};

// The model's opinion of one page, and how sure it is (0..1).
struct LabelVerdict {
    ActivityCategory category = ActivityCategory::Neutral;
    double confidence         = 0;
};

// A local language model that can label a page. The app only ever talks to this interface, so the real thing (llama.cpp),
// a test double, or "no model installed" are interchangeable.
//
// Rules for implementations:
//  * Nothing leaves the machine. No network code, no telemetry; the title and the user's own words are private.
//  * label() never throws: "cannot tell" is std::nullopt.
//  * label() can take seconds, so the caller runs it on a worker thread and never on the UI thread. It must be safe to
//    call from one thread while another thread reads name() and ready().
class LocalModel {
public:
    virtual ~LocalModel() = default;

    // Identifies the model and its version. A verdict is remembered together with this, so installing a different model
    // makes the app ask again where the old one was unsure.
    virtual std::string name() const = 0;
    // Able to answer. A model that loads on demand is ready before it is loaded: ready() must be cheap and must never load, because
    // the UI thread asks it. It turns false when the model turns out to be unusable (the file is gone, loading failed).
    virtual bool ready() const = 0;
    // Why the model is not usable, in a sentence for the settings page; empty when there is no problem. Cheap, thread-safe.
    virtual std::string problem() const { return {}; }
    virtual std::optional<LabelVerdict> label(const PageFacts& page, const ModelContext& context) = 0;
};

// No model installed: never ready, never answers. The default, so nothing happens until the user chooses a model.
class NullModel final : public LocalModel {
public:
    std::string name() const override { return "none"; }
    bool ready() const override { return false; }
    std::optional<LabelVerdict> label(const PageFacts&, const ModelContext&) override { return std::nullopt; }
};

}  // namespace focus
