#include "llm/ModelFactory.h"

#include <filesystem>
#include <system_error>

#ifdef FOCUS_WITH_LLAMA
#include "llm/LlamaModel.h"
#endif

namespace focus {

bool llamaAvailable() {
#ifdef FOCUS_WITH_LLAMA
    return true;
#else
    return false;
#endif
}

ModelChoice makeLocalModel(const ModelSettings& settings) {
    ModelChoice choice;
    choice.model = std::make_unique<NullModel>();
    if (settings.path.empty()) return choice;  // no model chosen: the default, and not a problem

#ifndef FOCUS_WITH_LLAMA
    choice.note = "This build of Focus does not include llama.cpp. Configure with -DFOCUS_WITH_LLAMA=ON to use a model.";
    return choice;
#else
    std::error_code ec;
    const std::u8string utf8(settings.path.begin(), settings.path.end());  // the path is UTF-8, also on Windows
    const std::filesystem::path path(utf8);
    if (!std::filesystem::is_regular_file(path, ec)) {
        choice.note = "The model file was not found. Check the path in Settings.";
        return choice;
    }
    choice.model = std::make_unique<LlamaModel>(settings);
    return choice;
#endif
}

}  // namespace focus
