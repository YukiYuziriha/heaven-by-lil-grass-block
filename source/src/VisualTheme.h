#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include <BinaryData.h>
#include <array>
#include <cmath>
#include <optional>
#include <utility>
#include "FluidBackground.h"

namespace vocalstack {

// Embedded, unmodified Pixelify Sans (default weight Regular 400); SIL OFL 1.1 in ThirdParty.
inline juce::Typeface::Ptr pixelTypeface() {
    static const auto face = juce::Typeface::createSystemTypefaceFor(
        BinaryData::PixelifySans_ttf, BinaryData::PixelifySans_ttfSize);
    return face;
}
namespace typography {
// Callers supply the original design height, never an already-enlarged font.
// Add to every size (including 12/12.5 labels), rather than clamping a minimum.
constexpr float heightIncrease = 2.f;
constexpr float readableHeight(float baseline) noexcept { return baseline + heightIncrease; }
}
template <typename... Args> inline juce::FontOptions readableFontOptions(Args&&... args) {
    const juce::FontOptions options{std::forward<Args>(args)...};
    return options.getHeight() > 0
        ? options.withHeight(typography::readableHeight(options.getHeight()))
        : options.withPointHeight(typography::readableHeight(options.getPointHeight()));
}
template <typename... Args> inline juce::FontOptions pixelFontOptions(Args&&... args) {
    // A direct face already overrides lookup name/style. JUCE requires those
    // fields empty before assignment; retain the existing face styling and all
    // other options (including underline), rather than changing font selection.
    return readableFontOptions(std::forward<Args>(args)...).withTypeface(nullptr)
        .withName({}).withStyle({}).withTypeface(pixelTypeface());
}

enum class Theme { device = 0, neon = 1, spectral = 2, grass = 3, meadow = 4 };
enum class CanvasMaterial { fluid, pixelDirt };
enum class RoutingLayoutStyle { classic, relay };

struct ThemeDescriptor {
    Theme id;
    const char* name;
    Theme typeface;
    CanvasMaterial material;
    struct Colours {
        juce::uint32 background, panel, inset, border, text, muted, accent, secondary;
    } colours;
    RoutingLayoutStyle routingLayout = RoutingLayoutStyle::classic;
};

inline constexpr std::array themeDescriptors{
    ThemeDescriptor{Theme::device, "Device", Theme::device, CanvasMaterial::fluid,
        {0xff292b2a, 0xff252826, 0xff171b18, 0xff50564f, 0xffe4e4df, 0xffaeb1a9, 0xfff5a24b, 0xff9ac37d}},
    ThemeDescriptor{Theme::neon, "Neon", Theme::neon, CanvasMaterial::fluid,
        {0xff090d17, 0xff111827, 0xff0c1220, 0xff2b3a53, 0xfff1f5ff, 0xff9eafc8, 0xffff4ca0, 0xff64f5e3}},
    ThemeDescriptor{Theme::spectral, "Spectral", Theme::spectral, CanvasMaterial::fluid,
        {0xff191a1e, 0xff24252b, 0xff1e1f24, 0xff383a43, 0xffe3e4ec, 0xff9b9daa, 0xffa390ed, 0xff63caba}},
    ThemeDescriptor{Theme::grass, "Grass Block", Theme::grass, CanvasMaterial::fluid,
        {0xff3f2c20, 0xff26351f, 0xff1a2416, 0xff597447, 0xfff0efdf, 0xffb9c4a5, 0xff7ebe54, 0xffb9855c}},
    ThemeDescriptor{Theme::meadow, "Meadow", Theme::meadow, CanvasMaterial::pixelDirt,
        {0xff222920, 0xff2b3428, 0xff181f17, 0xff50604a, 0xfff4f4e9, 0xffbcc7b5, 0xffa9c27d, 0xffd5aa86},
        RoutingLayoutStyle::relay}
};

inline const juce::Identifier vocalstackThemeProperty{"vocalstackTheme"};

inline constexpr const ThemeDescriptor& themeDescriptor(int value) noexcept {
    for (const auto& descriptor : themeDescriptors)
        if (int(descriptor.id) == value) return descriptor;
    return themeDescriptors.front();
}
inline constexpr const ThemeDescriptor& themeDescriptor(Theme theme) noexcept { return themeDescriptor(int(theme)); }
inline constexpr Theme themeFromInt(int value) noexcept { return themeDescriptor(value).id; }

inline bool usesRelayChrome(Theme theme) noexcept {
    return themeDescriptor(theme).routingLayout == RoutingLayoutStyle::relay;
}

inline void paintRelaySurface(juce::Graphics& g, juce::Rectangle<float> area, juce::Colour fill,
                              juce::Colour border, float radius = 7.f, float stroke = 1.f) {
    if (area.isEmpty()) return;
    g.setColour(fill);
    g.fillRoundedRectangle(area, radius);
    g.setColour(border);
    g.drawRoundedRectangle(area.reduced(stroke * .5f), radius, stroke);
}

// The editor publishes before calling legacy setNeon/setFlash setters. Descendants
// (including controls with a private LookAndFeel) inherit without copying state.
inline Theme componentTheme(const juce::Component& component, bool legacyNeon = false) {
    for (auto* current = &component; current != nullptr; current = current->getParentComponent())
        if (current->getProperties().contains(vocalstackThemeProperty))
            return themeFromInt(int(current->getProperties()[vocalstackThemeProperty]));
    return legacyNeon ? Theme::neon : Theme::device;
}

namespace typography {
constexpr float grassGlyphScale = 0.95f;

inline juce::Typeface::Ptr oxaniumTypeface(bool semibold) {
    static const auto medium = juce::Typeface::createSystemTypefaceFor(
        BinaryData::OxaniumMedium_ttf, BinaryData::OxaniumMedium_ttfSize);
    static const auto heading = juce::Typeface::createSystemTypefaceFor(
        BinaryData::OxaniumSemiBold_ttf, BinaryData::OxaniumSemiBold_ttfSize);
    return semibold ? heading : medium;
}

inline juce::FontOptions unscaledOptions(Theme theme, float height, int flags) {
    theme = themeDescriptor(theme).typeface;
    juce::Typeface::Ptr face;
    if (theme == Theme::grass)
        face = pixelTypeface();
    else if (theme == Theme::neon)
        face = oxaniumTypeface((flags & juce::Font::bold) != 0);
    if (face != nullptr)
        return juce::FontOptions(face).withHeight(height)
            .withHorizontalScale(theme == Theme::grass ? grassGlyphScale : 1.f)
            .withUnderline((flags & juce::Font::underlined) != 0);

    if (theme == Theme::spectral) {
        // DirectWrite may expose Light as a style of Segoe UI, rather than a separate family.
        static const bool hasGroupedLight = juce::Font::findAllTypefaceStyles("Segoe UI").contains("Light", true);
        static const bool hasSeparateLight = !juce::Font::findAllTypefaceStyles("Segoe UI Light").isEmpty();
        if (hasGroupedLight || hasSeparateLight)
            return (hasGroupedLight ? juce::FontOptions("Segoe UI", "Light", height)
                                    : juce::FontOptions("Segoe UI Light", height, juce::Font::plain))
                .withUnderline((flags & juce::Font::underlined) != 0);
    }
    if (theme == Theme::device) {
        static const bool hasBahnschrift = !juce::Font::findAllTypefaceStyles("Bahnschrift").isEmpty();
        if (hasBahnschrift) return juce::FontOptions("Bahnschrift", height, flags);
    }
    return juce::FontOptions(juce::Font::getSystemUIFontName(), height, flags);
}

inline float glyphInkHeight(const juce::Font& font, const char* sample) {
    juce::GlyphArrangement glyphs;
    glyphs.addLineOfText(font, sample, 0.f, 0.f);
    juce::Path outline;
    glyphs.createPath(outline);
    return outline.getBounds().getHeight();
}

inline float opticalScale(Theme theme, int flags) {
    // Match visible cap/numeral and lowercase heights, not just line boxes.
    // Measure the actual resolved faces, including system-font fallbacks.
    static const auto scales = [] {
        std::array<std::array<float, themeDescriptors.size()>, 2> result{};
        for (size_t weight = 0; weight < result.size(); ++weight) {
            const auto style = weight ? juce::Font::bold : juce::Font::plain;
            const juce::Font reference(unscaledOptions(Theme::neon, 100.f, style));
            const auto opticalHeight = [](const juce::Font& font) {
                return std::sqrt(glyphInkHeight(font, "H0") * glyphInkHeight(font, "x"));
            };
            const float target = opticalHeight(reference);
            for (size_t i = 0; i < result[weight].size(); ++i) {
                const juce::Font face(unscaledOptions(themeDescriptors[i].id, 100.f, style));
                const float actual = opticalHeight(face);
                result[weight][i] = actual > 0.f && target > 0.f ? target / actual : 1.f;
            }
            result[weight][size_t(&themeDescriptor(Theme::neon) - themeDescriptors.data())] = 1.f;
        }
        return result;
    }();
    return scales[(flags & juce::Font::bold) != 0][size_t(&themeDescriptor(theme) - themeDescriptors.data())];
}

inline juce::FontOptions optionsAtHeight(Theme theme, float height, int flags) {
    return unscaledOptions(theme, height * opticalScale(theme, flags), flags);
}

inline std::optional<Theme> fontTheme(const juce::Font& font) {
    const auto& family = font.getTypefaceName();
    if (family == "Pixelify Sans") return Theme::grass;
    if (family == "Oxanium" || family.startsWith("Oxanium ")) return Theme::neon;
    if (family == "Bahnschrift") return Theme::device;
    if (family == "Segoe UI Light" || (family == "Segoe UI" && font.getTypefaceStyle() == "Light"))
        return Theme::spectral;
    return std::nullopt;
}
}

inline juce::FontOptions themeFontOptions(Theme theme, float height, int flags = juce::Font::plain) {
    return typography::optionsAtHeight(theme, typography::readableHeight(height), flags);
}

inline juce::FontOptions themeFontOptions(const juce::Component& component, float height, int flags = juce::Font::plain) {
    return themeFontOptions(componentTheme(component), height, flags);
}

inline juce::Font themeFont(Theme theme, float height, int flags = juce::Font::plain) {
    return juce::Font(themeFontOptions(theme, height, flags));
}

inline juce::Font themeFont(const juce::Component& component, float height, int flags = juce::Font::plain) {
    return themeFont(componentTheme(component), height, flags);
}

// Stable logical-pixel metrics, rounded once from the pre-preview baselines.
// Never scale the current viewport width during layout or theme changes.
namespace scrollbarMetrics {
constexpr int scaled(int baseline) noexcept { return (baseline * 18 + 5) / 10; }
constexpr int standard = scaled(8), voiceStrip = scaled(12);
}
namespace typography {
constexpr float caption = 11.5f, control = 12.5f, value = 14.f;

inline juce::Font fit(juce::Font font, const juce::String& text, juce::Rectangle<int> bounds) {
    const auto width = juce::GlyphArrangement::getStringWidth(font, text);
    const auto scale = juce::jmin(1.f, float(juce::jmax(1, bounds.getHeight())) / font.getHeight(),
        float(juce::jmax(1, bounds.getWidth())) / juce::jmax(1.f, width));
    return font.withHeight(font.getHeight() * scale);
}
}

// Match the editor's action labels, but measure the font before fitting to bounds.
class ActionTextButton : public juce::TextButton {
public:
    using juce::TextButton::TextButton;
    static constexpr int rowHeight = 30;

