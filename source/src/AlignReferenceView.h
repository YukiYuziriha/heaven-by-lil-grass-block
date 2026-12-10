#pragma once

#include "AlignReferenceViewModel.h"
#include "VisualTheme.h"
#include <juce_gui_basics/juce_gui_basics.h>
#include <cmath>
#include <optional>
#include <unordered_map>

namespace vocalstack {

class AlignReferenceView final : public juce::Component {
    class RenderButton final : public juce::TextButton {
    public:
        juce::File file;

    private:
        void mouseDown(const juce::MouseEvent& e) override {
            dragging = false;
            juce::TextButton::mouseDown(e);
        }

        void mouseDrag(const juce::MouseEvent& e) override {
            if (dragging || file == juce::File{} || !e.mods.isLeftButtonDown()
                || !e.mouseWasDraggedSinceMouseDown()) return;
            dragging = true;
            setState(buttonNormal);
            juce::DragAndDropContainer::performExternalDragDropOfFiles({file.getFullPathName()}, false, this);
        }

        void paintButton(juce::Graphics& g, bool hover, bool down) override {
            const auto p = themePalette(*this);
            const bool ready = file != juce::File{};
            const auto bounds = getLocalBounds();
            const auto fill = ready ? p.accent.brighter(down ? 0.2f : hover ? 0.08f : 0.0f) : p.inset;
            g.setColour(fill);
            g.fillRect(bounds);
            g.setColour(ready ? fill.contrasting(0.9f) : isEnabled() ? p.text : p.muted);
            if (ready) {
                const float x = 14.0f, y = float(bounds.getCentreY());
                g.drawArrow({x - 6, y, x + 7, y}, 1.0f, 4.0f, 3.0f);
                g.drawArrow({x + 6, y, x - 7, y}, 1.0f, 4.0f, 3.0f);
                g.drawArrow({x, y + 6, x, y - 7}, 1.0f, 4.0f, 3.0f);
                g.drawArrow({x, y - 6, x, y + 7}, 1.0f, 4.0f, 3.0f);
            }
            g.setFont(themeFont(*this, 12.0f, juce::Font::bold));
            g.drawFittedText(getButtonText(), bounds.withTrimmedLeft(ready ? 22 : 0).reduced(3, 0),
                             juce::Justification::centred, 1);
            g.setColour(p.border);
            g.drawRect(bounds);
        }

        bool dragging = false;
    };

public:
    explicit AlignReferenceView(ReferenceViewCallbacks callbacks) : actions(std::move(callbacks)) {
        setComponentID("alignReferenceTimeline");
        setWantsKeyboardFocus(false);
        for (auto* button : {&local, &shared, &copyLink, &join, &newGroup, &setReference, &erase, &split,
                             &zoomOut, &zoomIn, &fit, static_cast<juce::TextButton*>(&render)}) {
            addAndMakeVisible(*button);
            button->setWantsKeyboardFocus(false);
            button->setMouseClickGrabsKeyboardFocus(false);
        }
        local.onClick = [this] { changeMode(false); };
        shared.onClick = [this] { changeMode(true); };
        copyLink.onClick = [this] {
            juce::SystemClipboard::copyTextToClipboard(state.group);
            showStatus("Shared group link copied");
        };
        join.onClick = [this] { openJoin(); };
        newGroup.onClick = [this] { openNewGroup(); };
        setReference.onClick = [this] {
            if (!actions.setReference) return;
            if (actions.setReference()) {
                invalidateRender();
                refresh();
                fitTimeline();
            } else {
                showStatus("Capture a take at a valid project position first");
            }
        };
        erase.onClick = [this] {
            if (!selection || !actions.erase) return;
            if (actions.erase(selection->lane, selection->first, selection->last)) setSelection(std::nullopt);
            else showStatus("Could not delete the selection");
            refresh();
        };
        split.onClick = [this] {
            if (!selection || !actions.split) return;
            if (actions.split(selection->lane, selection->first)) invalidateRender();
            else showStatus("Place the selection start inside a clip to split");
            refresh();
        };
        zoomOut.onClick = [this] { zoom(1.5, 0.5); };
        zoomIn.onClick = [this] { zoom(1.0 / 1.5, 0.5); };
        fit.onClick = [this] { fitTimeline(); };
        render.onClick = [this] { startRender(); };
        render.setTooltip("Render the selected timeline range, then drag the WAV into the DAW");
        setReference.setTooltip("Place the captured original audio at its project position in the active editable reference");
        split.setTooltip("Split a clip at the start of the selected range");
        refresh();
        fitTimeline();
    }

