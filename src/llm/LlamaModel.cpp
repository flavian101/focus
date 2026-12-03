#include "llm/LlamaModel.h"

#include <llama.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "core/LabelPrompt.h"
#include "core/LazyResource.h"

namespace focus {

namespace {

// The question is about 200 tokens and the answer about 3, so a small context is plenty, and a small one costs little memory.
constexpr std::uint32_t kContextTokens = 2048;
constexpr std::int32_t kBatchTokens    = 512;  // prompt is fed to the model in pieces of this size
constexpr int kMaxAnswerTokens         = 12;   // "distraction medium" is a handful of tokens; the grammar ends it far sooner
constexpr const char* kSentinel        = "@@FOCUS_QUESTION@@";

void silentLog(ggml_log_level, const char*, void*) {}  // llama.cpp is chatty, and a windowed app has no console to read it

void initBackendOnce() {
    static std::once_flag once;
    std::call_once(once, [] {
        llama_log_set(silentLog, nullptr);
        llama_backend_init();
    });
}

// A loaded model: the weights and the context that works on them. Freed together, context first.
struct Engine {
    llama_model* model        = nullptr;
    llama_context* ctx        = nullptr;
    const llama_vocab* vocab  = nullptr;
    std::string chatTemplate;  // the model's own chat format ("" if it has none)
    ~Engine() {
        if (ctx) llama_free(ctx);
        if (model) llama_model_free(model);
    }
};

struct SamplerChain {
    llama_sampler* chain = nullptr;
    ~SamplerChain() {
        if (chain) llama_sampler_free(chain);  // frees the samplers added to it too
    }
};

int threadCount() {
    // Half the cores: the model works in the background and the machine is still yours. At most 8: more does not help here.
    const unsigned hw = std::thread::hardware_concurrency();
    return static_cast<int>(std::clamp<unsigned>(hw / 2, 1u, 8u));
}

std::string fileLabel(const std::string& path) {
    namespace fs = std::filesystem;
    const std::u8string utf8(path.begin(), path.end());
    const fs::path p(utf8);
    std::error_code ec;
    const auto bytes = fs::file_size(p, ec);
    const auto fname = p.filename().u8string();
    std::string label(fname.begin(), fname.end());
    if (!ec) label += " (" + std::to_string(bytes / (1024 * 1024)) + " MB)";
    return label;
}

bool tokenize(const llama_vocab* vocab, const std::string& text, bool addSpecial, bool parseSpecial, std::vector<llama_token>& out) {
    if (text.empty()) return true;
    const auto size = static_cast<std::int32_t>(text.size());
    std::int32_t n  = llama_tokenize(vocab, text.data(), size, nullptr, 0, addSpecial, parseSpecial);
    if (n == INT32_MIN) return false;
    if (n < 0) n = -n;  // when the buffer is too small (here: absent) the result is minus the number needed
    std::vector<llama_token> tokens(static_cast<std::size_t>(n));
    const std::int32_t m = llama_tokenize(vocab, text.data(), size, tokens.data(), n, addSpecial, parseSpecial);
    if (m < 0) return false;
    out.insert(out.end(), tokens.begin(), tokens.begin() + m);
    return true;
}

// Turns the question into tokens. The page title inside it came from a web page, so it must never be read as one of the model's
// control tokens ("<|im_end|>" and the like). So the model's chat format is applied to a placeholder, and only the format around
// the placeholder is tokenized with special tokens switched on; the question itself is tokenized as plain text.
bool promptTokens(const Engine& e, const std::string& question, std::vector<llama_token>& out) {
    if (!e.chatTemplate.empty()) {
        const llama_chat_message msg{"user", kSentinel};
        std::string rendered(1024, '\0');
        std::int32_t n = llama_chat_apply_template(e.chatTemplate.c_str(), &msg, 1, true, rendered.data(), static_cast<std::int32_t>(rendered.size()));
        if (n > static_cast<std::int32_t>(rendered.size())) {
            rendered.assign(static_cast<std::size_t>(n), '\0');
            n = llama_chat_apply_template(e.chatTemplate.c_str(), &msg, 1, true, rendered.data(), static_cast<std::int32_t>(rendered.size()));
        }
        if (n > 0) {
            rendered.resize(static_cast<std::size_t>(n));
            const auto at = rendered.find(kSentinel);
            if (at != std::string::npos) {
                const std::string head = rendered.substr(0, at);
                const std::string tail = rendered.substr(at + std::char_traits<char>::length(kSentinel));
                // Add the beginning-of-text token only if the model wants one and the format did not already write it.
                bool addBos = llama_vocab_get_add_bos(e.vocab);
                const llama_token bos = llama_vocab_bos(e.vocab);
                if (addBos && bos != LLAMA_TOKEN_NULL) {
                    char piece[64];
                    const std::int32_t len = llama_token_to_piece(e.vocab, bos, piece, sizeof piece, 0, true);
                    if (len > 0 && head.compare(0, static_cast<std::size_t>(len), piece, static_cast<std::size_t>(len)) == 0) addBos = false;
                }
                return tokenize(e.vocab, head, addBos, true, out) && tokenize(e.vocab, question, false, false, out) &&
                       tokenize(e.vocab, tail, false, true, out);
            }
        }
        // a format we cannot use: fall through to the plain question (the grammar still forces a valid answer)
    }
    return tokenize(e.vocab, question, llama_vocab_get_add_bos(e.vocab), false, out);
}

std::optional<LabelVerdict> ask(Engine& e, const std::string& question) {
    std::vector<llama_token> tokens;
    if (!promptTokens(e, question, tokens) || tokens.empty()) return std::nullopt;
    if (tokens.size() + kMaxAnswerTokens >= kContextTokens) return std::nullopt;  // a question that does not fit is "cannot tell"

    llama_memory_clear(llama_get_memory(e.ctx), true);  // every page is asked on its own: nothing carries over from the last one

    for (std::size_t i = 0; i < tokens.size(); i += kBatchTokens) {
        const auto n = static_cast<std::int32_t>(std::min<std::size_t>(kBatchTokens, tokens.size() - i));
        if (llama_decode(e.ctx, llama_batch_get_one(tokens.data() + i, n)) != 0) return std::nullopt;
    }

    // Greedy, and only ever allowed to say what labelGrammar() allows: no rambling, no invented labels, no randomness.
    SamplerChain sampler;
    sampler.chain = llama_sampler_chain_init(llama_sampler_chain_default_params());
    if (!sampler.chain) return std::nullopt;
    const std::string grammar = labelGrammar();
    llama_sampler* g          = llama_sampler_init_grammar(e.vocab, grammar.c_str(), "root");
    if (!g) return std::nullopt;
    llama_sampler_chain_add(sampler.chain, g);
    llama_sampler_chain_add(sampler.chain, llama_sampler_init_greedy());

    std::string answer;
    for (int i = 0; i < kMaxAnswerTokens; ++i) {
        llama_token next = llama_sampler_sample(sampler.chain, e.ctx, -1);
        if (llama_vocab_is_eog(e.vocab, next)) break;
        char piece[64];
        const std::int32_t len = llama_token_to_piece(e.vocab, next, piece, sizeof piece, 0, false);
        if (len < 0) break;
        answer.append(piece, static_cast<std::size_t>(len));
        if (llama_decode(e.ctx, llama_batch_get_one(&next, 1)) != 0) break;
    }
    return parseLabelAnswer(answer);
}

}  // namespace

struct LlamaModel::Impl {
    explicit Impl(ModelSettings s)
        : settings(std::move(s)),
          displayName("llama:" + fileLabel(settings.path)),
          engine([this] { return load(); },
                 std::chrono::milliseconds(settings.keepLoaded ? 0 : std::int64_t{settings.idleMinutes} * 60 * 1000)) {}

