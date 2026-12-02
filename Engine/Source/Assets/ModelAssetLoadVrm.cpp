#include "ModelAssetLoadVrm.h"

#include "Animation/Vrm/VrmAvatar.h"
#include "Logger/Logger.h"

#include <cgltf.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>

namespace GameEngine
{

namespace
{

using Json = nlohmann::json;
using Animation::VrmAvatar;
using Mathematics::Vector3;

// The parsed JSON of extension `name` in `extensions`, or a discarded value.
Json ParseExtension(const cgltf_extension* extensions, cgltf_size count, std::string_view name)
{
    for (cgltf_size i = 0; i < count; ++i)
    {
        if (extensions[i].name && name == extensions[i].name && extensions[i].data)
            return Json::parse(extensions[i].data, nullptr, false);
    }
    return Json(Json::value_t::discarded);
}

const Json* Member(const Json& object, std::string_view name)
{
    if (!object.is_object())
        return nullptr;
    const auto found = object.find(name);
    return found == object.end() ? nullptr : &*found;
}

std::string Text(const Json& object, std::string_view name, std::string fallback = {})
{
    const Json* value = Member(object, name);
    return value && value->is_string() ? value->get<std::string>() : std::move(fallback);
}

bool Flag(const Json& object, std::string_view name, bool fallback)
{
    const Json* value = Member(object, name);
    return value && value->is_boolean() ? value->get<bool>() : fallback;
}

float Number(const Json& object, std::string_view name, float fallback)
{
    const Json* value = Member(object, name);
    if (!value || !value->is_number())
        return fallback;
    const float number = value->get<float>();
    return std::isfinite(number) ? number : fallback;
}

// An index below `count`, or -1 when the member is absent, not an integer or out of range.
int32 Index(const Json& object, std::string_view name, size_t count)
{
    const Json* value = Member(object, name);
    if (!value || !value->is_number_integer())
        return -1;
    const int64 index = value->get<int64>();
    return index >= 0 && static_cast<uint64>(index) < count ? static_cast<int32>(index) : -1;
}

std::vector<std::string> Texts(const Json& object, std::string_view name)
{
    std::vector<std::string> texts;
    if (const Json* list = Member(object, name); list && list->is_array())
    {
        for (const Json& item : *list)
        {
            if (item.is_string())
                texts.push_back(item.get<std::string>());
        }
    }
    return texts;
}

bool ReadFloats(const Json* list, float* out, size_t count)
{
    if (!list || !list->is_array() || list->size() != count)
        return false;
    for (size_t i = 0; i < count; ++i)
    {
        if (!(*list)[i].is_number())
            return false;
        out[i] = (*list)[i].get<float>();
        if (!std::isfinite(out[i]))
            return false;
    }
    return true;
}

// The members x, y and z of a VRM 0.x vector object.
bool ReadXyz(const Json* object, float out[3])
{
    if (!object || !object->is_object())
        return false;
    const char* names[3] = {"x", "y", "z"};
    for (int i = 0; i < 3; ++i)
    {
        out[i] = Number(*object, names[i], 0.0f);
    }
    return true;
}

// The VRM data of the document, read in its terms, then turned into the model's axes.
class VrmReader
{
public:
    VrmReader(const cgltf_data& document, const ModelImport::AxisConversion& axes)
        : m_Document(document), m_Axes(axes)
    {
        m_FirstNodeOfMesh.assign(document.meshes_count, -1);
        for (cgltf_size node = 0; node < document.nodes_count; ++node)
        {
            const cgltf_mesh* mesh = document.nodes[node].mesh;
            if (mesh && m_FirstNodeOfMesh[static_cast<size_t>(mesh - document.meshes)] < 0)
                m_FirstNodeOfMesh[static_cast<size_t>(mesh - document.meshes)] = static_cast<int32>(node);
        }
    }

    size_t LeftOut() const { return m_LeftOut; }

