#pragma once

// The VRM part of a glTF load: the avatar a .vrm file describes (VRMC_vrm and VRMC_springBone, or VRM 0.x's VRM
// extension) and the humanoid of a VRM animation (.vrma, VRMC_vrm_animation), read from the parsed document.

#include "ModelAxisConversion.h"
#include "Types/Types.h"

#include <filesystem>
#include <memory>
#include <vector>

struct cgltf_data;

namespace GameEngine
{

namespace Animation
{
struct VrmAvatar;
struct VrmAnimationHumanoid;
} // namespace Animation

/// The avatar `document` describes, in the model's axes (`axes`), or null when it has neither VRMC_vrm nor VRM. An
/// entry that names a node, mesh or material the document does not have, or that is not the shape the VRM
/// specification gives it, is left out; the first such entry of each kind is logged with `path`.
std::shared_ptr<const Animation::VrmAvatar> ReadVrmAvatar(const cgltf_data& document,
                                                          const ModelImport::AxisConversion& axes,
                                                          const std::filesystem::path& path);

/// The humanoid of the VRM animation `document`, or null when it has no VRMC_vrm_animation.
std::shared_ptr<const Animation::VrmAnimationHumanoid> ReadVrmAnimationHumanoid(const cgltf_data& document,
                                                                                const std::filesystem::path& path);

/// For each material of `document`, whether it is a VRM toon material (VRMC_materials_mtoon, or a VRM 0.x material
/// whose shader is VRM/MToon or one of VRM 0.x's unlit shaders), which imports as a matte PBR material of its base
/// color. Empty for a document that is not a VRM avatar.
std::vector<uint8> VrmToonMaterials(const cgltf_data& document);

} // namespace GameEngine
