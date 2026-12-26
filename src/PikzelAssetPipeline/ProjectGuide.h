#pragma once

#include <string_view>

// The AGENTS.md that a new project starts with: what somebody working on the game without the editor
// has to know, most of all an AI agent, which reads a file of that name before anything else.
//
// It says what cannot be seen from the project's own files: where the tools are and how to check a
// change with them, which files are generated, how ids work, and which way the axes point. The rest
// it leaves to the tools (PikzelContent describe) and to the engine's docs, as a project's copy is
// the game's own from then on, and is not updated when the engine changes.
namespace Pikzel {

inline constexpr std::string_view ProjectGuideFileName = "AGENTS.md";

std::string_view GetProjectGuide();

}
