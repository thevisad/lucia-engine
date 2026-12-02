#include "GltfSkinUnion.h"

#include <cgltf.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace GameEngine
{

namespace
{

using BindMatrix = std::array<float, 16>;

constexpr float kBindTolerance = 1.0e-4f;

// A skin without inverse bind matrices binds every joint at the identity.
BindMatrix ReadInverseBind(const cgltf_skin& skin, cgltf_size joint)
{
    BindMatrix matrix{1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f};
    const cgltf_accessor* accessor = skin.inverse_bind_matrices;
    if (accessor && accessor->buffer_view && accessor->buffer_view->buffer && accessor->buffer_view->buffer->data &&
        joint < accessor->count)
        cgltf_accessor_read_float(accessor, joint, matrix.data(), matrix.size());
    return matrix;
}

bool BindsDiffer(const BindMatrix& a, const BindMatrix& b)
{
    for (size_t i = 0; i < a.size(); ++i)
    {
        if (!(std::fabs(a[i] - b[i]) <= kBindTolerance))
            return true;
    }
    return false;
}

} // namespace

GltfSkinUnion UniteGltfSkins(const cgltf_data& document)
{
    GltfSkinUnion result;
    result.Remap.resize(document.skins_count);
    result.BindDiffers.resize(document.skins_count);
    // The union's index of each node, and the inverse bind matrix it keeps for it.
    std::vector<int32> unionIndexOfNode(document.nodes_count, -1);
    std::vector<BindMatrix> unionBinds;
    for (cgltf_size skinIndex = 0; skinIndex < document.skins_count; ++skinIndex)
    {
        const cgltf_skin& skin = document.skins[skinIndex];
        std::vector<uint16>& remap = result.Remap[skinIndex];
        std::vector<uint8>& differs = result.BindDiffers[skinIndex];
        remap.assign(skin.joints_count, 0u);
        differs.assign(skin.joints_count, 0u);
        for (cgltf_size joint = 0; joint < skin.joints_count; ++joint)
        {
            const cgltf_node* node = skin.joints[joint];
            if (!node || node < document.nodes || node >= document.nodes + document.nodes_count)
                continue;
            const size_t nodeIndex = static_cast<size_t>(node - document.nodes);
            const BindMatrix bind = ReadInverseBind(skin, joint);
            int32& unionIndex = unionIndexOfNode[nodeIndex];
            if (unionIndex < 0)
            {
                if (result.Joints.size() > std::numeric_limits<uint16>::max())
                    continue;
                unionIndex = static_cast<int32>(result.Joints.size());
                result.Joints.push_back({static_cast<int32>(nodeIndex), static_cast<uint32>(skinIndex),
                                         static_cast<uint32>(joint)});
                unionBinds.push_back(bind);
            }
            remap[joint] = static_cast<uint16>(unionIndex);
            differs[joint] = BindsDiffer(unionBinds[static_cast<size_t>(unionIndex)], bind) ? 1u : 0u;
        }
    }
    return result;
}

} // namespace GameEngine