    void refresh() {
        if (!actions.snapshot) return;
        auto next = actions.snapshot();
        const bool changed = next.revision != state.revision;
        state = std::move(next);
        if (changed && (rendering || render.file != juce::File{})) invalidateRender();
        std::erase_if(waves, [](const auto& entry) { return entry.second.pcm.expired(); });
        const int shown = std::max(1, (gridBounds.getHeight() - rulerHeight) / laneHeight);
        firstLane = std::min(firstLane, std::max(0, int(state.lanes.size()) - shown));
        if (selection && !laneById(selection->lane)) setSelection(std::nullopt);
        const auto* lane = selection ? laneById(selection->lane) : nullptr;
        const auto* active = laneById(state.activeLane);
        local.setToggleState(!state.shared, juce::dontSendNotification);
        shared.setToggleState(state.shared, juce::dontSendNotification);
        copyLink.setEnabled(!state.group.empty());
        setReference.setEnabled(state.canSetReference && active && active->editable);
        erase.setEnabled(lane && lane->editable && selection->last > selection->first);
        split.setEnabled(lane && lane->editable);
        setRenderState();
        repaint();
    }

    void resized() override {
        auto body = getLocalBounds().reduced(8, 5);
        auto top = body.removeFromTop(25);
        place(local, top, 48);
        place(shared, top, 58);
        place(setReference, top, 118);
        place(copyLink, top, 70);
        place(join, top, 48);
        place(newGroup, top, 78);

        auto bottom = body.removeFromBottom(25);
        place(erase, bottom, 56);
        place(split, bottom, 48);
        place(render, bottom, 120);
        auto navigation = bottom.removeFromRight(95);
        place(zoomOut, navigation, 25);
        place(zoomIn, navigation, 25);
        place(fit, navigation, 33);
        statusBounds = bottom;
        gridBounds = body.reduced(0, 5);
    }

    void paint(juce::Graphics& g) override {
        const auto p = themePalette(*this);
        g.setColour(p.panel);
        g.fillRect(getLocalBounds());
        g.setColour(p.border);
        g.drawRect(getLocalBounds());
        const auto content = gridBounds.withTrimmedLeft(laneHeaderWidth);
        if (content.isEmpty()) return;
        juce::Graphics::ScopedSaveState gridClip(g);
        g.reduceClipRegion(gridBounds);
        g.setColour(p.inset);
        g.fillRect(content);
        const auto ruler = content.withHeight(rulerHeight);
        paintRuler(g, p, ruler);
        g.setColour(p.muted);
        g.setFont(themeFont(*this, 10.0f));
        g.drawText("BAR / BEAT", gridBounds.withWidth(laneHeaderWidth).withHeight(rulerHeight).withTrimmedLeft(5),
            juce::Justification::centredLeft);
        for (int i = firstLane; i < int(state.lanes.size()); ++i) {
            const auto row = laneBounds(i);
            if (row.getY() >= content.getBottom()) break;
            const auto& lane = state.lanes[size_t(i)];
            paintLane(g, p, row, lane);
        }
        if (state.playheadBeat >= firstBeat && state.playheadBeat <= firstBeat + visibleBeats) {
            const auto x = beatX(state.playheadBeat);
            g.setColour(p.text.withAlpha(0.65f));
            g.drawVerticalLine(x, float(ruler.getBottom()), float(gridBounds.getBottom()));
        }
    }

    void paintOverChildren(juce::Graphics& g) override {
        const auto p = themePalette(*this);
        g.setColour(p.muted);
        g.setFont(themeFont(*this, 11.0f));
        g.drawFittedText(status.isNotEmpty() ? status : "Shift-drag to select | Ctrl-drag to copy",
                         statusBounds, juce::Justification::centredLeft, 1);
    }

