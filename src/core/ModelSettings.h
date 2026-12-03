#pragma once
#include <algorithm>
#include <string>

namespace focus {

// Where the local model lives and how it is kept. Plain data: the controller stores it, the UI edits it, and src/llm turns it
// into a running model. Nothing here ever downloads anything: the user points at a .gguf file they chose and put there.
struct ModelSettings {
    // "Offload everything that fits" for gpuLayers. llama.cpp clamps a larger number to the model's real layer count.
    static constexpr int kAllLayers   = 999;
    static constexpr int kMinIdleMin  = 1;
    static constexpr int kMaxIdleMin  = 240;

    std::string path;         // the .gguf file; empty means no model (the default)
    bool keepLoaded = false;  // true: once loaded, stay in memory. false: load when needed, free after idleMinutes unused
    int idleMinutes = 5;      // only used when keepLoaded is false
    int gpuLayers   = 0;      // 0 = run on the CPU, weights in RAM. >0 = that many layers in VRAM (kAllLayers = all)

    // Works only if llama.cpp was built with a GPU backend (Vulkan, CUDA, ...); on a CPU-only build the number is ignored.
    bool usesGpu() const { return gpuLayers > 0; }

    bool operator==(const ModelSettings&) const = default;
};

// A damaged or hand-edited setting must never produce a nonsense value: clamp, do not reject.
inline ModelSettings sanitized(ModelSettings s) {
    // surrounding whitespace and the quotes Windows adds when a path is copied with "Copy as path"
    auto trim = [](std::string& t) {
        auto bad = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '"'; };
        while (!t.empty() && bad(t.back())) t.pop_back();
        std::size_t i = 0;
        while (i < t.size() && bad(t[i])) ++i;
        t.erase(0, i);
    };
    trim(s.path);
    s.idleMinutes = std::clamp(s.idleMinutes, ModelSettings::kMinIdleMin, ModelSettings::kMaxIdleMin);
    s.gpuLayers   = std::clamp(s.gpuLayers, 0, ModelSettings::kAllLayers);
    return s;
}

}  // namespace focus
