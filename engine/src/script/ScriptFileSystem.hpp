#pragma once
// Private to the script module: includes Swag's standalone shim (global TArray/FString/TEXT/check).
#include <filesystem>

#include "engine/core/FileNames.hpp"

#include <SwagFileSystem.h>

namespace eng {

/// ISwagFileSystem over a real folder (assets/scripts). In-game paths ("/lib/math.swag") are
/// validated by SwagPath::Normalize, so nothing can escape the root.
///
/// The engine's own libraries (content/swag/lib) fill in under /lib: `import transform` finds the
/// project's scripts/lib/transform.swag if there is one, else the engine's. They're read-only.
class ScriptFileSystem final : public ISwagFileSystem {
public:
    explicit ScriptFileSystem(std::filesystem::path root);

    [[nodiscard]] const std::filesystem::path& root() const noexcept { return root_; }
    void setRoot(std::filesystem::path root) {
        root_ = std::move(root);
        caseFix_.clear();
    }

    /// In-game path -> real path. False (with OutError) if the path is unsafe. Reads fall back to the
    /// engine's library folder for /lib/...; writes always go to the project.
    bool resolve(FStringView path, std::filesystem::path& out, FString* outError = nullptr, bool forWrite = false) const;
    [[nodiscard]] const std::filesystem::path& engineRoot() const noexcept { return engine_; }
    /// Real path under root -> in-game path ("/player.swag").
    [[nodiscard]] FString toGamePath(const std::filesystem::path& real) const;

    bool Read(FStringView Path, FString& OutText, FString& OutError) const override;
    bool Write(FStringView Path, const FString& Text, FString& OutError) override;
    bool Delete(FStringView Path, FString& OutError) override;
    bool Exists(FStringView Path) const override;
    void List(FStringView Dir, FStringView Extension, TArray<FString>& OutPaths) const override;
    bool MakeFolder(FStringView Path, FString& OutError) override;

private:
    std::filesystem::path root_;
    mutable eng::files::CaseFix caseFix_;
    std::filesystem::path engine_; // content/swag: holds lib/
};

} // namespace eng
