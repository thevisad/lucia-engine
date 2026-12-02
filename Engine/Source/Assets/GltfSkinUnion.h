#pragma once

// The skins of a glTF document as the one skin a model's skeleton holds. A file may give each mesh a skin of
// its own (VRM avatars do: one per body, face and hair); the engine skins every mesh of a model with one
// joint palette, so a mesh of another skin than the first reads its joints through the union.

#include "Types/Types.h"

#include <vector>

struct cgltf_data;

namespace GameEngine
{

struct GltfSkinUnion
{
    /// One joint of the union: its node, and the skin and joint whose inverse bind matrix it takes (the first
    /// skin that lists the node).
    struct Joint
    {
        int32 Node = -1;
        uint32 Skin = 0;
        uint32 SkinJoint = 0;
    };

    /// Every node any skin lists, once: skin 0's joints in its order, then each later skin's new joints.
    std::vector<Joint> Joints;
    /// For skin s and its joint j, Remap[s][j] is the joint's index in Joints.
    std::vector<std::vector<uint16>> Remap;
    /// For skin s and its joint j, whether the skin binds that joint with another inverse bind matrix than
    /// the union keeps for it (more than 1e-4 apart): a vertex weighted to it is skinned at the other bind.
    std::vector<std::vector<uint8>> BindDiffers;
};

/// The union of the skins of `document`. Empty when it has none; a joint that is not one of the document's
/// nodes is left out (it maps to the union's first joint).
GltfSkinUnion UniteGltfSkins(const cgltf_data& document);

} // namespace GameEngine
