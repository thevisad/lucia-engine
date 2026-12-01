#pragma once

// The Models script API: how a game's scripts put a model into the world (docs/scripting/assets-from-scripts.mdx).
// Every marked declaration is generated into the C# binding (Models); a native script calls the same functions. The
// bodies are in Engine (Engine/Source/Engine/Rendering/ModelsScriptApi.cpp), beside the factory that builds a model's
// entities for the editor and the web library.

#include "ECS/ECS.h"
#include "Mathematics/Quaternion.h"
#include "Mathematics/Vector4.h"

#include <cstdint>
#include <string_view>

namespace GameEngine::Scene::Script
{

/// Puts an instance of the model `model` into the world at its origin and returns the instance's root entity. `model`
/// is a glTF or GLB asset's id, as Assets.Find gives it. The root is the model itself for a single mesh its node does
/// not move, else a parent with a child for each mesh, skinned as the file is; an animated model's root carries the
/// Animator that plays its clips by name. The first call starts loading the model, and every call returns no entity
/// until it has loaded and, for its first instance, until the pipelines of all its meshes are built (at most 30 s),
/// so no part of it, such as one a clip shows only later, is missing from a frame: call it again on a later frame. A
/// host without a renderer, such as a headless run, returns no entity. An id that names no asset, an asset that is not a model, and a model that could not be loaded are refused.
// @ge-script @ge-context
ECS::EntityHandle Instantiate(ECS::World& world, std::string_view model);

/// Sets the morph target (shape key) named `target` to `weight` on `root` and on every mesh under it, such as the
/// meshes of an instance Instantiate made, and returns how many targets it set: 0 when no mesh there has a target of
/// that name. A face's viseme and expression targets usually span several meshes (lips, teeth, tongue), and all of
/// them move together. The weight is usually 0..1 and holds until it is set again. A clip writes the targets it
/// animates on every frame it plays, so set the targets your clips leave alone (a face's visemes while the clips
/// blink its eyes). A weight that is not a finite number, an empty name and an entity that does not exist are
/// refused.
// @ge-script @ge-context
std::int32_t SetMorphWeight(ECS::World& world, ECS::EntityHandle root, std::string_view target, float weight);

/// Turns the bone named `bone` of the instance under `root` by `rotation` about its joint, on top of whatever clip plays:
/// a head that follows something, an arm that waves along. The rotation is in the model's own axes, whatever way the bone
/// lies, and the bones below it go with it. It holds through clips until it is set again; the identity lets the bone go.
/// Returns how many skeletons had the bone (an instance of several meshes may have several), 0 when none has. A rotation
/// that is not finite or is zero, an empty name and an entity that does not exist are refused.
// @ge-script @ge-context
std::int32_t TurnBone(ECS::World& world, ECS::EntityHandle root, std::string_view bone, Mathematics::Quaternion rotation);

/// Sets the base color factor of the material named `material` (as the model's file names it) that `root` or a mesh under
/// it is drawn with: a blush that comes and goes by its alpha, a light that changes color. Red, green, blue and alpha, the
/// color linear, multiply the material's texture; the alpha fades a material whose alpha mode is BLEND. It holds until it is
/// set again. Every instance of the model shares the material. Returns how many materials it set: 0 when no mesh there is
/// drawn with one of that name, and in a host without a renderer. A color that is not finite, an empty name and an entity
/// that does not exist are refused.
// @ge-script @ge-context
std::int32_t SetMaterialColor(ECS::World& world, ECS::EntityHandle root, std::string_view material, Mathematics::Vector4 color);

} // namespace GameEngine::Scene::Script
