#pragma once

#include "Mathematics/Vector3.h"
#include "Mathematics/Vector4.h"
#include "Types/Types.h"

#include <string>
#include <string_view>
#include <vector>

namespace GameEngine::Animation
{

/// What a VRM file says about its avatar, beyond the glTF it is (VRM 1.0 `VRMC_vrm` and `VRMC_springBone`; a VRM 0.x
/// file's `VRM` extension is read into the same VRM 1.0 terms). Node, mesh and material indices are the glTF file's; a
/// glTF node is the bone of the same index in the model's skeleton. Positions and directions are in the model's axes after
/// the import's axis conversion, in metres.
struct VrmAvatar
{
    enum class SpecVersion : uint8
    {
        Vrm0, ///< The `VRM` extension. The model faces -Z.
        Vrm1, ///< `VRMC_vrm`. The model faces +Z.
    };

    /// Who may use the avatar and how. VRM 0.x terms map onto VRM 1.0's: allowedUserName OnlyAuthor,
    /// ExplicitlyLicensedPerson and Everyone are onlyAuthor, onlySeparatelyLicensedPerson and everyone;
    /// commercialUssageName Allow is corporation and Disallow personalNonProfit; violentUssageName and
    /// sexualUssageName Allow are true. A field the file omits keeps VRM 1.0's default, the most restrictive.
    struct Meta
    {
        std::string Name;
        std::string Version;
        std::vector<std::string> Authors;
        std::string CopyrightInformation;
        std::string ContactInformation;
        std::vector<std::string> References;
        /// VRM 1.0: the URL of the licence. VRM 0.x: otherLicenseUrl, the licence of a licenseName of Other.
        std::string LicenseUrl;
        /// VRM 0.x only: CC0, CC_BY, CC_BY_NC, CC_BY_SA, CC_BY_NC_SA, CC_BY_ND, CC_BY_NC_ND,
        /// Redistribution_Prohibited or Other. Empty for VRM 1.0.
        std::string LicenseName;
        /// VRM 1.0 otherLicenseUrl; VRM 0.x otherPermissionUrl.
        std::string OtherLicenseUrl;
        /// onlyAuthor, onlySeparatelyLicensedPerson or everyone.
        std::string AvatarPermission = "onlyAuthor";
        /// personalNonProfit, personalProfit or corporation.
        std::string CommercialUsage = "personalNonProfit";
        bool AllowExcessivelyViolentUsage = false;
        bool AllowExcessivelySexualUsage = false;
        bool AllowPoliticalOrReligiousUsage = false;
        bool AllowAntisocialOrHateUsage = false;
        /// required or unnecessary.
        std::string CreditNotation = "required";
        bool AllowRedistribution = false;
        /// prohibited, allowModification or allowModificationRedistribution.
        std::string Modification = "prohibited";
    };

    /// One bone of the humanoid: its VRM 1.0 name and its node. VRM 0.x thumb names move to VRM 1.0's
    /// (thumbProximal is thumbMetacarpal, thumbIntermediate is thumbProximal).
    struct HumanBone
    {
        std::string Name;
        int32 Node = -1;
    };

    enum class Override : uint8
    {
        None,
        Block, ///< While the expression is on, the overridden group is off.
        Blend, ///< The overridden group is scaled down by the expression's weight.
    };

    /// A morph target an expression moves: target `Target` of the mesh node `Node` draws (every primitive of it) to
    /// `Weight` (0..1) at the expression's full weight. When several nodes draw one mesh, `Node` is the first, as the
    /// model's Mesh::SourceNodeIndex names it.
    struct MorphBind
    {
        int32 Node = -1;
        uint32 Target = 0;
        float Weight = 1.0f;
    };

    /// A material color an expression moves: `Type` (color, emissionColor, shadeColor, matcapColor, rimColor or
    /// outlineColor) of glTF material `Material` to `Target` (linear RGBA) at the expression's full weight.
    struct ColorBind
    {
        int32 Material = -1;
        std::string Type;
        Mathematics::Vector4 Target{0.0f, 0.0f, 0.0f, 1.0f};
    };

    /// A face or body state set by weight. Presets have VRM 1.0 names: happy, angry, sad, relaxed, surprised, aa, ih,
    /// ou, ee, oh, blink, blinkLeft, blinkRight, lookUp, lookDown, lookLeft, lookRight, neutral. VRM 0.x presets map to
    /// them (joy happy, sorrow sad, fun relaxed, a aa, i ih, u ou, e ee, o oh, blink_l blinkLeft, ...); a VRM 0.x group
    /// without a preset keeps its own name, as a custom expression.
    struct Expression
    {
        std::string Name;
        bool IsPreset = false;
        /// The weight is 0 below 0.5 and 1 from it.
        bool IsBinary = false;
        Override OverrideBlink = Override::None;
        Override OverrideLookAt = Override::None;
        Override OverrideMouth = Override::None;
        std::vector<MorphBind> MorphBinds;
        std::vector<ColorBind> ColorBinds;
    };

