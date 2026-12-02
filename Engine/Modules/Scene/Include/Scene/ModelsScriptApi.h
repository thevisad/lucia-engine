#pragma once

// The Models script API: how a game's scripts put a model into the world (docs/scripting/assets-from-scripts.mdx).
// Every marked declaration is generated into the C# binding (Models); a native script calls the same functions. The
// bodies are in Engine (Engine/Source/Engine/Rendering/ModelsScriptApi.cpp), beside the factory that builds a model's
// entities for the editor and the web library.

#include "ECS/ECS.h"
#include "Mathematics/Quaternion.h"
#include "Mathematics/Vector4.h"

#include <cstdint>
#include <string>
#include <string_view>

namespace GameEngine::Scene::Script
{

/// Puts an instance of the model `model` into the world at its origin and returns the instance's root entity. `model`
/// is a glTF, GLB or VRM asset's id, as Assets.Find gives it. The root is the model itself for a single mesh its node does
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
/// set again. The color is the instance's own, as SetMaterialFloat's values are. Returns how many materials it set: 0 when
/// no mesh there is drawn with one of that name, and in a host without a renderer. A color that is not finite, an empty
/// name, a material that has no baseColor property and an entity that does not exist are refused.
// @ge-script @ge-context
std::int32_t SetMaterialColor(ECS::World& world, ECS::EntityHandle root, std::string_view material, Mathematics::Vector4 color);

/// Sets the float property `property` of the material named `material` (as the model's file names it) that `root` or a
/// mesh under it is drawn with, and returns how many materials it set: 0 when no mesh there is drawn with one of that
/// name, and in a host without a renderer. The property is one the material's surface shader declares with
/// `// @property float`, or a fixed one of a surface that declares none, such as roughness. The value is the instance's
/// own: the first value a script sets on an instance gives the instance a copy of the material, which its meshes then
/// draw with, and every other instance keeps the material it had. It holds until it is set again; setting a value is
/// cheap enough for every frame. A value that is not finite, an empty name, a property the material does not have or
/// that is not a float, and an entity that does not exist are refused.
// @ge-script @ge-context
std::int32_t SetMaterialFloat(ECS::World& world, ECS::EntityHandle root, std::string_view material, std::string_view property,
                              float value);

/// Sets the vector or color property `property` of the material named `material` (as the model's file names it) that
/// `root` or a mesh under it is drawn with, as SetMaterialFloat sets a float, and returns how many materials it set. The
/// property is one the material's surface shader declares with `// @property vec2`, `vec3`, `vec4` or `color`, or a
/// fixed one of a surface that declares none, such as baseColor; it takes as many of x, y, z and w as it has, and a color
/// is linear. A value that is not finite, an empty name, a property the material does not have or that is not a vector
/// or a color, and an entity that does not exist are refused.
// @ge-script @ge-context
std::int32_t SetMaterialVector(ECS::World& world, ECS::EntityHandle root, std::string_view material, std::string_view property,
                               Mathematics::Vector4 value);

/// Draws the meshes of the instance under `root` that the model's file gives the material named `material` with the
/// material file at `path` instead: a .material, relative to the project's asset root or as "alias:path" in a folder
/// Assets.Mount mounted, as Assets.Find takes it. The material's surface shader, and each of its textures given by a path
/// alone, are read beside the .material, so a package ships them together. The first call starts loading the material
/// and building its shaders for the meshes, and every call returns 0 until they are built and its textures are bound,
/// while the meshes keep drawing with what they draw: call it again on a later frame. Then returns how many meshes of
/// the instance the model gives that material, all drawn with the material file. Values a script then sets with
/// SetMaterialFloat and the like are the instance's own; a mesh moved to the material file drops the values the instance
/// had set on its material before. An empty name or path, a name no mesh of the instance has, a path that names no
/// asset or an asset that is not a material, a material whose shader does not build, and an entity that does not exist
/// are refused.
// @ge-script @ge-context
std::int32_t SetMaterialAsset(ECS::World& world, ECS::EntityHandle root, std::string_view material, std::string_view path);

/// What the VRM avatar `model` (a .vrm asset's id, as Assets.Find gives it) says about itself, as JSON text:
/// {"specVersion": "1.0" or "0.x", "front": "+Z" or "-Z" (the way the model faces: VRM 0.x avatars face -Z),
/// "meta": {"name", "version", "authors": [...], "copyrightInformation", "contactInformation", "references": [...],
/// "licenseUrl", "licenseName" (VRM 0.x only), "otherLicenseUrl", "avatarPermission" ("onlyAuthor",
/// "onlySeparatelyLicensedPerson" or "everyone"), "commercialUsage" ("personalNonProfit", "personalProfit" or
/// "corporation"), "allowExcessivelyViolentUsage", "allowExcessivelySexualUsage", "allowPoliticalOrReligiousUsage",
/// "allowAntisocialOrHateUsage", "creditNotation", "allowRedistribution", "modification"}, "humanBones": {"head":
/// {"node": "<the bone's name, as TurnBone takes it>", "position": [x, y, z] (at rest)}, ...} with VRM 1.0's bone names,
/// "expressions": [{"name", "preset", "binary"}, ...], "lookAt": {"type": "bone" or "expression", "offsetFromHead":
/// [x, y, z]}, "springs": the number of swinging joints, "bounds": {"min": [x, y, z], "max": [x, y, z]} of its meshes at
/// rest}, positions in metres in the model's axes. A VRM 0.x avatar's meta, bones and expressions are given in VRM
/// 1.0's terms. The model's licence is
/// its author's: show it to whoever uses the avatar. Empty text until the model has loaded (the first call starts
/// loading it), and for a model that is not a VRM avatar. An id that names no asset or an asset that is not a model is
/// refused.
// @ge-script
std::string AvatarInfo(std::string_view model);

/// Sets the expression `expression` of the VRM avatar instance under `root` (an instance Instantiate made of a .vrm
/// model) to `weight`, 0 (off) to 1, and moves its face: the morph targets and material colors its expressions bind.
/// Names are VRM 1.0's presets (happy, angry, sad, relaxed, surprised, aa, ih, ou, ee, oh, blink, blinkLeft,
/// blinkRight, lookUp, lookDown, lookLeft, lookRight, neutral) or the avatar's own expressions. The weights mix as VRM
/// says: a binary expression is on from 0.5, and an expression that overrides blink, look-at or the mouth keeps those
/// shut while it is on. A material color is the instance's own, as SetMaterialColor's is. Each expression holds its weight
/// until it is set again. Returns how many morph targets and colors the expression binds: 0 when the avatar has no
/// expression of that name (a VRM 0.x avatar has no surprised) or the instance is not of a VRM avatar. A weight that is
/// not finite, an empty name and an entity that does not exist are refused.
// @ge-script @ge-context
std::int32_t SetExpression(ECS::World& world, ECS::EntityHandle root, std::string_view expression, float weight);

/// Makes the humanoid clip `clip` (a VRM animation, .vrma, by its asset id) playable on the VRM avatar `model` and
/// returns the id of the clip that plays it: give it to the AnimatorApi (PlayState or CrossFadeSeconds) of an instance
/// of the model. Each bone of the clip moves the avatar's bone of the same humanoid name by the same turn from its rest,
/// whatever way the two skeletons' bones lie; the hips' motion is scaled by the ratio of the avatar's hips height to the
/// clip's. Bones the avatar does not have are left out, and the avatar's other bones (hair, a skirt) keep their rest or
/// swing. The first call starts loading both and every call returns empty text until both have loaded: call it again
/// on a later frame. The same pair gives the same id. Ids that name no asset, a model that is not a VRM avatar and a
/// clip that is not a VRM animation are refused.
// @ge-script
std::string HumanoidClip(std::string_view model, std::string_view clip);

} // namespace GameEngine::Scene::Script