    void ReadVrm1(const Json& vrm, const Json& springBone, VrmAvatar& avatar)
    {
        avatar.Version = VrmAvatar::SpecVersion::Vrm1;
        if (const Json* meta = Member(vrm, "meta"))
            ReadMeta1(*meta, avatar.AvatarMeta);
        if (const Json* bones = Member(vrm, "humanoid"); bones && Member(*bones, "humanBones"))
            avatar.HumanBones = ReadHumanBones1(*Member(*bones, "humanBones"));
        if (const Json* expressions = Member(vrm, "expressions"))
        {
            for (const char* group : {"preset", "custom"})
            {
                const Json* list = Member(*expressions, group);
                if (!list || !list->is_object())
                    continue;
                for (const auto& [name, expression] : list->items())
                    avatar.Expressions.push_back(ReadExpression1(name, std::string_view(group) == "preset", expression));
            }
        }
        if (const Json* lookAt = Member(vrm, "lookAt"))
            ReadLookAt1(*lookAt, avatar.Look);
        if (const Json* firstPerson = Member(vrm, "firstPerson"); firstPerson && Member(*firstPerson, "meshAnnotations"))
        {
            for (const Json& annotation : *Member(*firstPerson, "meshAnnotations"))
            {
                const int32 node = Index(annotation, "node", m_Document.nodes_count);
                const cgltf_mesh* mesh = node >= 0 ? m_Document.nodes[node].mesh : nullptr;
                if (!mesh)
                {
                    ++m_LeftOut;
                    continue;
                }
                avatar.FirstPerson.push_back(
                    {static_cast<int32>(mesh - m_Document.meshes), Text(annotation, "type", "auto")});
            }
        }
        if (!springBone.is_discarded())
            ReadSprings1(springBone, avatar);
        ReadConstraints(avatar);
    }

    void ReadVrm0(const Json& vrm, VrmAvatar& avatar)
    {
        avatar.Version = VrmAvatar::SpecVersion::Vrm0;
        if (const Json* meta = Member(vrm, "meta"))
            ReadMeta0(*meta, avatar.AvatarMeta);
        if (const Json* humanoid = Member(vrm, "humanoid"); humanoid && Member(*humanoid, "humanBones"))
            avatar.HumanBones = ReadHumanBones0(*Member(*humanoid, "humanBones"));
        if (const Json* master = Member(vrm, "blendShapeMaster"); master && Member(*master, "blendShapeGroups"))
        {
            for (const Json& group : *Member(*master, "blendShapeGroups"))
                avatar.Expressions.push_back(ReadExpression0(group));
        }
        if (const Json* firstPerson = Member(vrm, "firstPerson"))
            ReadFirstPerson0(*firstPerson, avatar);
        if (const Json* secondary = Member(vrm, "secondaryAnimation"))
            ReadSprings0(*secondary, avatar);
    }

    std::vector<VrmAvatar::HumanBone> ReadHumanBones1(const Json& bones)
    {
        std::vector<VrmAvatar::HumanBone> result;
        if (!bones.is_object())
            return result;
        for (const auto& [name, bone] : bones.items())
        {
            const int32 node = Index(bone, "node", m_Document.nodes_count);
            if (node < 0)
            {
                ++m_LeftOut;
                continue;
            }
            result.push_back({name, node});
        }
        return result;
    }

private:
    Vector3 Point(const float source[3], bool vrm0) const
    {
        // VRM 0.x writes collider offsets, gravity and the eye offset with Z reversed against the glTF nodes.
        const ModelImport::Vec3 v =
            ModelImport::ConvertVec3({source[0], source[1], vrm0 ? -source[2] : source[2]}, m_Axes, 1.0f);
        return {v.x, v.y, v.z};
    }

    static VrmAvatar::Override ReadOverride(const Json& expression, std::string_view name)
    {
        const std::string value = Text(expression, name, "none");
        return value == "block" ? VrmAvatar::Override::Block
               : value == "blend" ? VrmAvatar::Override::Blend
                                  : VrmAvatar::Override::None;
    }

    // A morph bind of target `target` of glTF mesh `mesh`, or nothing when the mesh or the target does not exist.
    bool AddMorphBind(int32 mesh, const Json& target, float weight, VrmAvatar::Expression& expression)
    {
        const bool known = mesh >= 0 && static_cast<size_t>(mesh) < m_FirstNodeOfMesh.size();
        const int32 node = known ? m_FirstNodeOfMesh[static_cast<size_t>(mesh)] : -1;
        const cgltf_mesh* source = known ? &m_Document.meshes[mesh] : nullptr;
        const size_t targets = source && source->primitives_count > 0 ? source->primitives[0].targets_count : 0;
        if (node < 0 || !target.is_number_integer() || target.get<int64>() < 0 ||
            static_cast<uint64>(target.get<int64>()) >= targets || !std::isfinite(weight))
        {
            ++m_LeftOut;
            return false;
        }
        expression.MorphBinds.push_back({node, static_cast<uint32>(target.get<int64>()), weight});
        return true;
    }

