// UIElementTreeABI.cpp — the STRUCTURE exports of the element ABI: create a child, fill an
// element from a layout asset, find a descendant, clear the children. Split from
// UIElementABI.cpp, which owns identity, liveness, classes and subscription; this file owns
// nothing but the shape of the tree.
//
// THE ATTACHMENT RULE: every export works on an element that resolves, which means one reachable
// from the published gameplay host's root, and every element it creates is added under that
// element on the spot. So a new element is reachable the moment its id is handed out, and nothing
// here creates a detached element that the rest of the element ABI could not address. A script
// that wants to build a subtree before showing it builds it under a hidden parent
// (GE_UIElement_SetDisplay).
//
// Repeated ids are allowed: a layout instantiated twice puts the same ids in the tree twice, and
// GE_UIElement_FindDescendant scoped to each copy's root tells them apart.
//
// Removal during event dispatch: GE_UIElement_ClearChildren destroys at the next safe point when
// called from inside a UI callback (UIElement::RemoveAllChildren's deferral), so a handler may
// clear the list it was clicked in; ids it held stop resolving once the clear lands.
//
// Ported from the runtime UI patch for Open Engine that runs the owner's converted Unity games
// (unity_conversion_toolkit, engine-patches/openengine), which shares these foundations.
//
// Safety contract, threading, and why every call re-resolves by instance id: see
// UIElementABI.cpp, identical here.

#include "Scripting/ScriptingABI.h" // GE_API, GE_CDECL, GE_Result

#include "Engine/GameUI/GameplayUI.h"

#include "UI/Controls/ScrollView.h"
#include "UI/Registration/ElementRegistration.h"
#include "UI/UIElement.h"
#include "UI/UIManager.h"
#include "Types/StringId.h"

#include <memory>
#include <string>
#include <string_view>

namespace
{

// Same resolution as UIElementABI.cpp: null when there is no published gameplay host, when the
// element was destroyed, or when it is no longer reachable from the host's root.
GameEngine::UIElement* ResolveElement(uint64_t instanceId)
{
    GameEngine::UIManager* ui = GameEngine::GameUI::GetUIManager();
    return ui ? ui->FindElementByInstanceId(instanceId) : nullptr;
}

// Where a script's children of `el` go. A scroll view's own children are its scrolling machinery
// (clip viewport, scrollbars); what it scrolls lives in its content viewport, so children are
// created in, instantiated into and cleared from that instead.
GameEngine::UIElement* ContentParent(GameEngine::UIElement* el)
{
    if (auto* scroll = dynamic_cast<GameEngine::ScrollView*>(el))
        if (GameEngine::UIElement* viewport = scroll->GetViewport())
            return viewport;
    return el;
}

} // namespace

extern "C"
{

GE_API GE_Result GE_CDECL GE_UIElement_CreateChild(uint64_t parentInstanceId, const char* tagLower,
                                                   uint64_t* outInstanceId)
{
    try
    {
        if (!outInstanceId)
            return GE_Result_InvalidArg;
        *outInstanceId = 0;
        if (!tagLower || *tagLower == '\0')
            return GE_Result_InvalidArg;
        GameEngine::UIElement* parent = ContentParent(ResolveElement(parentInstanceId));
        if (!parent)
            return GE_Result_NotFound;
        std::unique_ptr<GameEngine::UIElement> child =
            GameEngine::UIRegistration::ElementFactoryRegistry::Instance().Create(std::string_view{tagLower});
        if (!child)
            return GE_Result_InvalidArg;
        GameEngine::UIElement* raw = child.get();
        parent->AddChild(std::move(child));
        *outInstanceId = raw->GetInstanceId();
        return GE_Result_Ok;
    }
    catch (...)
    {
        return GE_Result_Fail;
    }
}

GE_API GE_Result GE_CDECL GE_UIElement_InstantiateLayout(uint64_t parentInstanceId, const char* assetPath)
{
    try
    {
        if (!assetPath || *assetPath == '\0')
            return GE_Result_InvalidArg;
        GameEngine::UIElement* parent = ContentParent(ResolveElement(parentInstanceId));
        if (!parent)
            return GE_Result_NotFound;
        GameEngine::UIManager* ui = GameEngine::GameUI::GetUIManager();
        return ui && ui->InstantiateLayoutChildrenFromAssetPath(parent, assetPath) ? GE_Result_Ok
                                                                                     : GE_Result_NotFound;
    }
    catch (...)
    {
        return GE_Result_Fail;
    }
}

GE_API GE_Result GE_CDECL GE_UIElement_FindDescendant(uint64_t rootInstanceId, const char* id,
                                                      uint64_t* outInstanceId)
{
    try
    {
        if (!outInstanceId)
            return GE_Result_InvalidArg;
        *outInstanceId = 0;
        if (!id || *id == '\0')
            return GE_Result_InvalidArg;
        GameEngine::UIElement* root = ResolveElement(rootInstanceId);
        if (!root)
            return GE_Result_NotFound;
        GameEngine::UIElement* found = root->FindById(GameEngine::HashStringId(id));
        if (!found)
            return GE_Result_NotFound;
        *outInstanceId = found->GetInstanceId();
        return GE_Result_Ok;
    }
    catch (...)
    {
        return GE_Result_Fail;
    }
}

GE_API GE_Result GE_CDECL GE_UIElement_ClearChildren(uint64_t instanceId)
{
    try
    {
        GameEngine::UIElement* el = ContentParent(ResolveElement(instanceId));
        if (!el)
            return GE_Result_NotFound;
        el->RemoveAllChildren();
        return GE_Result_Ok;
    }
    catch (...)
    {
        return GE_Result_Fail;
    }
}

} // extern "C"