    // Runs inside LazyResource::use(), on the worker thread that asked its first question.
    std::unique_ptr<Engine> load() {
        initBackendOnce();
        auto e = std::make_unique<Engine>();

        llama_model_params mp = llama_model_default_params();
        mp.n_gpu_layers       = settings.gpuLayers;  // 0: weights stay in RAM
        mp.use_mmap           = true;                // the OS pages the file in; a second load of the same file is quick
        e->model              = llama_model_load_from_file(settings.path.c_str(), mp);
        if (!e->model) return fail("llama.cpp could not load this file. Is it a GGUF model, and does it fit in memory?");

        llama_context_params cp = llama_context_default_params();
        cp.n_ctx                = kContextTokens;
        cp.n_batch              = kBatchTokens;
        cp.n_threads = cp.n_threads_batch = threadCount();
        cp.no_perf              = true;
        e->ctx                  = llama_init_from_model(e->model, cp);
        if (!e->ctx) return fail("llama.cpp loaded the model but could not make room to run it. Try fewer GPU layers or a smaller model.");

        e->vocab = llama_model_get_vocab(e->model);
        if (const char* tmpl = llama_model_chat_template(e->model, nullptr)) e->chatTemplate = tmpl;
        return e;
    }

    std::unique_ptr<Engine> fail(const char* why) {
        {
            std::lock_guard<std::mutex> lock(errorMutex);
            error = why;
        }
        failed = true;  // do not retry on every page: a new LlamaModel is made when the settings change
        return nullptr;
    }

    const ModelSettings settings;
    const std::string displayName;
    std::atomic<bool> failed{false};
    mutable std::mutex errorMutex;
    std::string error;
    LazyResource<Engine> engine;  // last: its watcher thread calls load(), which uses everything above
};

LlamaModel::LlamaModel(ModelSettings settings) : impl_(std::make_unique<Impl>(sanitized(std::move(settings)))) {}
LlamaModel::~LlamaModel() = default;

std::string LlamaModel::name() const { return impl_->displayName; }

bool LlamaModel::ready() const { return !impl_->failed; }

std::string LlamaModel::problem() const {
    std::lock_guard<std::mutex> lock(impl_->errorMutex);
    return impl_->error;
}

bool LlamaModel::loaded() const { return impl_->engine.loaded(); }

std::optional<LabelVerdict> LlamaModel::label(const PageFacts& page, const ModelContext& context) {
    try {
        if (impl_->failed) return std::nullopt;
        std::optional<LabelVerdict> verdict;
        const std::string question = labelPrompt(page, context);
        impl_->engine.use([&](Engine& e) { verdict = ask(e, question); });
        return verdict;
    } catch (...) {
        return std::nullopt;  // the interface promises label() never throws
    }
}

}  // namespace focus