    VrmAvatar::Expression ReadExpression1(const std::string& name, bool preset, const Json& source)
    {
        VrmAvatar::Expression expression;
        expression.Name = name;
        expression.IsPreset = preset;
        expression.IsBinary = Flag(source, "isBinary", false);
        expression.OverrideBlink = ReadOverride(source, "overrideBlink");
        expression.OverrideLookAt = ReadOverride(source, "overrideLookAt");
        expression.OverrideMouth = ReadOverride(source, "overrideMouth");
        if (const Json* binds = Member(source, "morphTargetBinds"); binds && binds->is_array())
        {
            for (const Json& bind : *binds)
            {
                const int32 node = Index(bind, "node", m_Document.nodes_count);
                const cgltf_mesh* mesh = node >= 0 ? m_Document.nodes[node].mesh : nullptr;
                const Json* target = Member(bind, "index");
                if (!mesh || !target)
                {
                    ++m_LeftOut;
                    continue;
                }
                AddMorphBind(static_cast<int32>(mesh - m_Document.meshes), *target, Number(bind, "weight", 1.0f),
                             expression);
            }
        }
        if (const Json* binds = Member(source, "materialColorBinds"); binds && binds->is_array())
        {
            for (const Json& bind : *binds)
            {
                VrmAvatar::ColorBind color;
                color.Material = Index(bind, "material", m_Document.materials_count);
                color.Type = Text(bind, "type");
                float target[4];
                if (color.Material < 0 || color.Type.empty() || !ReadFloats(Member(bind, "targetValue"), target, 4))
                {
                    ++m_LeftOut;
                    continue;
                }
                color.Target = {target[0], target[1], target[2], target[3]};
                expression.ColorBinds.push_back(std::move(color));
            }
        }
        return expression;
    }

    VrmAvatar::Expression ReadExpression0(const Json& group)
    {
        // VRM 0.x presets in VRM 1.0's names.
        static constexpr std::pair<std::string_view, std::string_view> kPresets[] = {
            {"neutral", "neutral"}, {"a", "aa"},          {"i", "ih"},           {"u", "ou"},
            {"e", "ee"},            {"o", "oh"},          {"blink", "blink"},    {"joy", "happy"},
            {"angry", "angry"},     {"sorrow", "sad"},    {"fun", "relaxed"},    {"lookup", "lookUp"},
            {"lookdown", "lookDown"}, {"lookleft", "lookLeft"}, {"lookright", "lookRight"},
            {"blink_l", "blinkLeft"}, {"blink_r", "blinkRight"},
        };
        VrmAvatar::Expression expression;
        const std::string preset = Text(group, "presetName", "unknown");
        const auto found = std::find_if(std::begin(kPresets), std::end(kPresets),
                                        [&](const auto& pair) { return pair.first == preset; });
        expression.IsPreset = found != std::end(kPresets);
        expression.Name = expression.IsPreset ? std::string(found->second) : Text(group, "name");
        expression.IsBinary = Flag(group, "isBinary", false);
        if (const Json* binds = Member(group, "binds"); binds && binds->is_array())
        {
            for (const Json& bind : *binds)
            {
                const int32 mesh = Index(bind, "mesh", m_Document.meshes_count);
                const Json* target = Member(bind, "index");
                if (mesh < 0 || !target)
                {
                    ++m_LeftOut;
                    continue;
                }
                // VRM 0.x weights are 0..100.
                AddMorphBind(mesh, *target, Number(bind, "weight", 100.0f) / 100.0f, expression);
            }
        }
        if (const Json* values = Member(group, "materialValues"); values && values->is_array())
        {
            static constexpr std::pair<std::string_view, std::string_view> kProperties[] = {
                {"_Color", "color"},          {"_EmissionColor", "emissionColor"}, {"_ShadeColor", "shadeColor"},
                {"_RimColor", "rimColor"},    {"_OutlineColor", "outlineColor"},
            };
            for (const Json& value : *values)
            {
                const std::string property = Text(value, "propertyName");
                const auto type = std::find_if(std::begin(kProperties), std::end(kProperties),
                                               [&](const auto& pair) { return pair.first == property; });
                const int32 material = MaterialNamed(Text(value, "materialName"));
                float target[4];
                if (type == std::end(kProperties) || material < 0 || !ReadFloats(Member(value, "targetValue"), target, 4))
                {
                    ++m_LeftOut;
                    continue;
                }
                expression.ColorBinds.push_back({material, std::string(type->second), {target[0], target[1], target[2], target[3]}});
            }
        }
        return expression;
    }

    int32 MaterialNamed(const std::string& name) const
    {
        for (cgltf_size i = 0; i < m_Document.materials_count; ++i)
        {
            if (m_Document.materials[i].name && name == m_Document.materials[i].name)
                return static_cast<int32>(i);
        }
        return -1;
    }