    juce::Font actionFont() const { return themeFont(*this, typography::control, juce::Font::bold); }
    int widthToFit() const { return widthToFit(getButtonText()); }
    int widthToFit(const juce::String& text) const {
        return int(std::ceil(juce::GlyphArrangement::getStringWidth(actionFont(), text))) + 16;
    }
};

namespace actionButtonStyle {
constexpr int gap = 4;
constexpr int textInset = 4;

inline void drawText(juce::Graphics& g, const juce::TextButton& button,
                     const juce::Font& font, juce::Colour colour) {
    g.setFont(font);
    g.setColour(colour.withMultipliedAlpha(button.isEnabled() ? 1.f : .5f));
    g.drawText(button.getButtonText(), button.getLocalBounds().reduced(textInset, 0),
               juce::Justification::centred, true);
}
}

class PixelLookAndFeel : public juce::LookAndFeel_V4 {
public:
    int getDefaultScrollbarWidth() override { return scrollbarMetrics::standard; }
    void setDecorativePhase(double seconds) noexcept { decorativePhase = seconds; }
    // Tooltip callbacks have no target component; bind the window that owns the tooltip.
    void setTooltipThemeSource(juce::Component& owner) { tooltipThemeSource = &owner; }
    juce::Font getTextButtonFont(juce::TextButton& button, int height) override {
        if (const auto* action = dynamic_cast<const ActionTextButton*>(&button)) return action->actionFont();
        return themeFont(button, juce::jmin(16.f, float(height) * .6f));
    }
    juce::Font getComboBoxFont(juce::ComboBox& box) override {
        const auto baseline = float(box.getProperties().getWithDefault("vocalstackControlFontSize", typography::control));
        return themeFont(box, juce::jmin(baseline, float(box.getHeight()) * .85f));
    }
    juce::Font getLabelFont(juce::Label& label) override {
        const auto font = label.getFont();
        const auto theme = themeDescriptor(componentTheme(label)).typeface;
        const auto storedTheme = typography::fontTheme(font);
        if (storedTheme == theme) {
            // Legacy Pixelify labels have not yet been optically normalized.
            if (theme == Theme::grass && font.getHorizontalScale() != typography::grassGlyphScale)
                return juce::Font(typography::optionsAtHeight(theme, font.getHeight(), font.getStyleFlags()));
            return font;
        }

        // Explicit theme/legacy pixel fonts already include the readability increase.
        const bool alreadyScaled = storedTheme.has_value() || font.getTypefaceName() == juce::Font::getSystemUIFontName();
        float height = alreadyScaled ? font.getHeight() : typography::readableHeight(font.getHeight());
        if (storedTheme && (*storedTheme != Theme::grass || font.getHorizontalScale() == typography::grassGlyphScale))
            height /= typography::opticalScale(*storedTheme, font.getStyleFlags());
        return juce::Font(typography::optionsAtHeight(theme, height, font.getStyleFlags()));
    }
    juce::Font getSliderPopupFont(juce::Slider& slider) override {
        return themeFont(slider, 15.f, juce::Font::bold);
    }
    void positionComboBoxText(juce::ComboBox& box, juce::Label& label) override {
        juce::LookAndFeel_V4::positionComboBoxText(box, label);
        label.setMinimumHorizontalScale(1.f);
    }
    void drawLabel(juce::Graphics& g, juce::Label& label) override {
        g.fillAll(label.findColour(juce::Label::backgroundColourId));
        const float alpha = label.isEnabled() ? 1.f : .5f;
        if (!label.isBeingEdited()) {
            const auto area = getLabelBorderSize(label).subtractedFrom(label.getLocalBounds());
            const auto font = dynamic_cast<juce::ComboBox*>(label.getParentComponent()) != nullptr
                ? typography::fit(getLabelFont(label), label.getText(), area) : getLabelFont(label);
            g.setFont(font);
            g.setColour(label.findColour(juce::Label::textColourId).withMultipliedAlpha(alpha));
            g.drawFittedText(label.getText(), area, label.getJustificationType(),
                juce::jmax(1, int(float(area.getHeight()) / font.getHeight())), 1.f);
        }
        g.setColour(label.findColour(juce::Label::outlineColourId).withMultipliedAlpha(alpha));
        g.drawRect(label.getLocalBounds());
    }
    void drawButtonText(juce::Graphics& g, juce::TextButton& button, bool, bool) override {
        actionButtonStyle::drawText(g, button, getTextButtonFont(button, button.getHeight()),
            button.findColour(button.getToggleState() ? juce::TextButton::textColourOnId
                                                     : juce::TextButton::textColourOffId));
    }
    void drawButtonBackground(juce::Graphics& g, juce::Button& button, const juce::Colour& background,
                              bool hover, bool down) override {
        auto colour = background.withMultipliedSaturation(button.hasKeyboardFocus(true) ? 1.3f : 0.9f)
                                .withMultipliedAlpha(button.isEnabled() ? 1.f : 0.5f);
        if (hover || down) colour = colour.contrasting(down ? 0.2f : 0.05f);
        const auto bounds = button.getLocalBounds().toFloat().reduced(0.5f);
        if (usesRelayChrome(componentTheme(button))) {
            paintRelaySurface(g, bounds, colour, button.findColour(juce::ComboBox::outlineColourId), 5.f);
            return;
        }
        { juce::Graphics::ScopedSaveState state(g);
                  g.setOpacity(colour.getFloatAlpha());
                  controlMaterials.paint(g, button, bounds.toNearestInt(), colour.withAlpha(1.f),
                                         button.findColour(juce::TextButton::buttonOnColourId)); }
        g.setColour(button.findColour(juce::ComboBox::outlineColourId)); g.drawRect(bounds, 1.f);
    }
    void drawPopupMenuBackgroundWithOptions(juce::Graphics&, int, int, const juce::PopupMenu::Options&) override;
    void drawPopupMenuItemWithOptions(juce::Graphics&, const juce::Rectangle<int>&, bool,
                                      const juce::PopupMenu::Item&, const juce::PopupMenu::Options&) override;
    void drawPopupMenuSectionHeaderWithOptions(juce::Graphics&, const juce::Rectangle<int>&,
                                               const juce::String&, const juce::PopupMenu::Options&) override;
    juce::Font getPopupMenuFont() override { return themeFont(Theme::device, 14.f); }
    void getIdealPopupMenuItemSizeWithOptions(const juce::String&, bool, int, int&, int&,
                                              const juce::PopupMenu::Options&) override;
    void getIdealPopupMenuSectionHeaderSizeWithOptions(const juce::String&, int, int&, int&,
                                                       const juce::PopupMenu::Options&) override;
    void drawPresetSelector(juce::Graphics&, juce::Rectangle<int>, juce::ComboBox&);
    void drawComboBoxTextWhenNothingSelected(juce::Graphics& g, juce::ComboBox& box, juce::Label& label) override {

        g.setColour(box.findColour(juce::ComboBox::textColourId).withAlpha(.75f));
        g.setFont(getLabelFont(label));
        g.drawFittedText(box.getTextWhenNothingSelected(), label.getBounds().reduced(2, 0),
                         label.getJustificationType(), 1, 1.f);
    }
    void drawComboBox(juce::Graphics& g, int width, int height, bool,
                      int, int, int, int, juce::ComboBox& box) override {
        const juce::Rectangle<float> bounds(0.f, 0.f, float(width), float(height));
        if (usesRelayChrome(componentTheme(box))) {
            paintRelaySurface(g, bounds, box.findColour(juce::ComboBox::backgroundColourId),
                              box.findColour(juce::ComboBox::outlineColourId), 5.f);
        } else {
            if (bool(box.getProperties()["vocalstackPresetSelector"])) drawPresetSelector(g, bounds.toNearestInt(), box);
            else controlMaterials.paint(g, box, bounds.toNearestInt(),
                    box.findColour(juce::ComboBox::backgroundColourId), box.findColour(juce::ComboBox::arrowColourId));
            g.setColour(box.findColour(juce::ComboBox::outlineColourId)); g.drawRect(bounds.reduced(0.5f), 1.f);
        }
        juce::Path arrow;
        arrow.startNewSubPath(float(width - 27), float(height) * 0.5f - 2.f);
        arrow.lineTo(float(width - 20), float(height) * 0.5f + 3.f);
        arrow.lineTo(float(width - 13), float(height) * 0.5f - 2.f);
        g.setColour(box.findColour(juce::ComboBox::arrowColourId).withAlpha(box.isEnabled() ? 0.9f : 0.2f));
        g.strokePath(arrow, juce::PathStrokeType(2.f));
    }
    void drawTextEditorOutline(juce::Graphics& g, int width, int height, juce::TextEditor& editor) override {
        if (!usesRelayChrome(componentTheme(editor))) {
            juce::LookAndFeel_V4::drawTextEditorOutline(g, width, height, editor);
            return;
        }
        g.setColour(editor.findColour(editor.hasKeyboardFocus(true) ? juce::TextEditor::focusedOutlineColourId
                                                                    : juce::TextEditor::outlineColourId));
        g.drawRoundedRectangle(juce::Rectangle<float>(0.f, 0.f, float(width), float(height)).reduced(.5f), 5.f, 1.f);
    }
    void drawScrollbar(juce::Graphics& g, juce::ScrollBar& bar, int x, int y, int width, int height,
                       bool vertical, int start, int size, bool hover, bool) override {
        const juce::Rectangle<int> thumb = vertical ? juce::Rectangle<int>(x, start, width, size)
                                                   : juce::Rectangle<int>(start, y, size, height);
        if (usesRelayChrome(componentTheme(bar))) {
            g.setColour(juce::Colour(0xff181f17));
            g.fillRoundedRectangle(float(x), float(y), float(width), float(height), 4.f);
            g.setColour(juce::Colour(hover ? 0xff92a684 : 0xff64765c));
            g.fillRoundedRectangle(thumb.toFloat().reduced(2.f), 4.f);
            return;
        }
        auto colour = bar.findColour(juce::ScrollBar::thumbColourId);
        const auto trough = bar.findColour(juce::ScrollBar::backgroundColourId);
        if (!trough.isTransparent()) {
            juce::Graphics::ScopedSaveState state(g); g.setOpacity(trough.getFloatAlpha());
            scrollTracks.paint(g, bar, {x, y, width, height}, trough.withAlpha(1.f), colour);
        }
        juce::Graphics::ScopedSaveState state(g); g.setOpacity(colour.getFloatAlpha());
        colour = colour.withAlpha(1.f);
        controlMaterials.paint(g, bar, thumb.reduced(1),
                    hover ? colour.brighter(0.25f) : colour, colour);
    }
    juce::Rectangle<int> getTooltipBounds(const juce::String& text, juce::Point<int> position,
                                         juce::Rectangle<int> parentArea) override {
        const auto layout = tooltipLayout(text, float(juce::jmax(1, juce::jmin(400, parentArea.getWidth() - 14))));
        const int width = int(std::ceil(layout.getWidth())) + 14;
        const int height = int(std::ceil(layout.getHeight())) + 8;
        return juce::Rectangle<int>(position.x > parentArea.getCentreX() ? position.x - width - 12 : position.x + 24,
            position.y > parentArea.getCentreY() ? position.y - height - 6 : position.y + 6, width, height)
            .constrainedWithin(parentArea);
    }
    void drawTooltip(juce::Graphics& g, const juce::String& text, int width, int height) override {
        tooltipMaterial.paint(g, {0, 0, width, height}, findColour(juce::TooltipWindow::backgroundColourId),
                                      findColour(juce::TooltipWindow::textColourId), decorativePhase, .35f);
                g.setColour(findColour(juce::TooltipWindow::outlineColourId)); g.drawRect(0, 0, width, height);
                g.setColour(findColour(juce::TooltipWindow::textColourId));
                auto layout = tooltipLayout(text, float(juce::jmax(1, width - 14)));
                layout.draw(g, juce::Rectangle<float>(7, 4, float(width - 14), float(height - 8)));
    }
    void drawBubble(juce::Graphics& g, juce::BubbleComponent& component,
                    const juce::Point<float>& tip, const juce::Rectangle<float>& body) override {
        juce::Path path;
        path.addBubble(body.reduced(0.5f), body.getUnion({tip.x, tip.y, 1.f, 1.f}), tip, 0.f,
                       juce::jmin(15.f, body.getWidth() * 0.2f, body.getHeight() * 0.2f));
        g.setColour(component.findColour(juce::BubbleComponent::backgroundColourId)); g.fillPath(path);
        { juce::Graphics::ScopedSaveState state(g); g.reduceClipRegion(path);
                  controlMaterials.paint(g, component, body.toNearestInt(),
                      component.findColour(juce::BubbleComponent::backgroundColourId),
                      component.findColour(juce::BubbleComponent::outlineColourId)); }
        g.setColour(component.findColour(juce::BubbleComponent::outlineColourId));
        g.strokePath(path, juce::PathStrokeType(1.f));
    }
    void fillTextEditorBackground(juce::Graphics& g, int width, int height, juce::TextEditor& editor) override {
        if (editor.findColour(juce::TextEditor::backgroundColourId).isTransparent()) return;
        if (usesRelayChrome(componentTheme(editor))) {
            g.setColour(editor.findColour(juce::TextEditor::backgroundColourId));
            g.fillRoundedRectangle(0.f, 0.f, float(width), float(height), 5.f);
            return;
        }
                juce::Graphics::ScopedSaveState state(g);
                g.setOpacity(editor.findColour(juce::TextEditor::backgroundColourId).getFloatAlpha());
                controlMaterials.paint(g, editor, {0, 0, width, height},
            editor.findColour(juce::TextEditor::backgroundColourId), editor.findColour(juce::TextEditor::highlightColourId));
    }
    void drawToggleButton(juce::Graphics&, juce::ToggleButton&, bool, bool) override;
private:
    juce::TextLayout tooltipLayout(const juce::String& text, float width) {
        juce::AttributedString attributed;
        const auto* source = tooltipThemeSource.getComponent();
        const auto theme = source != nullptr ? componentTheme(*source) : Theme::device;
        attributed.append(text, themeFont(theme, 13.f), findColour(juce::TooltipWindow::textColourId));
        juce::TextLayout layout;
        layout.createLayout(attributed, width);
        return layout;
    }
    juce::Component::SafePointer<juce::Component> tooltipThemeSource;
    double decorativePhase = 0;
    ButtonFluidBackground controlMaterials, scrollTracks;
    FluidBackground selectorMaterial, menuMaterial;
    FluidBackground tooltipMaterial{FluidBackground::Material::control};
};

struct ThemePalette {
    juce::Colour background, panel, inset, border, text, muted, accent, secondary;
};

inline ThemePalette themePalette(Theme theme) {
    const auto& c = themeDescriptor(theme).colours;
    return {juce::Colour(c.background), juce::Colour(c.panel), juce::Colour(c.inset),
            juce::Colour(c.border), juce::Colour(c.text), juce::Colour(c.muted),
            juce::Colour(c.accent), juce::Colour(c.secondary)};
}

inline ThemePalette themePalette(const juce::Component& component, bool legacyNeon = false) {
    return themePalette(componentTheme(component, legacyNeon));
}

inline void paintPixelDirt(juce::Graphics& g, juce::Rectangle<int> bounds) {
    // The muted soil tile is confined to the graph underneath the patch cables.
    constexpr int cell = 3;
    constexpr int size = 36;
    static const auto tile = [] {
        juce::Image result(juce::Image::RGB, size * cell, size * cell, false);
        juce::Graphics dirt(result);
        constexpr std::array<juce::uint32, 6> soil{0xff23241d, 0xff24251e, 0xff25261e,
                                                  0xff27271f, 0xff29281f, 0xff26251e};
        const auto sample = [](int x, int y, juce::uint32 seed) {
            auto value = juce::uint32(x + 41) * 374761393u ^ juce::uint32(y + 71) * 668265263u ^ seed;
            value = (value ^ (value >> 13)) * 1274126177u;
            return value ^ (value >> 16);
        };
        for (int y = 0; y < size; ++y) {
            for (int x = 0; x < size; ++x) {
                const auto detail = sample(x, y, 67);
                const auto colour = (detail % 5 == 0 ? detail : sample(x / 3, y / 3, 31)) % soil.size();
                dirt.setColour(juce::Colour(soil[colour]));
                dirt.fillRect(x * cell, y * cell, cell, cell);
            }
        }
        return result;
    }();
    const juce::Graphics::ScopedSaveState save(g);
    g.setImageResamplingQuality(juce::Graphics::lowResamplingQuality);
    g.setTiledImageFill(tile, bounds.getX(), bounds.getY(), 1.f);
    g.fillRect(bounds);
}

// Preset footer actions use the editor's inset, clipped button face rather
// than the generic PixelLookAndFeel face. Keep that paint path with the control
// so Routing can use it even with its own LookAndFeel.
class FooterActionButton final : public ActionTextButton {
public:
    using ActionTextButton::ActionTextButton;

private:
    void paintButton(juce::Graphics& g, bool hover, bool down) override {
        const auto bounds = getLocalBounds();
        const auto area = bounds.toFloat().reduced(0.7f);
        const auto theme = componentTheme(*this);
        const auto palette = themePalette(theme);
        const bool device = theme == Theme::device;
        const bool focused = hasKeyboardFocus(false);
        const bool lit = getToggleState();
        const auto accent = device ? juce::Colour(0xffe3a15e) : palette.accent;
        auto fill = lit ? accent : device ? juce::Colour(0xff333733) : palette.panel;
        if (hover) fill = fill.brighter(0.12f);
        if (down) fill = fill.darker(0.12f);
        if (usesRelayChrome(theme)) {
            paintRelaySurface(g, area, fill, lit || focused || hover ? accent : palette.border, 5.f);
            const auto font = typography::fit(actionFont(), getButtonText(), bounds.reduced(actionButtonStyle::textInset, 0));
            actionButtonStyle::drawText(g, *this, font, lit ? palette.inset : palette.text);
            return;
        }
        {
            juce::Graphics::ScopedSaveState state(g);
            juce::Path clip;
            clip.addRectangle(area);
            g.reduceClipRegion(clip);
            material.paint(g, *this, bounds, fill, palette.accent);
        }
        g.setColour(device ? (lit ? accent.brighter(0.13f) : juce::Colour(0xff515850))
                           : (lit || focused ? accent : palette.border));
        g.drawRect(area, focused ? 2.0f : 1.0f);

        const auto font = typography::fit(actionFont(), getButtonText(), bounds.reduced(actionButtonStyle::textInset, 0));
        actionButtonStyle::drawText(g, *this, font, lit ? findColour(juce::TextButton::textColourOnId) : palette.text);
    }

