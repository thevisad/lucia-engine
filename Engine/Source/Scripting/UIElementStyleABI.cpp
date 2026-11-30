// UIElementStyleABI.cpp — the STYLE exports of the element ABI: display, background (image,
// colour, size, position), opacity, the box lengths, and the enabled state. Split from
// UIElementABI.cpp, which owns identity, liveness, classes and subscription.
//
// Every setter writes the element's code style, Style(): a value a script sets wins over every
// stylesheet rule and over the element's own `style` attribute, survives a .uxml reconcile, and
// stays until the script sets it again. Each has a reset, which removes the script's value so the
// stylesheet (and the style attribute) decide again. They exist for state that is per element and
// known only at run time: which card art, which highlight colour, where a dragged card is. State a
// stylesheet can express belongs in a class (GE_UIElement_SetClass), where artists own its look.
//
// Safety contract, threading, and why every call re-resolves by instance id: see
// UIElementABI.cpp, identical here.

#include "Scripting/ScriptingABI.h" // GE_API, GE_CDECL, GE_Result

#include "Engine/GameUI/GameplayUI.h"

#include "UI/StyleDeclaration.h"
#include "UI/StyleProperties.h"
#include "UI/UIElement.h"
#include "UI/UIManager.h"
#include "UI/UIStyle.h"

#include <cmath>
#include <string>

namespace
{

// Same resolution as UIElementABI.cpp: null when there is no published gameplay host, when the
// element was destroyed, or when it is no longer reachable from the host's root.
GameEngine::UIElement* ResolveElement(uint64_t instanceId)
{
    GameEngine::UIManager* ui = GameEngine::GameUI::GetUIManager();
    return ui ? ui->FindElementByInstanceId(instanceId) : nullptr;
}

// A length a script may set: finite, and for a size not negative (CSS rejects a negative width).
bool IsLength(float value)
{
    return std::isfinite(value);
}

} // namespace