    static void ReadMeta1(const Json& meta, VrmAvatar::Meta& out)
    {
        out.Name = Text(meta, "name");
        out.Version = Text(meta, "version");
        out.Authors = Texts(meta, "authors");
        out.CopyrightInformation = Text(meta, "copyrightInformation");
        out.ContactInformation = Text(meta, "contactInformation");
        out.References = Texts(meta, "references");
        out.LicenseUrl = Text(meta, "licenseUrl");
        out.OtherLicenseUrl = Text(meta, "otherLicenseUrl");
        out.AvatarPermission = Text(meta, "avatarPermission", out.AvatarPermission);
        out.CommercialUsage = Text(meta, "commercialUsage", out.CommercialUsage);
        out.AllowExcessivelyViolentUsage = Flag(meta, "allowExcessivelyViolentUsage", false);
        out.AllowExcessivelySexualUsage = Flag(meta, "allowExcessivelySexualUsage", false);
        out.AllowPoliticalOrReligiousUsage = Flag(meta, "allowPoliticalOrReligiousUsage", false);
        out.AllowAntisocialOrHateUsage = Flag(meta, "allowAntisocialOrHateUsage", false);
        out.CreditNotation = Text(meta, "creditNotation", out.CreditNotation);
        out.AllowRedistribution = Flag(meta, "allowRedistribution", false);
        out.Modification = Text(meta, "modification", out.Modification);
    }

    static void ReadMeta0(const Json& meta, VrmAvatar::Meta& out)
    {
        out.Name = Text(meta, "title");
        out.Version = Text(meta, "version");
        if (std::string author = Text(meta, "author"); !author.empty())
            out.Authors.push_back(std::move(author));
        out.ContactInformation = Text(meta, "contactInformation");
        if (std::string reference = Text(meta, "reference"); !reference.empty())
            out.References.push_back(std::move(reference));
        out.LicenseName = Text(meta, "licenseName");
        out.LicenseUrl = Text(meta, "otherLicenseUrl");
        out.OtherLicenseUrl = Text(meta, "otherPermissionUrl");
        const std::string user = Text(meta, "allowedUserName");
        out.AvatarPermission = user == "Everyone" ? "everyone"
                               : user == "ExplicitlyLicensedPerson" ? "onlySeparatelyLicensedPerson"
                                                                    : "onlyAuthor";
        out.CommercialUsage = Text(meta, "commercialUssageName") == "Allow" ? "corporation" : "personalNonProfit";
        out.AllowExcessivelyViolentUsage = Text(meta, "violentUssageName") == "Allow";
        out.AllowExcessivelySexualUsage = Text(meta, "sexualUssageName") == "Allow";
        out.AllowRedistribution = out.LicenseName != "Redistribution_Prohibited" && !out.LicenseName.empty() &&
                                  out.LicenseName != "Other";
    }

    std::vector<VrmAvatar::HumanBone> ReadHumanBones0(const Json& bones)
    {
        std::vector<VrmAvatar::HumanBone> result;
        if (!bones.is_array())
            return result;
        for (const Json& bone : bones)
        {
            std::string name = Text(bone, "bone");
            const int32 node = Index(bone, "node", m_Document.nodes_count);
            if (name.empty() || node < 0)
            {
                ++m_LeftOut;
                continue;
            }
            // VRM 1.0 renamed the thumb: 0.x's proximal is its metacarpal, 0.x's intermediate its proximal.
            for (const char* side : {"left", "right"})
            {
                if (name == std::string(side) + "ThumbProximal")
                    name = std::string(side) + "ThumbMetacarpal";
                else if (name == std::string(side) + "ThumbIntermediate")
                    name = std::string(side) + "ThumbProximal";
            }
            result.push_back({std::move(name), node});
        }
        return result;
    }

    static VrmAvatar::RangeMap ReadRangeMap1(const Json& lookAt, std::string_view name)
    {
        VrmAvatar::RangeMap map;
        if (const Json* range = Member(lookAt, name))
        {
            map.InputMaxDegrees = Number(*range, "inputMaxValue", map.InputMaxDegrees);
            map.OutputScale = Number(*range, "outputScale", map.OutputScale);
        }
        return map;
    }

    void ReadLookAt1(const Json& lookAt, VrmAvatar::LookAt& out) const
    {
        out.Type = Text(lookAt, "type", out.Type);
        float offset[3];
        if (ReadFloats(Member(lookAt, "offsetFromHeadBone"), offset, 3))
            out.OffsetFromHead = Point(offset, false);
        out.HorizontalInner = ReadRangeMap1(lookAt, "rangeMapHorizontalInner");
        out.HorizontalOuter = ReadRangeMap1(lookAt, "rangeMapHorizontalOuter");
        out.VerticalDown = ReadRangeMap1(lookAt, "rangeMapVerticalDown");
        out.VerticalUp = ReadRangeMap1(lookAt, "rangeMapVerticalUp");
    }

