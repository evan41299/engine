#pragma once
#include <string>

namespace eng {
struct Project;
}

/// Window > Plugins (Unreal's Plugins browser): the engine's and the project's plugins by category,
/// turned on and off for this project (saved in project.json), and New Plugin, which makes a plugin
/// with a C++ module to start from. Returns true when the project's plugin choices changed (it has
/// saved project.json): the caller starts and stops modules to match.
bool pluginsWindow(eng::Project& project, bool* open);

/// Writes a new plugin skeleton in <project>/plugins/<name>/: descriptor, a runtime module with an
/// example component and system, content/. False (with `error`) if the name is bad or taken.
bool createPluginSkeleton(const eng::Project& project, const char* name, const char* description, bool editorModule, std::string* error);