    ButtonFluidBackground material;
};

inline const juce::Component* popupThemeSource(const juce::PopupMenu::Options& options) {
    if (auto* target = options.getTargetComponent()) return target;
    if (auto* target = options.getTopLevelTargetComponent()) return target;
    return options.getParentComponent();
}

inline Theme popupTheme(const juce::PopupMenu::Options& options) {
    if (const auto* source = popupThemeSource(options)) return componentTheme(*source);
    return Theme::device;
}

inline ThemePalette popupPalette(const juce::PopupMenu::Options& options) {
    return themePalette(popupTheme(options));
}

inline void PixelLookAndFeel::getIdealPopupMenuItemSizeWithOptions(const juce::String& text, bool separator,
    int standardHeight, int& width, int& height, const juce::PopupMenu::Options& options) {
    if (separator) {
        juce::LookAndFeel_V4::getIdealPopupMenuItemSize(text, true, standardHeight, width, height);
        return;
    }
    const auto font = themeFont(popupTheme(options), 14.f);
    height = standardHeight > 0 ? standardHeight : juce::roundToInt(font.getHeight() * 1.3f);
    width = juce::GlyphArrangement::getStringWidthInt(font, text) + height * 2;
}

inline void PixelLookAndFeel::getIdealPopupMenuSectionHeaderSizeWithOptions(const juce::String& text,
    int standardHeight, int& width, int& height, const juce::PopupMenu::Options& options) {
    juce::LookAndFeel_V4::getIdealPopupMenuSectionHeaderSizeWithOptions(text, standardHeight, width, height, options);
    const auto font = themeFont(popupTheme(options), 14.f, juce::Font::bold);
    width = juce::jmax(width, juce::GlyphArrangement::getStringWidthInt(font, text) + 24);
}
inline void PixelLookAndFeel::drawToggleButton(juce::Graphics& g, juce::ToggleButton& button, bool hover, bool down) {
    const auto p = themePalette(button);
    const auto area = button.getLocalBounds().reduced(1);
    if (usesRelayChrome(componentTheme(button)))
        paintRelaySurface(g, area.toFloat(), down ? p.panel : p.inset, hover ? p.accent : p.border, 5.f);
    else {
        controlMaterials.paint(g, button, area, down ? p.panel : p.inset, p.accent);
        g.setColour(hover ? p.accent : p.border); g.drawRect(area);
    }
    auto mark = area.withSizeKeepingCentre(12, 12).withX(area.getX() + 5);
    g.setColour(button.isEnabled() ? p.text : p.muted.withAlpha(.5f));
    g.drawRect(mark);
    if (button.getToggleState()) g.fillRect(mark.reduced(3));
    g.setFont(themeFont(button, 13.f));
    g.drawFittedText(button.getButtonText(), area.withTrimmedLeft(24), juce::Justification::centredLeft, 1, 1.f);
}
inline void PixelLookAndFeel::drawPresetSelector(juce::Graphics& g, juce::Rectangle<int> bounds, juce::ComboBox& box) {
    const auto p = themePalette(box);
    selectorMaterial.paint(g, bounds, p.inset, p.accent, fluidAnimationSeconds(box), .65f);
}
inline void PixelLookAndFeel::drawPopupMenuBackgroundWithOptions(juce::Graphics& g, int width, int height,
                                                                                const juce::PopupMenu::Options& options) {
    const auto p = popupPalette(options);
    if (usesRelayChrome(popupTheme(options))) {
        g.fillAll(p.inset);
        paintRelaySurface(g, {0.f, 0.f, float(width), float(height)}, p.panel, p.border);
        return;
    }
    // Popups are separate peers: resolve their originating component, not global defaults.
    menuMaterial.paint(g, {0, 0, width, height}, p.panel, p.accent,
            options.getTargetComponent() ? fluidAnimationSeconds(*options.getTargetComponent()) : decorativePhase, .65f);
    g.setColour(p.border); g.drawRect(0, 0, width, height);
}
inline void PixelLookAndFeel::drawPopupMenuItemWithOptions(juce::Graphics& g, const juce::Rectangle<int>& area,
    bool highlighted, const juce::PopupMenu::Item& item, const juce::PopupMenu::Options& options) {
    const auto p = popupPalette(options);
    if (item.isSeparator) {
        g.setColour(p.border); g.fillRect(area.reduced(8, 0).withSizeKeepingCentre(juce::jmax(1, area.getWidth() - 16), 1));
        return;
    }
    if (highlighted && item.isEnabled) {
        if (usesRelayChrome(popupTheme(options))) {
            const auto row = area.reduced(4, 1).toFloat();
            g.setColour(p.accent.withAlpha(.17f));
            g.fillRoundedRectangle(row, 5.f);
        } else {
            g.setColour(p.accent.withAlpha(.18f)); g.fillRect(area.reduced(2, 0));
            g.setColour(p.accent); g.drawRect(area.reduced(2, 0));
        }
    }
    g.setColour(item.isEnabled ? p.text : p.muted.withAlpha(.55f));
    g.setFont(themeFont(popupTheme(options), 14.f));
    auto text = area.reduced(12, 0);
    auto mark = text.removeFromLeft(18);
    if (item.isTicked) g.drawText("+", mark, juce::Justification::centred);
    if (item.image) item.image->drawWithin(g, mark.toFloat().reduced(2), juce::RectanglePlacement::centred, 1.f);
    if (item.subMenu) g.drawText(">", text.removeFromRight(16), juce::Justification::centred);
    if (item.shortcutKeyDescription.isNotEmpty())
        g.drawText(item.shortcutKeyDescription, text.removeFromRight(text.getWidth() / 3), juce::Justification::centredRight);
    g.drawFittedText(item.text, text, juce::Justification::centredLeft, 1, 1.f);
}
inline void PixelLookAndFeel::drawPopupMenuSectionHeaderWithOptions(juce::Graphics& g, const juce::Rectangle<int>& area,
    const juce::String& text, const juce::PopupMenu::Options& options) {
    const auto theme = popupTheme(options);
    g.setColour(themePalette(theme).muted);
    g.setFont(themeFont(theme, 14.f, juce::Font::bold));
    g.drawFittedText(text, area.reduced(12, 0), juce::Justification::centredLeft, 1, 1.f);
}

} // namespace vocalstack