    // A VRM 0.x look-at curve: its xRange is the input's largest angle and its yRange the output's largest value.
    static VrmAvatar::RangeMap ReadCurve0(const Json& firstPerson, std::string_view name)
    {
        VrmAvatar::RangeMap map;
        if (const Json* range = Member(firstPerson, name))
        {
            map.InputMaxDegrees = Number(*range, "xRange", map.InputMaxDegrees);
            map.OutputScale = Number(*range, "yRange", map.OutputScale);
        }
        return map;
    }

    void ReadFirstPerson0(const Json& firstPerson, VrmAvatar& avatar)
    {
        float offset[3];
        if (ReadXyz(Member(firstPerson, "firstPersonBoneOffset"), offset))
            avatar.Look.OffsetFromHead = Point(offset, true);
        avatar.Look.Type = Text(firstPerson, "lookAtTypeName") == "BlendShape" ? "expression" : "bone";
        avatar.Look.HorizontalInner = ReadCurve0(firstPerson, "lookAtHorizontalInner");
        avatar.Look.HorizontalOuter = ReadCurve0(firstPerson, "lookAtHorizontalOuter");
        avatar.Look.VerticalDown = ReadCurve0(firstPerson, "lookAtVerticalDown");
        avatar.Look.VerticalUp = ReadCurve0(firstPerson, "lookAtVerticalUp");
        if (const Json* annotations = Member(firstPerson, "meshAnnotations"); annotations && annotations->is_array())
        {
            for (const Json& annotation : *annotations)
            {
                const int32 mesh = Index(annotation, "mesh", m_Document.meshes_count);
                if (mesh < 0)
                {
                    ++m_LeftOut;
                    continue;
                }
                std::string type = Text(annotation, "firstPersonFlag", "Auto");
                if (!type.empty())
                    type[0] = static_cast<char>(std::tolower(static_cast<unsigned char>(type[0])));
                avatar.FirstPerson.push_back({mesh, std::move(type)});
            }
        }
    }

    void ReadSprings1(const Json& springBone, VrmAvatar& avatar)
    {
        if (const Json* colliders = Member(springBone, "colliders"); colliders && colliders->is_array())
        {
            for (const Json& source : *colliders)
                avatar.Colliders.push_back(ReadCollider1(source));
        }
        // The colliders of each group; a collider that was left out keeps its slot with node -1.
        std::vector<std::vector<uint32>> groups;
        if (const Json* list = Member(springBone, "colliderGroups"); list && list->is_array())
        {
            for (const Json& group : *list)
            {
                std::vector<uint32>& members = groups.emplace_back();
                if (const Json* indices = Member(group, "colliders"); indices && indices->is_array())
                {
                    for (const Json& index : *indices)
                    {
                        if (index.is_number_integer() && index.get<int64>() >= 0 &&
                            static_cast<uint64>(index.get<int64>()) < avatar.Colliders.size())
                            members.push_back(static_cast<uint32>(index.get<int64>()));
                    }
                }
            }
        }
        const Json* springs = Member(springBone, "springs");
        if (!springs || !springs->is_array())
            return;
        for (const Json& source : *springs)
        {
            VrmAvatar::Spring spring;
            spring.Name = Text(source, "name");
            spring.Center = Index(source, "center", m_Document.nodes_count);
            spring.Colliders = CollidersOfGroups(source, groups);
            std::vector<VrmAvatar::SpringJoint> chain;
            if (const Json* joints = Member(source, "joints"); joints && joints->is_array())
            {
                for (const Json& joint : *joints)
                {
                    VrmAvatar::SpringJoint read;
                    read.Node = Index(joint, "node", m_Document.nodes_count);
                    if (read.Node < 0)
                    {
                        ++m_LeftOut;
                        continue;
                    }
                    read.HitRadius = Number(joint, "hitRadius", 0.0f);
                    read.Stiffness = Number(joint, "stiffness", 1.0f);
                    read.GravityPower = Number(joint, "gravityPower", 0.0f);
                    read.DragForce = Number(joint, "dragForce", 0.5f);
                    float gravity[3] = {0.0f, -1.0f, 0.0f};
                    ReadFloats(Member(joint, "gravityDir"), gravity, 3);
                    read.GravityDir = Point(gravity, false);
                    chain.push_back(read);
                }
            }
            // Each joint swings toward the next; the last joint is only the tip of the one before it.
            for (size_t i = 0; i + 1 < chain.size(); ++i)
            {
                chain[i].Tail = chain[i + 1].Node;
                spring.Joints.push_back(chain[i]);
            }
            if (!spring.Joints.empty())
                avatar.Springs.push_back(std::move(spring));
        }
    }