    void mouseDown(const juce::MouseEvent& e) override {
        if (!e.mods.isLeftButtonDown()) return;
        const auto* lane = laneAt(e.getPosition());
        if (!lane) return;
        if (e.x < gridBounds.getX() + laneHeaderWidth) {
            if (actions.selectReferenceLane) actions.selectReferenceLane(lane->id);
            refresh();
            return;
        }
        const double beat = atX(e.x);
        const auto* clip = clipAt(*lane, beat);
        gesture = Gesture{lane->id, {}, beat, beat};
        if (clip && !e.mods.isShiftDown()) {
            gesture->clip = clip->id;
            gesture->clipBeat = clip->beat;
            gesture->clipEnd = clip->beat + clip->beats;
            gesture->copy = e.mods.isCtrlDown() || e.mods.isCommandDown();
            if (lane->editable && !gesture->copy && beatX(gesture->clipEnd) - beatX(clip->beat) >= 24) {
                if (e.x - beatX(clip->beat) <= 5) gesture->trimEdge = -1;
                else if (beatX(gesture->clipEnd) - e.x <= 5) gesture->trimEdge = 1;
            }
            setSelection(Selection{lane->id, clip->beat, clip->beat + clip->beats});
        } else {
            setSelection(Selection{lane->id, beat, beat});
        }
    }

    void mouseDrag(const juce::MouseEvent& e) override {
        if (!gesture || !e.mouseWasDraggedSinceMouseDown()) return;
        gesture->dragged = true;
        gesture->copy = e.mods.isCtrlDown() || e.mods.isCommandDown();
        const auto beat = atX(e.x);
        if (gesture->trimEdge != 0) {
            const auto trim = std::clamp(e.mods.isAltDown() ? beat : snap(beat),
                                         gesture->clipBeat, gesture->clipEnd);
            const auto first = gesture->trimEdge < 0 ? gesture->clipBeat : trim;
            const auto last = gesture->trimEdge < 0 ? trim : gesture->clipEnd;
            setSelection(Selection{gesture->lane, first, last});
        } else if (gesture->clip.empty()) {
            setSelection(Selection{gesture->lane, std::min(gesture->pointerBeat, beat),
                                    std::max(gesture->pointerBeat, beat)});
        } else {
            const auto* lane = laneAt(e.getPosition());
            const auto* source = laneById(gesture->lane);
            hoverLane = lane && lane->editable && (gesture->copy || (source && source->editable))
                ? lane->id : std::string{};
            hoverBeat = movedBeat(beat, e.mods.isAltDown());
            repaint();
        }
    }

    void mouseUp(const juce::MouseEvent& e) override {
        if (gesture && gesture->dragged && gesture->trimEdge != 0 && selection && actions.erase) {
            if (selection->last > selection->first) {
                if (actions.erase(selection->lane, selection->first, selection->last)) setSelection(std::nullopt);
                else showStatus("Could not trim the clip");
                refresh();
            }
        } else if (gesture && gesture->dragged && !gesture->clip.empty() && !hoverLane.empty() && actions.transfer) {
            const bool copy = e.mods.isCtrlDown() || e.mods.isCommandDown() || gesture->copy;
            const auto clip = gesture->clip;
            const auto source = gesture->lane;
            const auto dest = hoverLane;
            const auto beat = hoverBeat;
            if (actions.transfer(source, clip, dest, beat, copy)) setSelection(std::nullopt);
            else showStatus("Could not place the clip");
            refresh();
        }
        gesture.reset();
        hoverLane.clear();
        repaint();
    }

    void mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) override {
        if (e.mods.isCtrlDown() || e.mods.isCommandDown()) {
            zoom(std::pow(2.0, -double(wheel.deltaY)), (atX(e.x) - firstBeat) / visibleBeats);
        } else if (e.mods.isShiftDown() || wheel.deltaX != 0.0f) {
            const double delta = wheel.deltaX != 0.0f ? wheel.deltaX : wheel.deltaY;
            firstBeat -= delta * visibleBeats;
        } else {
            const int shown = std::max(1, (gridBounds.getHeight() - rulerHeight) / laneHeight);
            const int maxOffset = std::max(0, int(state.lanes.size()) - shown);
            firstLane = std::clamp(firstLane + (wheel.deltaY < 0.0f ? 1 : -1), 0, maxOffset);
        }
        repaint();
    }

private:
    struct Selection { std::string lane; double first, last; };
    struct Gesture {
        std::string lane, clip;
        double pointerBeat, clipBeat, clipEnd = 0.0;
        int trimEdge = 0;
        bool copy = false, dragged = false;
    };
    struct WaveCache {
        std::weak_ptr<const std::vector<float>> pcm;
        std::array<float, 256> peaks{};
    };