extern "C"
{

GE_API GE_Result GE_CDECL GE_UIElement_SetDisplay(uint64_t instanceId, int32_t mode)
{
    try
    {
        if (mode < -1 || mode > static_cast<int32_t>(GameEngine::DisplayMode::Flex))
            return GE_Result_InvalidArg;
        GameEngine::UIElement* el = ResolveElement(instanceId);
        if (!el)
            return GE_Result_NotFound;
        if (mode < 0)
            el->Style().Reset(GameEngine::Style::Display);
        else
            el->Style().Set(GameEngine::Style::Display, static_cast<GameEngine::DisplayMode>(mode));
        return GE_Result_Ok;
    }
    catch (...)
    {
        return GE_Result_Fail;
    }
}

GE_API GE_Result GE_CDECL GE_UIElement_SetBackgroundImage(uint64_t instanceId, const char* assetPath)
{
    try
    {
        GameEngine::UIElement* el = ResolveElement(instanceId);
        if (!el)
            return GE_Result_NotFound;
        if (!assetPath || *assetPath == '\0')
        {
            el->Style().Reset(GameEngine::Style::BackgroundImage);
            return GE_Result_Ok;
        }
        GameEngine::BackgroundImageSource source;
        source.Kind = GameEngine::BackgroundImageSource::SourceKind::Path;
        source.Value = assetPath;
        el->Style().Set(GameEngine::Style::BackgroundImage, source);
        return GE_Result_Ok;
    }
    catch (...)
    {
        return GE_Result_Fail;
    }
}

GE_API GE_Result GE_CDECL GE_UIElement_SetBackgroundColor(uint64_t instanceId, uint32_t argb, int32_t reset)
{
    try
    {
        GameEngine::UIElement* el = ResolveElement(instanceId);
        if (!el)
            return GE_Result_NotFound;
        if (reset != 0)
            el->Style().Reset(GameEngine::Style::BackgroundColor);
        else
            el->Style().Set(GameEngine::Style::BackgroundColor, argb);
        return GE_Result_Ok;
    }
    catch (...)
    {
        return GE_Result_Fail;
    }
}

GE_API GE_Result GE_CDECL GE_UIElement_SetBackgroundSize(uint64_t instanceId, int32_t mode, float width,
                                                         int32_t widthIsPercent, float height,
                                                         int32_t heightIsPercent)
{
    try
    {
        if (mode < -1 || mode > static_cast<int32_t>(GameEngine::BackgroundSizeMode::Explicit))
            return GE_Result_InvalidArg;
        const auto sizeMode = static_cast<GameEngine::BackgroundSizeMode>(mode);
        if (mode >= 0 && sizeMode == GameEngine::BackgroundSizeMode::Explicit && (!IsLength(width) || !IsLength(height)))
            return GE_Result_InvalidArg;
        GameEngine::UIElement* el = ResolveElement(instanceId);
        if (!el)
            return GE_Result_NotFound;
        if (mode < 0)
        {
            el->Style().Reset(GameEngine::Style::BackgroundSize);
            return GE_Result_Ok;
        }
        GameEngine::BackgroundSizeValue size;
        size.Mode = sizeMode;
        if (sizeMode == GameEngine::BackgroundSizeMode::Explicit)
        {
            // A negative axis is `auto`: that axis follows the image's aspect ratio.
            size.SizeX = width < 0.0f ? -1.0f : width;
            size.SizeXIsPercent = width >= 0.0f && widthIsPercent != 0;
            size.SizeY = height < 0.0f ? -1.0f : height;
            size.SizeYIsPercent = height >= 0.0f && heightIsPercent != 0;
        }
        el->Style().Set(GameEngine::Style::BackgroundSize, size);
        return GE_Result_Ok;
    }
    catch (...)
    {
        return GE_Result_Fail;
    }
}

GE_API GE_Result GE_CDECL GE_UIElement_SetBackgroundPosition(uint64_t instanceId, float x, int32_t xIsPercent, float y,
                                                             int32_t yIsPercent, int32_t reset)
{
    try
    {
        if (reset == 0 && (!IsLength(x) || !IsLength(y)))
            return GE_Result_InvalidArg;
        GameEngine::UIElement* el = ResolveElement(instanceId);
        if (!el)
            return GE_Result_NotFound;
        if (reset != 0)
        {
            el->Style().Reset(GameEngine::Style::BackgroundPosition);
            return GE_Result_Ok;
        }
        el->Style().Set(GameEngine::Style::BackgroundPosition,
                        GameEngine::BackgroundPositionValue{x, xIsPercent != 0, y, yIsPercent != 0});
        return GE_Result_Ok;
    }
    catch (...)
    {
        return GE_Result_Fail;
    }
}

GE_API GE_Result GE_CDECL GE_UIElement_SetLength(uint64_t instanceId, int32_t which, float value, int32_t isPercent,
                                                 int32_t reset)
{
    try
    {
        GameEngine::StyleProp<GameEngine::StyleLength> prop{};
        switch (which)
        {
        case GE_UILength_Left: prop = GameEngine::Style::PositionLeft; break;
        case GE_UILength_Top: prop = GameEngine::Style::PositionTop; break;
        case GE_UILength_Width: prop = GameEngine::Style::Width; break;
        case GE_UILength_Height: prop = GameEngine::Style::Height; break;
        default: return GE_Result_InvalidArg;
        }
        const bool isSize = which == GE_UILength_Width || which == GE_UILength_Height;
        if (reset == 0 && (!IsLength(value) || (isSize && value < 0.0f)))
            return GE_Result_InvalidArg;
        GameEngine::UIElement* el = ResolveElement(instanceId);
        if (!el)
            return GE_Result_NotFound;
        if (reset != 0)
            el->Style().Reset(prop);
        else
            el->Style().Set(prop, isPercent != 0 ? GameEngine::StyleLength::Percent(value)
                                                 : GameEngine::StyleLength::Px(value));
        return GE_Result_Ok;
    }
    catch (...)
    {
        return GE_Result_Fail;
    }
}

GE_API GE_Result GE_CDECL GE_UIElement_SetOpacity(uint64_t instanceId, float opacity, int32_t reset)
{
    try
    {
        if (reset == 0 && !std::isfinite(opacity))
            return GE_Result_InvalidArg;
        GameEngine::UIElement* el = ResolveElement(instanceId);
        if (!el)
            return GE_Result_NotFound;
        if (reset != 0)
            el->Style().Reset(GameEngine::Style::Opacity);
        else
            el->Style().Set(GameEngine::Style::Opacity, opacity < 0.0f ? 0.0f : (opacity > 1.0f ? 1.0f : opacity));
        return GE_Result_Ok;
    }
    catch (...)
    {
        return GE_Result_Fail;
    }
}

GE_API GE_Result GE_CDECL GE_UIElement_SetEnabled(uint64_t instanceId, int32_t enabled)
{
    try
    {
        GameEngine::UIElement* el = ResolveElement(instanceId);
        if (!el)
            return GE_Result_NotFound;
        el->SetEnabled(enabled != 0);
        return GE_Result_Ok;
    }
    catch (...)
    {
        return GE_Result_Fail;
    }
}

} // extern "C"