    // VRMC_node_constraint on the nodes, parents before children.
    void ReadConstraints(VrmAvatar& avatar)
    {
        static constexpr std::pair<std::string_view, std::array<float, 3>> kAimAxes[] = {
            {"PositiveX", {1, 0, 0}}, {"NegativeX", {-1, 0, 0}}, {"PositiveY", {0, 1, 0}},
            {"NegativeY", {0, -1, 0}}, {"PositiveZ", {0, 0, 1}}, {"NegativeZ", {0, 0, -1}},
        };
        static constexpr std::pair<std::string_view, std::array<float, 3>> kRollAxes[] = {
            {"X", {1, 0, 0}}, {"Y", {0, 1, 0}}, {"Z", {0, 0, 1}},
        };
        std::vector<std::pair<size_t, VrmAvatar::Constraint>> found;
        for (cgltf_size node = 0; node < m_Document.nodes_count; ++node)
        {
            const cgltf_node& source = m_Document.nodes[node];
            const Json extension = ParseExtension(source.extensions, source.extensions_count, "VRMC_node_constraint");
            const Json* constraint = Member(extension, "constraint");
            if (!constraint)
                continue;
            VrmAvatar::Constraint read;
            read.Node = static_cast<int32>(node);
            const Json* body = nullptr;
            const std::pair<std::string_view, std::array<float, 3>>* axis = nullptr;
            if ((body = Member(*constraint, "rotation")))
                read.Type = VrmAvatar::Constraint::Kind::Rotation;
            else if ((body = Member(*constraint, "roll")))
            {
                read.Type = VrmAvatar::Constraint::Kind::Roll;
                const std::string name = Text(*body, "rollAxis");
                axis = std::find_if(std::begin(kRollAxes), std::end(kRollAxes), [&](const auto& pair) { return pair.first == name; });
                axis = axis == std::end(kRollAxes) ? nullptr : axis;
            }
            else if ((body = Member(*constraint, "aim")))
            {
                read.Type = VrmAvatar::Constraint::Kind::Aim;
                const std::string name = Text(*body, "aimAxis");
                axis = std::find_if(std::begin(kAimAxes), std::end(kAimAxes), [&](const auto& pair) { return pair.first == name; });
                axis = axis == std::end(kAimAxes) ? nullptr : axis;
            }
            read.Source = body ? Index(*body, "source", m_Document.nodes_count) : -1;
            read.Weight = body ? std::clamp(Number(*body, "weight", 1.0f), 0.0f, 1.0f) : 0.0f;
            if (!body || read.Source < 0 || read.Source == read.Node ||
                (read.Type != VrmAvatar::Constraint::Kind::Rotation && !axis))
            {
                ++m_LeftOut;
                continue;
            }
            if (axis)
            {
                const ModelImport::Vec3 v = ModelImport::ConvertVec3({axis->second[0], axis->second[1], axis->second[2]}, m_Axes, 1.0f);
                read.Axis = {v.x, v.y, v.z};
            }
            size_t depth = 0;
            for (const cgltf_node* above = source.parent; above && depth < 4096; above = above->parent)
                ++depth;
            found.emplace_back(depth, read);
        }
        std::stable_sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        for (const auto& [depth, constraint] : found)
            avatar.Constraints.push_back(constraint);
    }

    VrmAvatar::Collider ReadCollider1(const Json& source)
    {
        VrmAvatar::Collider collider;
        collider.Node = Index(source, "node", m_Document.nodes_count);
        const Json* shape = Member(source, "shape");
        const Json* sphere = shape ? Member(*shape, "sphere") : nullptr;
        const Json* capsule = shape ? Member(*shape, "capsule") : nullptr;
        const Json* body = sphere ? sphere : capsule;
        float offset[3] = {0.0f, 0.0f, 0.0f};
        float tail[3] = {0.0f, 0.0f, 0.0f};
        if (collider.Node < 0 || !body)
        {
            ++m_LeftOut;
            collider.Node = -1;
            return collider;
        }
        ReadFloats(Member(*body, "offset"), offset, 3);
        collider.Offset = Point(offset, false);
        collider.Radius = std::max(0.0f, Number(*body, "radius", 0.0f));
        collider.Capsule = capsule != nullptr && sphere == nullptr;
        if (collider.Capsule)
        {
            ReadFloats(Member(*body, "tail"), tail, 3);
            collider.Tail = Point(tail, false);
        }
        return collider;
    }

