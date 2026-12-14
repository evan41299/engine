#pragma once
#include <filesystem>

#include <TextEditor.h>

/// Syntax definitions for the code editor.
///
/// Swag's word lists mirror the language core: keywords from SwagLexer.cpp's Keywords() table,
/// builtins from SwagCompiler.cpp's builtin table, types from its type names. Keep them in step
/// when the language grows (the core's tests are the source of truth).
namespace code {

/// The language for a file, by extension: .swag, shaders (.glsl .vs .fs .vert .frag .comp .geom,
/// .wgsl), .json, .md, plus anything else the widget knows. nullptr = plain text.
[[nodiscard]] const TextEditor::Language* languageFor(const std::filesystem::path& file);

/// Files the code editor should open (text it can color or at least edit).
[[nodiscard]] bool isCodeFile(const std::filesystem::path& file);

} // namespace code
