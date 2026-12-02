#pragma once

#include "Components/AssetRef.h"

namespace GameEngine::Components
{

// The material copy a mesh of a model instance draws with: the instance's own copy of the material its model gives
// the mesh, made when a script first writes a value of that material on the instance (Models.SetMaterialFloat and the
// calls like it). MeshRenderer.materialAssetGuid names the same copy. The meshes of one instance that draw the same
// material share one copy, and the copy goes with the last of them (MaterialSystem::ReleaseMaterialCopy).
// [DoNotSerialize] — a copy lives only while the meshes that draw with it do.
// @ge-engine-internal the Models script API
struct InstanceMaterial
{
    // A copy is there or it is not: it has no off state.
    static constexpr bool NotToggleable = true;

    MaterialRef Copy;
    // The material the copy was made from.
    MaterialRef Source;
};

} // namespace GameEngine::Components