    /// How far the eyes turn for a look: an input angle up to InputMaxDegrees maps to OutputScale (degrees for a bone
    /// look-at, an expression weight for an expression look-at) at most.
    struct RangeMap
    {
        float InputMaxDegrees = 90.0f;
        float OutputScale = 10.0f;
    };

    /// How the avatar looks at something: by turning the eye bones (bone) or by its look expressions (expression).
    struct LookAt
    {
        std::string Type = "bone";
        /// The point between the eyes, from the head bone, in the head's axes.
        Mathematics::Vector3 OffsetFromHead{0.0f, 0.0f, 0.0f};
        RangeMap HorizontalInner;
        RangeMap HorizontalOuter;
        RangeMap VerticalDown;
        RangeMap VerticalUp;
    };

    /// Whether a first-person camera shows glTF mesh `Mesh`: auto, both, thirdPersonOnly or firstPersonOnly.
    struct FirstPersonMesh
    {
        int32 Mesh = -1;
        std::string Type = "auto";
    };

    /// A sphere, or a capsule from Offset to Tail, on node `Node` (in its axes) that spring bones cannot enter.
    struct Collider
    {
        int32 Node = -1;
        bool Capsule = false;
        Mathematics::Vector3 Offset{0.0f, 0.0f, 0.0f};
        Mathematics::Vector3 Tail{0.0f, 0.0f, 0.0f};
        float Radius = 0.0f;
    };

    /// One swinging bone: node `Node` turns so that its tip follows a point that springs back to the bone's rest
    /// direction (Stiffness), falls (GravityPower along GravityDir, model axes) and keeps a part of its speed (1 minus
    /// DragForce). The tip is node `Tail`, a child of `Node`; -1 puts it 7 cm past the node, away from its parent.
    struct SpringJoint
    {
        int32 Node = -1;
        int32 Tail = -1;
        float HitRadius = 0.0f;
        float Stiffness = 1.0f;
        float GravityPower = 0.0f;
        Mathematics::Vector3 GravityDir{0.0f, -1.0f, 0.0f};
        float DragForce = 0.5f;
    };

    /// A chain or tree of spring joints, parents before children, that collides with Colliders (indices into
    /// VrmAvatar::Colliders). Center, when not -1, is the node whose motion the tips do not follow.
    struct Spring
    {
        std::string Name;
        std::vector<SpringJoint> Joints;
        std::vector<uint32> Colliders;
        int32 Center = -1;
    };

    /// A node that follows another (VRMC_node_constraint): it turns as its source turns from its rest (Rotation), only
    /// about its axis Axis (Roll), or so that its axis Axis points at its source (Aim), by Weight (0..1). Axis is in the
    /// node's own axes.
    struct Constraint
    {
        enum class Kind : uint8
        {
            Rotation,
            Roll,
            Aim,
        };
        Kind Type = Kind::Rotation;
        int32 Node = -1;
        int32 Source = -1;
        Mathematics::Vector3 Axis{1.0f, 0.0f, 0.0f};
        float Weight = 1.0f;
    };

    SpecVersion Version = SpecVersion::Vrm1;
    Meta AvatarMeta;
    std::vector<HumanBone> HumanBones;
    std::vector<Expression> Expressions;
    LookAt Look;
    std::vector<FirstPersonMesh> FirstPerson;
    std::vector<Collider> Colliders;
    std::vector<Spring> Springs;
    /// A node's constraint comes after those of the nodes above it.
    std::vector<Constraint> Constraints;

    /// The node of humanoid bone `name` (a VRM 1.0 name, such as head or leftUpperArm), or -1.
    int32 HumanBoneNode(std::string_view name) const;

    /// The index of expression `name` in Expressions, or -1.
    int32 FindExpression(std::string_view name) const;
};

/// The humanoid of a VRM animation (a .vrma file, `VRMC_vrm_animation`): which node of the file is which bone. Its
/// clips move those nodes from the file's rest pose.
struct VrmAnimationHumanoid
{
    std::vector<VrmAvatar::HumanBone> HumanBones;

    /// The node of humanoid bone `name`, or -1.
    int32 HumanBoneNode(std::string_view name) const;
};

} // namespace GameEngine::Animation
