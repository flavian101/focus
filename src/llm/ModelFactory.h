#pragma once
#include <memory>
#include <string>

#include "core/LocalModel.h"
#include "core/ModelSettings.h"

namespace focus {

// Is the real engine (llama.cpp) part of this build? (cmake -DFOCUS_WITH_LLAMA=ON)
bool llamaAvailable();

struct ModelChoice {
    std::unique_ptr<LocalModel> model;  // never null: NullModel when there is nothing to run
    std::string note;                   // why it is NullModel, in a sentence for the settings page; empty when a model was made
};

// Builds the model the settings describe. Cheap: it checks the file exists and returns at once; the model itself is only loaded
// into memory the first time it is asked something (see LlamaModel). Never throws, never touches the network.
ModelChoice makeLocalModel(const ModelSettings& settings);

}  // namespace focus