    static constexpr int laneHeaderWidth = 94, rulerHeight = 19, laneHeight = 47;

    static void place(juce::Component& component, juce::Rectangle<int>& row, int width) {
        component.setBounds(row.removeFromLeft(width));
        row.removeFromLeft(4);
    }

    void changeMode(bool useShared) {
        if (actions.setShared) actions.setShared(useShared);
        setSelection(std::nullopt);
        refresh();
    }

    void openJoin() {
        auto* dialog = new juce::AlertWindow("Join shared reference", "Paste the group link from another HEAVEN instance.",
                                             juce::MessageBoxIconType::NoIcon, this);
        dialog->addTextEditor("group", juce::SystemClipboard::getTextFromClipboard().trim(), "Group link");
        dialog->addButton("Join", 1, juce::KeyPress(juce::KeyPress::returnKey));
        dialog->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));
        const SafePointer<AlignReferenceView> self(this);
        dialog->enterModalState(true, juce::ModalCallbackFunction::create([self, dialog](int result) {
            if (!self || result != 1) return;
            const auto group = dialog->getTextEditorContents("group").trim().toStdString();
            if (!self->actions.join || !self->actions.join(group)) {
                self->showStatus("Could not join that group");
                return;
            }
            self->setSelection(std::nullopt);
            self->refresh();
            self->fitTimeline();
        }), true);
    }

    void openNewGroup() {
        const SafePointer<AlignReferenceView> self(this);
        juce::AlertWindow::showOkCancelBox(juce::MessageBoxIconType::QuestionIcon, "Start a new shared group?",
            "This instance will leave its current shared group. Your Local reference stays with this instance.",
            "New group", "Cancel", this, juce::ModalCallbackFunction::create([self](int result) {
                if (!self || result != 1 || !self->actions.leaveWithNewGroup) return;
                self->actions.leaveWithNewGroup();
                self->setSelection(std::nullopt);
                self->refresh();
            }));
    }

    void showStatus(const juce::String& text) { status = text; repaint(); }

    void setSelection(std::optional<Selection> next) {
        selection = std::move(next);
        invalidateRender();
        const auto* lane = selection ? laneById(selection->lane) : nullptr;
        erase.setEnabled(lane && lane->editable && selection->last > selection->first);
        split.setEnabled(lane && lane->editable);
        repaint();
    }

    void invalidateRender() {
        ++renderGeneration;
        rendering = false;
        render.file = juce::File{};
        showStatus({});
        setRenderState();
    }

    void setRenderState() {
        const bool ready = render.file != juce::File{};
        render.setButtonText(rendering ? "Rendering..." : ready ? "Drag WAV" : "Render WAV");
        render.setMouseCursor(ready ? juce::MouseCursor::DraggingHandCursor : juce::MouseCursor::NormalCursor);
        render.setEnabled(!rendering && selection && selection->last > selection->first);
    }

    void startRender() {
        if (rendering || render.file != juce::File{} || !selection || !actions.render
            || selection->last <= selection->first) return;
        rendering = true;
        setRenderState();
        const auto request = ++renderGeneration;
        const SafePointer<AlignReferenceView> self(this);
        actions.render(selection->lane, selection->first, selection->last, [self, request](juce::File file) {
            auto complete = [self, request, file = std::move(file)]() {
                if (!self || self->renderGeneration != request) return;
                self->rendering = false;
                self->render.file = file;
                self->showStatus(file == juce::File{} ? "Could not render this range" : "WAV ready");
                self->setRenderState();
            };
            if (juce::MessageManager::getInstance()->isThisTheMessageThread()) complete();
            else juce::MessageManager::callAsync(std::move(complete));
        });
    }

    const ReferenceViewLane* laneById(const std::string& id) const {
        const auto it = std::find_if(state.lanes.begin(), state.lanes.end(), [&](const auto& lane) { return lane.id == id; });
        return it == state.lanes.end() ? nullptr : &*it;
    }

    const ReferenceViewLane* laneAt(juce::Point<int> point) const {
        if (!gridBounds.withTrimmedTop(rulerHeight).contains(point)) return nullptr;
        const int row = firstLane + (point.y - gridBounds.getY() - rulerHeight) / laneHeight;
        return row < int(state.lanes.size()) ? &state.lanes[size_t(row)] : nullptr;
    }

    static const heaven::align::ReferenceClip* clipAt(const ReferenceViewLane& lane, double beat) {
        const auto it = std::find_if(lane.clips.begin(), lane.clips.end(), [&](const auto& clip) {
            return beat >= clip.beat && beat < clip.beat + clip.beats;
        });
        return it == lane.clips.end() ? nullptr : &*it;
    }

    juce::Rectangle<int> laneBounds(int index) const {
        return {gridBounds.getX(), gridBounds.getY() + rulerHeight + (index - firstLane) * laneHeight,
                gridBounds.getWidth(), laneHeight};
    }

    int beatX(double beat) const {
        const auto content = gridBounds.withTrimmedLeft(laneHeaderWidth);
        return content.getX() + juce::roundToInt((beat - firstBeat) / visibleBeats * content.getWidth());
    }

    double atX(int x) const {
        const auto content = gridBounds.withTrimmedLeft(laneHeaderWidth);
        const auto position = std::clamp(double(x - content.getX()) / std::max(1, content.getWidth()), 0.0, 1.0);
        return firstBeat + position * visibleBeats;
    }

    double movedBeat(double pointer, bool freeMove) const {
        const auto beat = gesture->clipBeat + pointer - gesture->pointerBeat;
        return freeMove ? beat : snap(beat);
    }

    double snap(double beat) const {
        const auto step = state.beatUnit / 4.0;
        return state.barStartBeat + std::round((beat - state.barStartBeat) / step) * step;
    }

    void fitTimeline() {
        double low = std::min(0.0, state.playheadBeat);
        double high = std::max(16.0, state.playheadBeat);
        for (const auto& lane : state.lanes) {
            for (const auto& clip : lane.clips) {
                low = std::min(low, clip.beat);
                high = std::max(high, clip.beat + clip.beats);
            }
        }
        firstBeat = std::floor(low / 4.0) * 4.0;
        visibleBeats = std::ceil((high - firstBeat + 1.0) / 4.0) * 4.0;
        repaint();
    }

    void zoom(double factor, double at) {
        const double old = visibleBeats;
        visibleBeats = std::clamp(old * factor, 2.0, 65536.0);
        firstBeat += (old - visibleBeats) * at;
        repaint();
    }

    const auto& peaksFor(const heaven::align::ReferenceClip& clip) {
        auto& entry = waves[clip.samples.get()];
        if (entry.pcm.lock() != clip.samples) {
            entry.pcm = clip.samples;
            const auto& samples = *clip.samples;
            for (size_t i = 0; i < entry.peaks.size(); ++i) {
                const auto start = i * samples.size() / entry.peaks.size();
                const auto end = (i + 1) * samples.size() / entry.peaks.size();
                float peak = 0.0f;
                for (auto j = start; j < end; j += std::max<size_t>(1, (end - start) / 128))
                    peak = std::max(peak, std::abs(samples[j]));
                entry.peaks[i] = std::clamp(peak, 0.0f, 1.0f);
            }
        }
        return entry.peaks;
    }

    void paintRuler(juce::Graphics& g, const ThemePalette& p, juce::Rectangle<int> ruler) const {
        if (ruler.getWidth() <= 0) return;
        const auto barLength = state.beatUnit * state.beatsPerBar;
        const auto desired = visibleBeats * 43.0 / ruler.getWidth();
        const auto step = desired <= state.beatUnit ? state.beatUnit
            : barLength * std::pow(2.0, std::ceil(std::log2(std::max(1.0, desired / barLength))));
        g.setFont(themeFont(*this, 10.0f));
        const auto anchor = state.barStartBeat;
        for (double beat = anchor + std::ceil((firstBeat - anchor) / step) * step; beat < firstBeat + visibleBeats; beat += step) {
            const auto x = beatX(beat);
            const auto offset = int64_t(std::llround((beat - anchor) / state.beatUnit));
            const auto beatInBar = (offset % state.beatsPerBar + state.beatsPerBar) % state.beatsPerBar;
            const auto bar = state.barNumber + (offset - beatInBar) / state.beatsPerBar + 1;
            g.setColour(p.border);
            g.drawVerticalLine(x, float(ruler.getY()), float(gridBounds.getBottom()));
            g.setColour(p.muted);
            const auto label = beatInBar == 0 ? juce::String(bar) : juce::String(bar) + "." + juce::String(beatInBar + 1);
            g.drawText(label, x + 3, ruler.getY(), 40, rulerHeight,
                juce::Justification::centredLeft);
        }
    }

    void paintLane(juce::Graphics& g, const ThemePalette& p, juce::Rectangle<int> row, const ReferenceViewLane& lane) {
        const auto head = row.removeFromLeft(laneHeaderWidth);
        const bool selected = state.activeLane == lane.id;
        g.setColour(selected ? p.accent.withAlpha(0.18f) : p.panel);
        g.fillRect(head);
        g.setColour(selected ? p.accent : p.text);
        g.setFont(themeFont(*this, 12.0f, juce::Font::bold));
        g.drawFittedText(lane.name, head.reduced(5, 0).withTrimmedBottom(lane.editable ? 0 : 13),
            juce::Justification::centredLeft, 1);
        if (!lane.editable) {
            g.setFont(themeFont(*this, 9.0f));
            g.setColour(p.muted);
            g.drawText("Read only", head.withTrimmedLeft(5).removeFromBottom(17), juce::Justification::centredLeft);
        }
        for (const auto& clip : lane.clips) {
            if (clip.beat + clip.beats <= firstBeat || clip.beat >= firstBeat + visibleBeats) continue;
            const int x = beatX(std::max(firstBeat, clip.beat));
            const int right = beatX(std::min(firstBeat + visibleBeats, clip.beat + clip.beats));
            const auto area = juce::Rectangle<int>::leftTopRightBottom(x, row.getY() + 2, std::max(x + 1, right), row.getBottom() - 3);
            g.setColour((lane.editable ? p.secondary : p.muted).withAlpha(0.27f));
            g.fillRect(area);
            g.setColour(lane.editable ? p.secondary : p.muted);
            g.drawRect(area);
            if (clip.samples && !clip.samples->empty()) {
                const auto& peaks = peaksFor(clip);
                for (int column = area.getX() + 1; column < area.getRight() - 1; ++column) {
                    const double sample = heaven::align::sourceSecondsAt(clip, atX(column) - clip.beat) * clip.sampleRate;
                    const auto bin = size_t(std::clamp(sample * double(peaks.size()) / double(clip.samples->size()),
                                                       0.0, double(peaks.size() - 1)));
                    const float half = peaks[bin] * float(area.getHeight() - 5) * 0.5f;
                    const float y = float(area.getCentreY());
                    g.drawVerticalLine(column, y - half, y + half);
                }
            }
        }
        if (selection && selection->lane == lane.id && selection->last >= firstBeat
            && selection->first <= firstBeat + visibleBeats) {
            const int x = beatX(std::max(firstBeat, selection->first));
            const int right = beatX(std::min(firstBeat + visibleBeats, selection->last));
            g.setColour(p.accent.withAlpha(0.35f));
            g.fillRect(x, row.getY(), std::max(1, right - x), row.getHeight());
        }
        if (gesture && hoverLane == lane.id && hoverBeat < firstBeat + visibleBeats) {
            const auto end = hoverBeat + gesture->clipEnd - gesture->clipBeat;
            if (end > firstBeat) {
                const int x = beatX(std::max(firstBeat, hoverBeat));
                const int right = beatX(std::min(firstBeat + visibleBeats, end));
                g.setColour(p.accent.withAlpha(0.35f));
                g.fillRect(x, row.getY() + 2, std::max(1, right - x), row.getHeight() - 4);
            }
        }
        g.setColour(p.border);
        g.drawHorizontalLine(row.getBottom() - 1, float(head.getX()), float(row.getRight()));
    }

    ReferenceViewCallbacks actions;
    ReferenceViewSnapshot state;
    std::optional<Selection> selection;
    std::optional<Gesture> gesture;
    std::unordered_map<const std::vector<float>*, WaveCache> waves;
    std::string hoverLane;
    double hoverBeat = 0.0, firstBeat = 0.0, visibleBeats = 16.0;
    int firstLane = 0;
    unsigned renderGeneration = 0;
    bool rendering = false;
    juce::Rectangle<int> gridBounds, statusBounds;
    juce::String status;
    juce::TextButton local{"Local"}, shared{"Shared"}, copyLink{"Copy link"}, join{"Join..."}, newGroup{"New group"},
        setReference{"Set as Reference"}, erase{"Delete"}, split{"Split"}, zoomOut{"-"}, zoomIn{"+"}, fit{"Fit"};
    RenderButton render;
};

} // namespace vocalstack