    static std::vector<uint32> CollidersOfGroups(const Json& source, const std::vector<std::vector<uint32>>& groups)
    {
        std::vector<uint32> colliders;
        if (const Json* indices = Member(source, "colliderGroups"); indices && indices->is_array())
        {
            for (const Json& index : *indices)
            {
                if (!index.is_number_integer() || index.get<int64>() < 0 ||
                    static_cast<uint64>(index.get<int64>()) >= groups.size())
                    continue;
                for (uint32 collider : groups[static_cast<size_t>(index.get<int64>())])
                {
                    if (std::find(colliders.begin(), colliders.end(), collider) == colliders.end())
                        colliders.push_back(collider);
                }
            }
        }
        return colliders;
    }

    void ReadSprings0(const Json& secondary, VrmAvatar& avatar)
    {
        std::vector<std::vector<uint32>> groups;
        if (const Json* list = Member(secondary, "colliderGroups"); list && list->is_array())
        {
            for (const Json& group : *list)
            {
                std::vector<uint32>& members = groups.emplace_back();
                const int32 node = Index(group, "node", m_Document.nodes_count);
                const Json* colliders = Member(group, "colliders");
                if (node < 0 || !colliders || !colliders->is_array())
                {
                    ++m_LeftOut;
                    continue;
                }
                for (const Json& source : *colliders)
                {
                    VrmAvatar::Collider collider;
                    collider.Node = node;
                    float offset[3] = {0.0f, 0.0f, 0.0f};
                    ReadXyz(Member(source, "offset"), offset);
                    collider.Offset = Point(offset, true);
                    collider.Radius = std::max(0.0f, Number(source, "radius", 0.0f));
                    members.push_back(static_cast<uint32>(avatar.Colliders.size()));
                    avatar.Colliders.push_back(collider);
                }
            }
        }
        const Json* boneGroups = Member(secondary, "boneGroups");
        if (!boneGroups || !boneGroups->is_array())
            return;
        // A node two groups name swings with the first.
        std::vector<uint8> taken(m_Document.nodes_count, 0u);
        for (const Json& group : *boneGroups)
        {
            VrmAvatar::Spring spring;
            spring.Name = Text(group, "comment");
            spring.Center = Index(group, "center", m_Document.nodes_count);
            spring.Colliders = CollidersOfGroups(group, groups);
            VrmAvatar::SpringJoint settings;
            settings.HitRadius = Number(group, "hitRadius", 0.02f);
            settings.Stiffness = Number(group, "stiffiness", 1.0f);
            settings.GravityPower = Number(group, "gravityPower", 0.0f);
            settings.DragForce = Number(group, "dragForce", 0.4f);
            float gravity[3] = {0.0f, -1.0f, 0.0f};
            ReadXyz(Member(group, "gravityDir"), gravity);
            settings.GravityDir = Point(gravity, true);
            if (const Json* bones = Member(group, "bones"); bones && bones->is_array())
            {
                for (const Json& bone : *bones)
                {
                    if (!bone.is_number_integer() || bone.get<int64>() < 0 ||
                        static_cast<uint64>(bone.get<int64>()) >= m_Document.nodes_count)
                    {
                        ++m_LeftOut;
                        continue;
                    }
                    AddSubtree(static_cast<size_t>(bone.get<int64>()), settings, taken, spring);
                }
            }
            if (!spring.Joints.empty())
                avatar.Springs.push_back(std::move(spring));
        }
    }

    // Every node of the subtree at `root`, parents first: VRM 0.x swings each node toward its first child, and a
    // node without children toward a tip past it.
    void AddSubtree(size_t root, const VrmAvatar::SpringJoint& settings, std::vector<uint8>& taken,
                    VrmAvatar::Spring& spring) const
    {
        std::vector<const cgltf_node*> open{&m_Document.nodes[root]};
        while (!open.empty())
        {
            const cgltf_node* node = open.back();
            open.pop_back();
            const size_t index = static_cast<size_t>(node - m_Document.nodes);
            if (taken[index])
                continue;
            taken[index] = 1u;
            VrmAvatar::SpringJoint joint = settings;
            joint.Node = static_cast<int32>(index);
            joint.Tail = node->children_count > 0 ? static_cast<int32>(node->children[0] - m_Document.nodes) : -1;
            spring.Joints.push_back(joint);
            for (cgltf_size child = node->children_count; child > 0; --child)
                open.push_back(node->children[child - 1]);
        }
    }

