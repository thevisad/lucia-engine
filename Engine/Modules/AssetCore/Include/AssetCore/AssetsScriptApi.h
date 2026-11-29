#pragma once

// The Assets script API: how a game's scripts find an asset's id by its path, and add a folder of files the game
// gets while it runs, such as downloads, so those files become assets too (docs/scripting/assets-from-scripts.mdx).
// Every marked declaration is generated into the C# binding (Assets); a native script calls the same functions. The
// bodies are in Engine (Engine/Source/Assets/AssetsScriptApi.cpp), beside the asset manager they ask.

#include <string>
#include <string_view>

namespace GameEngine::AssetCore::Script
{

/// Adds `folder`, an absolute path, as the asset source `alias`: its files become assets that Find names as
/// "alias:path", and files added to the folder later are found too. A file's id comes from the alias and its path
/// in the folder, so it keeps its id from run to run. For content a game gets while it runs, such as files it
/// downloads. The alias is letters, digits, '-' and '_', and is not case-sensitive. Mounting the same folder under
/// the same alias again returns true. Returns false, with the reason in the log, when the folder does not exist, the
/// alias names another folder, or the folder is inside a source already mounted or holds one.
// @ge-script
bool Mount(std::string_view alias, std::string_view folder);

/// The id of the asset at `path`, as text (32 hex digits in groups of 8-4-4-4-12), or empty when there is none.
/// `path` is relative to the project's asset root ("Textures/spark.png"), or names a mounted source and a path in its
/// folder ("downloads:hearts/sheet.png"). A file that is in a mounted folder but not yet known, because it arrived a
/// moment ago, is added on the spot. A path that leaves its source's folder finds nothing.
// @ge-script
std::string Find(std::string_view path);

} // namespace GameEngine::AssetCore::Script
