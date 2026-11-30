#pragma once
#include <optional>
#include <string>
#include <string_view>

#include "core/LocalModel.h"

namespace focus {

// Everything a language model needs to label a page, independent of which model it is. Pure functions, so they are tested
// without a model.

// The question. Short and explicit, because small models follow short, explicit instructions.
// The page title comes from a web page, so it is untrusted text: it is cleaned (no line breaks, no quote marks) and placed
// between quote marks on one line, so it cannot start a new instruction line or close its own quotes. And because the answer
// is restricted by labelGrammar(), the worst a hostile title can do is steer the model to another of the four labels, which
// is only ever a SUGGESTION the user accepts or ignores.
std::string labelPrompt(const PageFacts& page, const ModelContext& context);

// The only answers allowed, in llama.cpp's GBNF grammar format: a label, a space, and how sure ("focus high").
// Restricting the output this way means a small model cannot ramble, apologise, or invent a fifth label.
std::string labelGrammar();

// Reads an answer such as "focus high" into a verdict. Tolerant of case, extra spaces and trailing punctuation; strict
// about meaning: an unknown label, "away", or an empty answer is "cannot tell". A label with no confidence word counts as
// low confidence, because a model that did not say how sure it is has not earned trust.
std::optional<LabelVerdict> parseLabelAnswer(std::string_view answer);

// "high" 0.9, "medium" 0.6, "low" 0.3: small models do not give calibrated numbers, so they give a word.
inline constexpr double kConfidenceHigh   = 0.9;
inline constexpr double kConfidenceMedium = 0.6;
inline constexpr double kConfidenceLow    = 0.3;

}  // namespace focus