    const cgltf_data& m_Document;
    const ModelImport::AxisConversion& m_Axes;
    std::vector<int32> m_FirstNodeOfMesh;
    size_t m_LeftOut = 0;
};

} // namespace

std::shared_ptr<const Animation::VrmAvatar> ReadVrmAvatar(const cgltf_data& document,
                                                          const ModelImport::AxisConversion& axes,
                                                          const std::filesystem::path& path)
{
    const Json vrm1 = ParseExtension(document.data_extensions, document.data_extensions_count, "VRMC_vrm");
    const Json vrm0 = vrm1.is_object()
                          ? Json(Json::value_t::discarded)
                          : ParseExtension(document.data_extensions, document.data_extensions_count, "VRM");
    if (!vrm1.is_object() && !vrm0.is_object())
        return nullptr;
    auto avatar = std::make_shared<Animation::VrmAvatar>();
    VrmReader reader(document, axes);
    if (vrm1.is_object())
        reader.ReadVrm1(vrm1, ParseExtension(document.data_extensions, document.data_extensions_count, "VRMC_springBone"),
                        *avatar);
    else
        reader.ReadVrm0(vrm0, *avatar);
    if (reader.LeftOut() > 0)
        Logger::Log::Warning("VRM '{}': {} entries name a node, mesh, morph target or material the file does not have, "
                             "or are not in the shape the VRM specification gives them; they are left out.",
                             path.generic_string(), reader.LeftOut());
    if (avatar->HumanBoneNode("hips") < 0 || avatar->HumanBoneNode("head") < 0)
        Logger::Log::Warning("VRM '{}' names no hips or no head bone: humanoid clips and head turns do not move it.",
                             path.generic_string());
    return avatar;
}

std::shared_ptr<const Animation::VrmAnimationHumanoid> ReadVrmAnimationHumanoid(const cgltf_data& document,
                                                                                const std::filesystem::path& path)
{
    const Json animation =
        ParseExtension(document.data_extensions, document.data_extensions_count, "VRMC_vrm_animation");
    if (!animation.is_object())
        return nullptr;
    auto humanoid = std::make_shared<Animation::VrmAnimationHumanoid>();
    const ModelImport::AxisConversion unused{};
    VrmReader reader(document, unused);
    if (const Json* bones = Member(animation, "humanoid"); bones && Member(*bones, "humanBones"))
        humanoid->HumanBones = reader.ReadHumanBones1(*Member(*bones, "humanBones"));
    if (reader.LeftOut() > 0 || humanoid->HumanBoneNode("hips") < 0)
        Logger::Log::Warning("VRM animation '{}': {} humanoid bones name no node of the file{}.", path.generic_string(),
                             reader.LeftOut(), humanoid->HumanBoneNode("hips") < 0 ? ", and it has no hips" : "");
    return humanoid;
}

std::vector<uint8> VrmToonMaterials(const cgltf_data& document)
{
    std::vector<uint8> toon;
    const bool vrm1 = std::any_of(document.data_extensions, document.data_extensions + document.data_extensions_count,
                                  [](const cgltf_extension& extension)
                                  { return extension.name && std::strcmp(extension.name, "VRMC_vrm") == 0; });
    if (vrm1)
    {
        toon.assign(document.materials_count, 0u);
        for (cgltf_size i = 0; i < document.materials_count; ++i)
        {
            const cgltf_material& material = document.materials[i];
            toon[i] = std::any_of(material.extensions, material.extensions + material.extensions_count,
                                  [](const cgltf_extension& extension)
                                  { return extension.name && std::strcmp(extension.name, "VRMC_materials_mtoon") == 0; })
                          ? 1u
                          : 0u;
        }
        return toon;
    }
    const Json vrm0 = ParseExtension(document.data_extensions, document.data_extensions_count, "VRM");
    const Json* properties = Member(vrm0, "materialProperties");
    if (!properties || !properties->is_array())
        return toon;
    toon.assign(document.materials_count, 0u);
    for (const Json& property : *properties)
    {
        // VRM 0.x draws a material with MToon or one of its unlit shaders; any other is the glTF material as it is.
        const std::string shader = Text(property, "shader");
        const bool unlit = shader == "VRM/MToon" || shader.starts_with("VRM/Unlit") || shader.starts_with("UniGLTF/UniUnlit");
        for (cgltf_size i = 0; i < document.materials_count; ++i)
        {
            if (document.materials[i].name && Text(property, "name") == document.materials[i].name)
                toon[i] = unlit ? 1u : 0u;
        }
    }
    return toon;
}

} // namespace GameEngine
