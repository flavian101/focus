#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>

#include "controller/SessionController.h"
#include "core/ActivitySource.h"
#include "core/ModelSettings.h"
#include "llm/ModelFactory.h"
#include "storage/Migrations.h"

using namespace focus;

namespace {

struct Rig {
    Database db = [] {
        auto d = Database::open(":memory:");
        migrate(d);
        return d;
    }();
    NullActivitySource source;
    SessionController controller{db, source, Configuration::defaults()};
};

}  // namespace

TEST_CASE("model settings: the defaults mean no model, loaded on demand, on the CPU") {
    const ModelSettings s;
    CHECK(s.path.empty());
    CHECK_FALSE(s.keepLoaded);
    CHECK_FALSE(s.usesGpu());
    CHECK(s.idleMinutes == 5);
}

TEST_CASE("model settings: values are clamped and a copied path is tidied, never rejected") {
    ModelSettings s;
    s.path        = "  \"C:\\models\\small.gguf\"  ";  // what \"Copy as path\" gives on Windows
    s.idleMinutes = 0;
    s.gpuLayers   = -4;
    s                = sanitized(s);
    CHECK(s.path == "C:\\models\\small.gguf");
    CHECK(s.idleMinutes == ModelSettings::kMinIdleMin);
    CHECK(s.gpuLayers == 0);

    s.idleMinutes = 100000;
    s.gpuLayers   = 100000;
    s             = sanitized(s);
    CHECK(s.idleMinutes == ModelSettings::kMaxIdleMin);
    CHECK(s.gpuLayers == ModelSettings::kAllLayers);
}

TEST_CASE("model settings: a fresh controller has no model chosen") {
    Rig rig;
    CHECK(rig.controller.modelSettings() == ModelSettings{});
}

TEST_CASE("model settings: they are saved, clamped, and survive a restart") {
    Rig rig;
    ModelSettings s;
    s.path        = "D:/models/qwen.gguf";
    s.keepLoaded  = true;
    s.idleMinutes = 15;
    s.gpuLayers   = ModelSettings::kAllLayers;
    rig.controller.setModelSettings(s);

    SessionController reopened(rig.db, rig.source, Configuration::defaults());
    CHECK(reopened.modelSettings() == s);

    s.idleMinutes = 9999;  // out of range: clamped on the way in
    rig.controller.setModelSettings(s);
    CHECK(rig.controller.modelSettings().idleMinutes == ModelSettings::kMaxIdleMin);

    rig.controller.setModelSettings(ModelSettings{});  // "no model" is a setting too
    SessionController cleared(rig.db, rig.source, Configuration::defaults());
    CHECK(cleared.modelSettings().path.empty());
}

TEST_CASE("model factory: with no file chosen the model is NullModel and that is not a problem") {
    const auto choice = makeLocalModel(ModelSettings{});
    REQUIRE(choice.model);
    CHECK_FALSE(choice.model->ready());
    CHECK(choice.model->name() == "none");
    CHECK(choice.note.empty());
}

TEST_CASE("model factory: a file that is not there is explained, and nothing is ever asked") {
    ModelSettings s;
    s.path            = (std::filesystem::temp_directory_path() / "focus-no-such-model.gguf").string();
    const auto choice = makeLocalModel(s);
    REQUIRE(choice.model);
    CHECK_FALSE(choice.model->ready());
    CHECK_FALSE(choice.model->label(PageFacts{}, ModelContext{}).has_value());
    CHECK_FALSE(choice.note.empty());  // "not built with llama.cpp" or "file not found", but always a sentence to show
}

TEST_CASE("model factory: without llama.cpp a chosen file still gives NullModel, with the reason") {
    if (llamaAvailable()) return;  // the llama build has its own tests (test_llama_model.cpp)
    const auto file = std::filesystem::temp_directory_path() / "focus-test-model.gguf";
    std::ofstream(file) << "not a model";
    ModelSettings s;
    s.path            = file.string();
    const auto choice = makeLocalModel(s);
    CHECK_FALSE(choice.model->ready());
    CHECK(choice.note.find("llama.cpp") != std::string::npos);
    std::filesystem::remove(file);
}
