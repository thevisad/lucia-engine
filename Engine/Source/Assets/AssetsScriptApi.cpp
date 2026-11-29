#include "AssetCore/AssetsScriptApi.h"

#include "AssetCore/PathNormalization.h"
#include "Assets/AssetManager.h"
#include "Assets/AssetRegistry.h"
#include "Assets/AssetSourceAlias.h"
#include "Core/Engine.h"
#include "Logger/Logger.h"
#include "Types/PathUtils.h"

#include <filesystem>
#include <optional>
#include <system_error>

namespace GameEngine::AssetCore::Script
{
namespace
{
namespace fs = std::filesystem;

// A mounted source's resolution priority: below the project (100) and the editor's content (50), with mods (25).
constexpr int32_t kMountPriority = 25;

// The path inside a source's folder, or nullopt for one that leaves it: absolute, or climbing out with "..".
std::optional<fs::path> InsideFolder(std::string_view relative)
{
    fs::path path = PathFromUtf8(relative).lexically_normal();
    if (path.empty() || path.has_root_name() || path.has_root_directory())
        return std::nullopt;
    if (const auto first = path.begin(); first != path.end() && *first == "..")
        return std::nullopt;
    return path;
}

bool SameFolder(const fs::path& a, const fs::path& b)
{
    std::error_code ec;
    if (fs::equivalent(a, b, ec))
        return true;
    return AssetPaths::NormalizeMountRoot(a) == AssetPaths::NormalizeMountRoot(b);
}
} // namespace

bool Mount(std::string_view alias, std::string_view folder)
{
    EngineCore& engine = EngineCore::GetInstance();
    AssetManager& assets = engine.GetAssetManager();
    const std::string name = AssetPathSyntax::NormalizeAssetSourceAlias(alias);
    if (!AssetPathSyntax::IsValidAssetSourceAlias(name))
    {
        Logger::Log::Warning("Assets.Mount: '{}' is not an alias: use letters, digits, '-' and '_'", alias);
        return false;
    }
    const fs::path root = PathFromUtf8(folder);
    std::error_code ec;
    if (!root.is_absolute() || !fs::is_directory(root, ec))
    {
        Logger::Log::Warning("Assets.Mount: '{}' is not an absolute path to a folder that exists", folder);
        return false;
    }
    if (const fs::path existing = assets.GetSourceRoot(name); !existing.empty())
    {
        if (SameFolder(existing, root))
            return true;
        Logger::Log::Warning("Assets.Mount: the alias '{}' already names '{}'", name, PathToUtf8(existing));
        return false;
    }

    // The source's own asset database and texture cache, in the workspace's caches (a packaged game's workspace is
    // the per-user folder, which is writable), so the mounted folder holds only the game's files.
    const fs::path store = engine.GetWorkspaceRoot() / ".Cache" / "MountedSources" / name;
    fs::create_directories(store, ec);
    AssetSourceDesc desc{};
    desc.Alias = name;
    desc.Root = root;
    desc.DerivedIdentity = true;
    desc.AuthoritativeDbFile = store / "AssetDatabase.assetdb";
    desc.CacheRoot = store / "AssetDatabase";
    desc.Priority = kMountPriority;
    desc.TracksTombstones = false;
    desc.RejectOverlappingRoots = true;
    if (!assets.RegisterSource(desc))
        return false;
    Logger::Log::Info("Assets.Mount: '{}' is the asset source '{}'", PathToUtf8(root), name);
    return true;
}

std::string Find(std::string_view path)
{
    EngineCore& engine = EngineCore::GetInstance();
    AssetManager& assets = engine.GetAssetManager();
    AssetRegistry& registry = assets.GetRegistry();

    // "alias:path" names a mounted source; anything else is relative to the project's asset root. A one-letter
    // prefix is a source too: Find takes no absolute paths, so it is never a drive.
    const std::size_t colon = path.find(':');
    const std::string alias = colon == std::string_view::npos
                                  ? std::string{}
                                  : AssetPathSyntax::NormalizeAssetSourceAlias(path.substr(0, colon));
    if (colon != std::string_view::npos && !AssetPathSyntax::IsValidAssetSourceAlias(alias))
        return {};
    const std::optional<fs::path> inside = InsideFolder(colon == std::string_view::npos ? path : path.substr(colon + 1));
    if (!inside)
        return {};

    const fs::path root = alias.empty() ? engine.GetResolvedAssetRoot() : assets.GetSourceRoot(alias);
    if (root.empty())
        return {};
    const fs::path file = AssetPaths::NormalizeMountRoot(root) / *inside;

    GUID id = alias.empty() ? registry.GetAssetGUID(file) : registry.ResolveByAlias(alias + ":" + PathToUtf8(*inside));
    std::error_code ec;
    if (id.IsNull() && fs::is_regular_file(file, ec) && registry.RegisterAsset(file))
        id = registry.GetAssetGUID(file);
    return id.IsNull() ? std::string{} : id.ToString();
}

} // namespace GameEngine::AssetCore::Script
