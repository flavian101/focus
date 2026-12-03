#pragma once
#include <memory>
#include <string>

#include "core/LocalModel.h"
#include "core/ModelSettings.h"

namespace focus {

// A LocalModel backed by llama.cpp, running a GGUF file the user chose. Only built with -DFOCUS_WITH_LLAMA=ON.
//
//  * Nothing leaves the machine: llama.cpp is built without its network code and this class opens exactly one file, the one in
//    ModelSettings::path. It never downloads anything.
//  * Loaded on demand: constructing it only looks at the file. The weights are read the first time label() is called (on the
//    caller's worker thread), and are freed again after ModelSettings::idleMinutes without a question, unless keepLoaded is set.
//    ready() is cheap and never loads, so the UI thread can ask it at any time.
//  * RAM or VRAM: gpuLayers == 0 keeps the weights in RAM and computes on the CPU. gpuLayers > 0 puts that many layers in VRAM,
//    if llama.cpp was built with a GPU backend.
//  * Answers are constrained by labelGrammar(), so the output is always one of the allowed answers; see core/LabelPrompt.h.
class LlamaModel final : public LocalModel {
public:
    explicit LlamaModel(ModelSettings settings);
    ~LlamaModel() override;
    LlamaModel(const LlamaModel&)            = delete;
    LlamaModel& operator=(const LlamaModel&) = delete;

    std::string name() const override;     // "llama:<file name> (<size>)": a different file is a different model
    bool ready() const override;           // the file was there and has not failed to load; says nothing about being in memory
    std::string problem() const override;  // e.g. "llama.cpp could not load this file (is it a GGUF model?)"
    std::optional<LabelVerdict> label(const PageFacts& page, const ModelContext& context) override;

    bool loaded() const;  // currently in memory (tests, and the settings page if it wants to show it)

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace focus
