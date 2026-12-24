#pragma once
// Which GPU the editor runs on, for laptops and desktops with two (integrated and discrete): chosen in
// Settings > General, applied when the editor starts (before its window), so a change needs a restart.
//   Windows: the per-app "Graphics settings" preference (HKCU UserGpuPreferences, what Settings >
//            Display > Graphics writes), which the GPU drivers honour for OpenGL too.
//   Linux:   PRIME offload variables (DRI_PRIME; NVIDIA's __NV_PRIME_RENDER_OFFLOAD), unless already set.
#include <string>

namespace editor::gpu {

enum class Choice { Default, Integrated, Discrete };

[[nodiscard]] Choice load();
void save(Choice choice);
/// Before the window exists (main): the saved choice, applied.
void apply(Choice choice);
/// The GPU the editor's running on (OpenGL's renderer string), once the window exists.
[[nodiscard]] std::string renderer();

} // namespace editor::gpu
