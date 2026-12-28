#pragma once

#include "AlignReferenceViewModel.h"
#include "AlignToolButton.h"
#include "VisualTheme.h"
#include <juce_gui_basics/juce_gui_basics.h>
#include <cmath>
#include <optional>
#include <unordered_map>

namespace vocalstack {

class AlignReferenceView final : public juce::Component, public juce::FileDragAndDropTarget, public juce::TooltipClient {
public:
    bool isInterestedInFileDrag(const juce::StringArray& files) override {
        return actions.importFiles && !files.isEmpty();
    }

    void filesDropped(const juce::StringArray& files, int x, int y) override {
        filePointer.reset();
        const auto* lane = laneAt({x, y});
        if (!lane || !lane->editable || x < gridBounds.getX() + laneHeaderWidth || !actions.importFiles) {
            showStatus("Drop audio onto an editable lane");
            return;
        }
        const auto laneId = lane->id;
        ViewportScope viewport(*this, laneId.rfind("detail/", 0) == 0);
        const auto beat = snap(atX(x));
        showStatus("Importing audio...");
        const SafePointer<AlignReferenceView> self(this);
        actions.importFiles(laneId, beat, files, [self](juce::String error) {
            if (!self) return;
            self->refresh();
            self->showStatus(error.isEmpty() ? "Audio imported" : error);
        });
    }

    explicit AlignReferenceView(ReferenceViewCallbacks callbacks) : actions(std::move(callbacks)) {
        setComponentID("alignReferenceTimeline");
        setWantsKeyboardFocus(false);
        setMouseClickGrabsKeyboardFocus(false);
        for (auto* button : std::initializer_list<juce::TextButton*>{&local, &shared, &copyLink, &join, &newGroup, &erase, &split,
                             &pointerTool, &timeTool, &pencilTool, &sprayTool, &knifeTool, &eraserTool, &alignClipButton, &tuneClipButton,
                             &alignedToggle, &monitor, &auditionButton, &zoomOut, &zoomIn, &fit}) {
            addAndMakeVisible(*button);
            button->setWantsKeyboardFocus(false);
            button->setMouseClickGrabsKeyboardFocus(false);
        }
        int index = 0;
        for (auto* button : toolButtons()) {
            const int i = index++;
            button->setTooltip(button->getButtonText() + " (" + juce::String(i + 1) + ")");
            button->onClick = [this, i] { selectTool(i); };
        }
        selectTool(0);
        local.setTooltip("Use this instance's local guide for legacy capture. REF controls offline lane alignment.");
        shared.setTooltip("Share a guide between instances. The REF buttons select the alignment reference.");
        alignClipButton.setTooltip("Render only the selected clip or event against the reference");
        tuneClipButton.setComponentID("alignTune");
        tuneClipButton.onClick = [this] { renderSelectedClip(true); };
        monitor.setComponentID("alignMonitor");
        monitor.setTooltip("Connect the arranger to this instance's outputs and enable clip audition. Exports and ARA host playback are independent.");
        monitor.onClick = [this] {
            if (actions.setMonitor) actions.setMonitor(!monitorOn());
            if (!monitorOn()) stopAudition();
            refresh();
        };
        alignedToggle.setTooltip("Switch between the original recording and the latest processed version");
        local.onClick = [this] { changeMode(false); };
        shared.onClick = [this] { changeMode(true); };
        copyLink.onClick = [this] {
            juce::SystemClipboard::copyTextToClipboard(state.group);
            showStatus("Shared group link copied");
        };
        join.onClick = [this] { openJoin(); };
        newGroup.onClick = [this] { openNewGroup(); };
        erase.onClick = [this] {
            if (!selection || !actions.erase) return;
            if (actions.erase(selection->lane, selection->first, selection->last)) setSelection(std::nullopt);
            else showStatus("Could not delete the selection");
            refresh();
        };
        split.onClick = [this] {
            if (!selection || !actions.split) return;
            if (!actions.split(selection->lane, selection->first)) showStatus("Place the selection start inside a clip to split");
            refresh();
        };
        zoomOut.onClick = [this] { zoom(1.5, 0.5); };
        zoomIn.onClick = [this] { zoom(1.0 / 1.5, 0.5); };
        fit.onClick = [this] { fitTimeline(); saveHorizontalViewport(); };
        alignClipButton.onClick = [this] { renderSelectedClip(false); };
        alignedToggle.onClick = [this] {
            const auto* clip = selectedClip();
            if (!clip || !selection || !actions.useAligned) return;
            if (!actions.useAligned(selection->lane, clip->id, !playbackVersions(*clip).processed))
                showStatus("Could not change version");
            refresh();
        };
        auditionButton.setTooltip("Audition the selected clip or event");
        auditionButton.onClick = [this] {
            if (!selection || !selectedClip()) return;
            const auto& range = *selection;
            if (isDetail(range.lane)) {
                if (const auto* parent = laneById(detailLane)) {
                    for (const auto& clip : parent->clips) {
                        if (clip.id != detailClip) continue;
                        const auto first = std::clamp(range.first, 0.0, clip.beats);
                        const auto last = std::clamp(range.last, 0.0, clip.beats);
                        audition(detailLane, clip.beat + first, clip.beat + last);
                        break;
                    }
                }
            } else audition(range.lane, range.first, range.last);
        };
        split.setTooltip("Split a clip at the start of the selected range");
        refresh();
    }

    // Only the clock needs frame-rate polling. Avoid copying lanes and event
    // trees or acquiring the project mutex just to move the transport line.
    void updatePlayhead(double beat) {
        if (!std::isfinite(beat) || state.playheadBeat == beat) return;
        if (!gesture && !exportArmed && (beat < firstBeat || beat > firstBeat + visibleBeats * 0.9))
            firstBeat = std::max(0.0, beat - visibleBeats * (beat < firstBeat ? 0.1 : 0.9));
        state.playheadBeat = beat;
        repaint(gridBounds);
    }

    void pollTransport() {
        if (actions.readBeat) updatePlayhead(actions.readBeat());
    }

    void refresh() {
        if (!actions.snapshot) return;
        auto next = actions.snapshot();
        updatePlayhead(next.playheadBeat);
        const bool changed = next.revision != state.revision;
        state = std::move(next);
        if (!detailLane.empty()) {
            const auto* parent = laneById(detailLane);
            if (parent) {
                const auto it = std::find_if(parent->clips.begin(), parent->clips.end(), [this](const auto& clip) { return clip.id == detailClip; });
                if (it != parent->clips.end()) {
                    ReferenceViewLane detail;
                    detail.id = "detail/" + detailLane + "/" + detailClip;
                    detail.name = "Clip contents";
                    detail.editable = parent->editable;
                    detail.clips = heaven::align::clipEvents(*it);
                    state.lanes.push_back(std::move(detail));
                }
            }
        }
        if (!detailLane.empty() && (state.lanes.empty() || !isDetail(state.lanes.back().id))) {
            detailLane.clear();
            detailClip.clear();
        }
        if (viewportRestoreRevision != state.viewportRestoreRevision) {
            viewportRestoreRevision = state.viewportRestoreRevision;
            savedViewport = state.viewport;
            if (savedViewport.visibleBeats > 0.0) {
                firstBeat = savedViewport.firstBeat;
                visibleBeats = savedViewport.visibleBeats;
            } else {
                fitTimeline();
            }
            laneHeight = savedViewport.laneHeight > 0 ? savedViewport.laneHeight : defaultLaneHeight();
        }
        if (changed) {
            stopAudition();
            if (gesture) cancelGesture();
        } else if (!auditionedLane.empty() && actions.auditionActive && !actions.auditionActive()) {
            auditionedLane.clear();
            laneAudition = false;
        }
        if (pointer && !gesture) {
            const auto mods = juce::ModifierKeys::getCurrentModifiersRealtime();
            if (mods.withoutMouseButtons() != pointerMods.withoutMouseButtons()) {
                pointerMods = mods;
                if (const auto* lane = laneAt(*pointer)) {
                    ViewportScope viewport(*this, isDetail(lane->id));
                    const auto hit = hitAt(*lane, *pointer, mods);
                    updateCursor(hit.action, mods, false, hit.right);
                }
            }
        }
        if ((gesture || exportArmed) && !juce::ModifierKeys::getCurrentModifiersRealtime().isLeftButtonDown())
            cancelGesture();
        std::erase_if(waves, [](const auto& entry) { return entry.second.pcm.expired(); });
        const int shown = std::max(1, (arrangerBottom() - gridBounds.getY() - rulerHeight) / laneHeight);
        const int projectLanes = int(state.lanes.size()) - (!state.lanes.empty() && state.lanes.back().id.rfind("detail/", 0) == 0 ? 1 : 0);
        firstLane = std::min(firstLane, std::max(0, projectLanes - shown));
        if (selection && !laneById(selection->lane)) setSelection(std::nullopt);
        const auto* lane = selection ? laneById(selection->lane) : nullptr;
        const bool hostMode = actions.araMode && actions.araMode();
        for (auto* button : {&local, &shared, &copyLink, &join, &newGroup}) button->setVisible(!hostMode);
        local.setToggleState(!state.shared, juce::dontSendNotification);
        shared.setToggleState(state.shared, juce::dontSendNotification);
        copyLink.setEnabled(!state.group.empty());
        erase.setEnabled(lane && lane->editable && selection->last > selection->first);
        split.setEnabled(lane && lane->editable);
        const auto* selected = selectedClip();
        const auto* parent = lane && isDetail(lane->id) ? laneById(detailLane) : lane;
        alignClipButton.setEnabled(selected && parent && parent->editable && !parent->reference
                                   && !parent->aligning && actions.alignClip);
        tuneClipButton.setEnabled(selected && parent && parent->editable && !parent->reference
                                  && !parent->aligning && state.tuneAvailable && actions.tuneClip);
        tuneClipButton.setTooltip(state.tuneAvailable
            ? "Pitch-correct the selected clip's latest processed or original audio."
            : "Connect and enable a Tune effect with a nonzero Mix to render Tune.");
        monitor.setEnabled(bool(actions.setMonitor));
        monitor.setToggleState(monitorOn(), juce::dontSendNotification);
        refreshVersionToggle(selected);
        refreshAuditionButton();
        repaint();
    }

    void resized() override {
        auto body = getLocalBounds().reduced(8, 5);
        auto top = body.removeFromTop(25).removeFromRight(322);
        place(local, top, 48);
        place(shared, top, 58);
        place(copyLink, top, 70);
        place(join, top, 48);
        place(newGroup, top, 78);

        auto toolRow = body.removeFromTop(25);
        place(pointerTool, toolRow, 30);
        place(timeTool, toolRow, 30);
        place(pencilTool, toolRow, 30);
        place(sprayTool, toolRow, 30);
        place(knifeTool, toolRow, 30);
        place(eraserTool, toolRow, 30);
        place(alignClipButton, toolRow, 55);
        place(tuneClipButton, toolRow, 52);
        place(alignedToggle, toolRow, 91);
        place(monitor, toolRow, 73);
        place(auditionButton, toolRow, 42);
        auto bottom = body.removeFromBottom(25);
        place(erase, bottom, 56);
        place(split, bottom, 48);
        auto navigation = bottom.removeFromRight(95);
        place(zoomOut, navigation, 25);
        place(zoomIn, navigation, 25);
        place(fit, navigation, 33);
        statusBounds = bottom;
        gridBounds = body.reduced(0, 5);
        if (savedViewport.laneHeight == 0) laneHeight = defaultLaneHeight();
    }

    void paint(juce::Graphics& g) override {
        const auto p = themePalette(*this);
        g.setColour(p.panel);
        g.fillRect(getLocalBounds());
        g.setColour(p.border);
        g.drawRect(getLocalBounds());
        g.setColour(p.accent);
        g.setFont(themeFont(*this, 12.f, juce::Font::bold));
        for (const auto& lane : state.lanes) {
            if (!lane.reference) continue;
            g.drawFittedText("REFERENCE   " + juce::String(lane.name), {9, 5, 147, 23},
                             juce::Justification::centredLeft, 1);
            break;
        }
        g.setColour(p.muted);
        g.setFont(themeFont(*this, 11.5f));
        g.drawFittedText("Drop audio onto a voice. Click REF to change the guide.",
                         {162, 5, juce::jmax(0, local.getX() - 172), 23}, juce::Justification::centredLeft, 1);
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
            if (state.lanes[size_t(i)].id.rfind("detail/", 0) == 0 || row.getY() >= arrangerBottom()) break;
            const auto& lane = state.lanes[size_t(i)];
            paintLane(g, p, row, lane);
        }
        if (!detailLane.empty() && !state.lanes.empty() && state.lanes.back().id.rfind("detail/", 0) == 0) {
            ViewportScope viewport(*this, true);
            auto detail = detailBounds();
            juce::Graphics::ScopedSaveState detailClipState(g);
            g.reduceClipRegion(detail);
            g.setColour(p.panel);
            g.fillRect(detail);
            paintRuler(g, p, detail.withTrimmedLeft(laneHeaderWidth).withHeight(rulerHeight));
            paintLane(g, p, detail.withTrimmedTop(rulerHeight), state.lanes.back());
            if (const auto* parent = laneById(detailLane)) {
                for (const auto& clip : parent->clips) {
                    if (clip.id != detailClip) continue;
                    const auto beat = state.playheadBeat - clip.beat;
                    if (beat >= firstBeat && beat <= firstBeat + visibleBeats && beat <= clip.beats) {
                        g.setColour(p.text.withAlpha(0.65f));
                        g.drawVerticalLine(beatX(beat), float(detail.getY() + rulerHeight), float(detail.getBottom()));
                    }
                    break;
                }
            }
        }
        if (state.playheadBeat >= firstBeat && state.playheadBeat <= firstBeat + visibleBeats) {
            const auto x = beatX(state.playheadBeat);
            g.setColour(p.text.withAlpha(0.65f));
            g.drawVerticalLine(x, float(ruler.getBottom()), float(arrangerBottom()));
        }
    }

    void paintOverChildren(juce::Graphics& g) override {
        const auto p = themePalette(*this);
        g.setColour(p.muted);
        g.setFont(themeFont(*this, 11.0f));
        const auto* hovered = pointer ? laneAt(*pointer) : nullptr;
        const auto laneStatus = hovered && pointer->x < gridBounds.getX() + laneHeaderWidth ? hovered->alignmentMessage : juce::String{};
        g.drawFittedText(laneStatus.isNotEmpty() ? laneStatus : status.isNotEmpty() ? status : "Shift bypasses snap | Ctrl-drag copies | Alt-drag exports",
                         statusBounds, juce::Justification::centredLeft, 1);
    }

    bool keyPressed(const juce::KeyPress& key) override {
        const auto c = key.getKeyCode();
        const auto mods = key.getModifiers();
        if (mods.isCtrlDown() || mods.isCommandDown()) {
            if (c == 'z' || c == 'Z') {
                cancelGesture();
                if (actions.undo && actions.undo()) {
                    setSelection(std::nullopt);
                    refresh();
                }
                return true;
            }
            if (c == 'j' || c == 'J') {
                if (selectedIds.size() < 2 || !actions.joinClips) return true;
                if (actions.joinClips(selectedLane, selectedIds)) {
                    const auto laneId = selectedLane;
                    const auto ids = selectedIds;
                    refresh();
                    if (const auto* lane = laneById(laneId)) {
                        for (const auto& clip : lane->clips) {
                            if (std::find(ids.begin(), ids.end(), clip.id) == ids.end()) continue;
                            selectClip(laneId, clip, false);
                            break;
                        }
                    }
                } else showStatus("Select all clips between the first and last clip to join");
                return true;
            }
            return false;
        }
        if (c == juce::KeyPress::escapeKey) {
            stopAudition();
            cancelGesture();
            setSelection(std::nullopt);
            return true;
        }
        if (c == juce::KeyPress::deleteKey && erase.isEnabled()) {
            erase.onClick();
            return true;
        }
        if (c >= '1' && c <= '6' && !mods.isAltDown() && !mods.isShiftDown()) {
            selectTool(c - '1');
            return true;
        }
        return false;
    }

    void cancelInteraction() {
        stopAudition();
        if (gesture || exportArmed) cancelGesture();
    }

    void visibilityChanged() override { if (!isShowing()) cancelInteraction(); }

    void mouseDoubleClick(const juce::MouseEvent& e) override {
        if (tool != 0 || e.x < gridBounds.getX() + laneHeaderWidth) return;
        const auto* lane = laneAt(e.getPosition());
        if (!lane || isDetail(lane->id)) return;
        if (const auto* clip = clipAt(*lane, atX(e.x))) { openDetail(lane->id, *clip); refresh(); }
    }

    void mouseEnter(const juce::MouseEvent& e) override { mouseMove(e); }

    void mouseMove(const juce::MouseEvent& e) override {
        pointer = e.getPosition();
        pointerMods = e.mods;
        const auto* lane = laneAt(*pointer);
        ViewportScope viewport(*this, detailBounds().contains(*pointer));
        const auto hit = lane ? hitAt(*lane, *pointer, e.mods) : Hit{};
        updateCursor(hit.action, e.mods, false, hit.right);
        repaint();
    }

    void mouseExit(const juce::MouseEvent&) override {
        pointer.reset();
        repaint();
    }

    juce::String getTooltip() override {
        if (!pointer || pointer->x < gridBounds.getX() + laneHeaderWidth) return {};
        const auto* lane = laneAt(*pointer);
        if (!lane) return {};
        const auto headerY = pointer->y - rowBounds(*lane).getY() - 2;
        if (headerY < 0 || headerY >= clipHeaderHeight) return {};
        ViewportScope viewport(*this, isDetail(lane->id));
        const auto* clip = clipAt(*lane, atX(pointer->x));
        return clip ? clipBadge(*clip, false) : juce::String{};
    }

    void fileDragMove(const juce::StringArray&, int x, int y) override {
        filePointer = juce::Point<int>{x, y};
        repaint();
    }
    void fileDragExit(const juce::StringArray&) override { filePointer.reset(); repaint(); }

    void mouseDown(const juce::MouseEvent& e) override {
        if (!e.mods.isLeftButtonDown()) return;
        showStatus({});
        cancelGesture();
        const auto* lane = laneAt(e.getPosition());
        if (!lane) return;
        if (e.x < gridBounds.getX() + laneHeaderWidth) {
            handleLaneHeader(*lane, e.getPosition());
            return;
        }
        stopAudition();
        ViewportScope viewport(*this, isDetail(lane->id));
        const auto hit = hitAt(*lane, e.getPosition(), e.mods);
        if (hit.action == Edit::none) return;

        Gesture edit;
        edit.lane = lane->id;
        edit.rawStart = atX(e.x);
        edit.y = e.y;
        edit.action = hit.action;
        edit.right = hit.right;
        edit.fadeWidth = hit.width;
        edit.curve = hit.curve;
        if (hit.clip) edit.clip = *hit.clip;
        if (tool == 3) {
            if (isDetail(lane->id) && hit.clip) {
                edit.seedLane = lane->id;
                edit.seedClip = hit.clip->id;
            } else {
                edit.seedLane = seedLane;
                edit.seedClip = seedClip;
            }
        }
        gesture = std::move(edit);
        if (hit.action == Edit::exportWav) return;
        if (hit.clip && tool == 0 && !multiSelect(e.mods)) selectClip(lane->id, *hit.clip, false);
        if (!hit.clip && tool == 0 && !multiSelect(e.mods)) setSelection(std::nullopt);
        updateGesture(e);
    }

    void mouseDrag(const juce::MouseEvent& e) override {
        if (exportArmed) { tryExportDrag(); return; }
        if (!gesture || !e.mouseWasDraggedSinceMouseDown()) return;
        if (gesture->action == Edit::exportWav) {
            const auto request = std::move(*gesture);
            cancelGesture();
            armExport(request.lane, request.clip);
            return;
        }
        gesture->dragged = true;
        updateGesture(e);
    }

    void mouseUp(const juce::MouseEvent& e) override {
        if (exportArmed) { cancelGesture(); return; }
        if (!gesture) return;
        if (gesture->action == Edit::exportWav) { cancelGesture(); return; }
        // The last drag event supplied the coordinates and modifiers shown in the preview.
        if (!gesture->dragged) updateGesture(e);
        const auto edit = std::move(*gesture);
        const auto preview = std::move(previewClip);
        const auto target = hoverLane;
        const auto range = previewRange;
        cancelGesture();
        const bool drag = edit.dragged;
        const auto& clip = edit.clip;
        switch (edit.action) {
            case Edit::move:
                if (drag && preview && actions.transfer) {
                    if (actions.transfer(edit.lane, clip.id, target, preview->beat, edit.copy))
                        setSelection(std::nullopt);
                    else showStatus("Could not place the clip");
                }
                break;
            case Edit::edge:
                if (drag && preview && actions.resize
                    && (preview->beat != clip.beat || preview->beats != clip.beats)) {
                    if (actions.resize(edit.lane, clip.id, preview->beat, preview->beat + preview->beats, edit.stretch))
                        setSelection(std::nullopt);
                    else showStatus("Could not edit this edge");
                }
                break;
            case Edit::fadeWidth: case Edit::fadeCurve:
                if (drag && preview && actions.fade) {
                    if (!actions.fade(edit.lane, clip.id, edit.right,
                          edit.right ? preview->fadeOut : preview->fadeIn,
                          edit.right ? preview->curveOut : preview->curveIn)) showStatus("Could not adjust fade");
                }
                break;
            case Edit::time:
                if (range && (drag || clip.id.empty() || tool == 1)) setSelection(*range);
                break;
            case Edit::pencil: case Edit::spray:
                if (edit.action == Edit::spray && edit.seedClip.empty()) showStatus("Select audio to repeat");
                else if (range && actions.draw
                    && !actions.draw(edit.lane, range->first, range->last, edit.seedLane, edit.seedClip))
                    showStatus("Could not draw here");
                break;
            case Edit::eraser:
                if (range && actions.erase) {
                    const auto first = drag && range->last > range->first ? range->first : clip.beat;
                    const auto last = drag && range->last > range->first ? range->last : clip.beat + clip.beats;
                    if (last > first && actions.erase(edit.lane, first, last)) setSelection(std::nullopt);
                }
                break;
            case Edit::knife:
                if (range) cutRange(edit.lane, *range, drag);
                break;
            default: break;
        }
        if (tool == 0 && !drag && !clip.id.empty()) {
            if (multiSelect(e.mods) && !isDetail(edit.lane)) selectClip(edit.lane, clip, true);
            else {
                selectClip(edit.lane, clip, false);
                if (!isDetail(edit.lane)) openDetail(edit.lane, clip);
            }
        }
        refresh();
    }

    void mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) override {
        const bool inDetail = detailBounds().contains(e.getPosition()) && !detailLane.empty();
        if (gesture || exportArmed) return;
        ViewportScope viewport(*this, inDetail);
        if (e.mods.isCtrlDown() || e.mods.isCommandDown()) {
            zoom(std::pow(2.0, -double(wheel.deltaY)), (atX(e.x) - firstBeat) / visibleBeats);
        } else if (e.mods.isAltDown() || wheel.deltaX != 0.0f) {
            const double delta = wheel.deltaX != 0.0f ? wheel.deltaX : wheel.deltaY;
            firstBeat = std::max(0.0, firstBeat - delta * visibleBeats);
            saveHorizontalViewport();
        } else if (!inDetail && e.mods.isShiftDown()) {
            const auto upperLimit = std::max({150, defaultLaneHeight(), laneHeight});
            const auto height = std::clamp(juce::roundToInt(laneHeight * std::pow(2.0, double(wheel.deltaY))), 47, upperLimit);
            if (height != laneHeight) {
                laneHeight = height;
                savedViewport.laneHeight = height;
                saveViewport();
            }
            refresh();
        } else if (!inDetail && wheel.deltaY != 0.0f) {
            const int shown = std::max(1, (arrangerBottom() - gridBounds.getY() - rulerHeight) / laneHeight);
            const int projectLanes = int(state.lanes.size()) - (!state.lanes.empty() && state.lanes.back().id.rfind("detail/", 0) == 0 ? 1 : 0);
            const int maxOffset = std::max(0, projectLanes - shown);
            firstLane = std::clamp(firstLane + (wheel.deltaY < 0.0f ? 1 : -1), 0, maxOffset);
        }
        repaint();
    }

private:
    struct ViewportScope {
        AlignReferenceView& view;
        bool detail;
        ViewportScope(AlignReferenceView& owner, bool isDetail) : view(owner), detail(isDetail) {
            if (detail) {
                view.detailViewportActive = !view.detailViewportActive;
                std::swap(view.firstBeat, view.detailFirstBeat);
                std::swap(view.visibleBeats, view.detailVisibleBeats);
            }
        }
        ~ViewportScope() {
            if (detail) {
                view.detailViewportActive = !view.detailViewportActive;
                std::swap(view.firstBeat, view.detailFirstBeat);
                std::swap(view.visibleBeats, view.detailVisibleBeats);
            }
        }
    };
    struct Selection { std::string lane; double first, last; };
    enum class Edit { none, time, move, edge, fadeWidth, fadeCurve, exportWav, pencil, spray, knife, eraser };
    struct Hit {
        Edit action = Edit::none;
        const heaven::align::ReferenceClip* clip = nullptr;
        bool right = false;
        double width = 0.0, curve = 0.0;
    };
    struct Gesture {
        std::string lane, seedLane, seedClip;
        heaven::align::ReferenceClip clip;
        double rawStart = 0.0, fadeWidth = 0.0, curve = 0.0;
        int y = 0;
        Edit action = Edit::none;
        bool right = false, copy = false, dragged = false, stretch = false;
    };
    struct WaveCache {
        std::weak_ptr<const std::vector<float>> pcm, rightPCM;
        std::array<float, 256> peaks{};
    };

    static constexpr int laneHeaderWidth = 168, rulerHeight = 19, clipHeaderHeight = 18;
    static constexpr int laneRefEnd = 37, laneAlignEnd = 61, laneTuneEnd = 93, laneVersionEnd = 148;
    int laneHeight = 47;

    int defaultLaneHeight() const { return std::max(47, (gridBounds.getHeight() - rulerHeight) / 3); }

    void saveViewport() {
        if (actions.saveViewport && viewportRestoreRevision)
            actions.saveViewport(savedViewport, *viewportRestoreRevision);
    }

    void saveHorizontalViewport() {
        if (editingDetailViewport()) return;
        savedViewport.firstBeat = firstBeat;
        savedViewport.visibleBeats = visibleBeats;
        saveViewport();
    }

    auto toolButtons() -> std::array<AlignToolButton*, 6> {
        return {&pointerTool, &timeTool, &pencilTool, &sprayTool, &knifeTool, &eraserTool};
    }

    void selectTool(int next) {
        cancelGesture();
        tool = next;
        int i = 0;
        for (auto* button : toolButtons()) button->setToggleState(i++ == tool, juce::dontSendNotification);
        showStatus({});
    }

    static bool isDetail(const std::string& lane) { return lane.starts_with("detail/"); }
    static bool multiSelect(juce::ModifierKeys mods) {
        return mods.isShiftDown() || mods.isCtrlDown() || mods.isCommandDown();
    }

    void selectClip(const std::string& lane, const heaven::align::ReferenceClip& clip, bool add) {
        auto ids = add && selectedLane == lane ? selectedIds : std::vector<std::string>{};
        if (add && std::erase(ids, clip.id) != 0) {
            if (const auto* row = laneById(lane)) {
                const auto it = std::find_if(row->clips.begin(), row->clips.end(), [&](const auto& candidate) {
                    return std::find(ids.begin(), ids.end(), candidate.id) != ids.end();
                });
                if (it != row->clips.end()) setSelection(Selection{lane, it->beat, it->beat + it->beats});
                else setSelection(std::nullopt);
            }
        } else {
            ids.push_back(clip.id);
            setSelection(Selection{lane, clip.beat, clip.beat + clip.beats});
            seedLane = lane;
            seedClip = clip.id;
        }
        if (!isDetail(lane)) {
            selectedLane = lane;
            selectedIds = std::move(ids);
        }
    }

    void openDetail(const std::string& lane, const heaven::align::ReferenceClip& clip) {
        if (detailClip == clip.id && detailLane == lane) return;
        detailLane = lane;
        detailClip = clip.id;
        detailFirstBeat = 0.0;
        detailVisibleBeats = std::max(2.0, clip.beats);
    }

    juce::Rectangle<int> rowBounds(const ReferenceViewLane& lane) const {
        if (isDetail(lane.id)) return detailBounds().withTrimmedTop(rulerHeight);
        return laneBounds(int(&lane - state.lanes.data()));
    }

    std::array<juce::Rectangle<int>, 2> fadeHeads(const heaven::align::ReferenceClip& clip,
        const heaven::align::ReferenceFadeEnvelope& shape, juce::Rectangle<int> row, bool right) const {
        const auto start = beatX(clip.beat), end = beatX(clip.beat + clip.beats);
        const auto width = end - start;
        if (width < 28) return {};
        const auto fade = right ? shape.end - shape.outStart : shape.inEnd - shape.start;
        const auto explicitWidth = right ? clip.fadeOut : clip.fadeIn;
        const auto inset = std::clamp(explicitWidth >= 0.0 ? beatX(clip.beat + fade) - start : 0, 8, width / 2 - 6);
        const auto x = right ? end - inset : start + inset;
        return {juce::Rectangle<int>(x - 5, row.getBottom() - 17, 10, 10),
            fade > 0.0 ? juce::Rectangle<int>(x - 5, row.getBottom() - 27, 10, 10) : juce::Rectangle<int>{}};
    }

    Hit hitAt(const ReferenceViewLane& lane, juce::Point<int> point, juce::ModifierKeys mods) const {
        if (point.x < gridBounds.getX() + laneHeaderWidth) return {};
        const auto beat = atX(point.x);
        const auto* clip = clipAt(lane, beat);
        if (!clip && tool == 0) {
            for (const auto& candidate : lane.clips) {
                if (std::abs(point.x - beatX(candidate.beat)) <= 2
                    || std::abs(point.x - beatX(candidate.beat + candidate.beats)) <= 2) {
                    clip = &candidate;
                    break;
                }
            }
        }
        if (tool == 1) return {Edit::time, clip};
        if (tool >= 2) {
            constexpr Edit edits[]{Edit::pencil, Edit::spray, Edit::knife, Edit::eraser};
            return {lane.editable ? edits[tool - 2] : Edit::none, clip};
        }
        if (!clip) return {Edit::time};
        const auto row = rowBounds(lane);
        const auto left = point.x - beatX(clip->beat), rightDistance = beatX(clip->beat + clip->beats) - point.x;
        const auto right = rightDistance < left;
        const auto distance = std::min(left, rightDistance);
        const auto header = point.y < row.getY() + clipHeaderHeight + 2;
        if (lane.editable && (distance < 3 || (distance <= 8 && (header || mods.isAltDown()))))
            return {Edit::edge, clip, right};
        if (mods.isAltDown() && actions.renderClip) return {Edit::exportWav, clip};
        if (header) return {Edit::move, clip};
        if (lane.editable) {
            const auto shapes = heaven::align::referenceFadeEnvelopes(lane.clips);
            const auto& shape = shapes[size_t(clip - lane.clips.data())];
            const auto heads = fadeHeads(*clip, shape, row, right);
            for (size_t i = 0; i < heads.size(); ++i)
                if (heads[i].contains(point)) return {i == 0 ? Edit::fadeWidth : Edit::fadeCurve, clip, right,
                    right ? shape.end - shape.outStart : shape.inEnd - shape.start,
                    right ? shape.outCurve : shape.inCurve};
            if (distance <= 8) return {Edit::edge, clip, right};
        }
        return {Edit::time, clip};
    }

    void updateCursor(Edit edit, juce::ModifierKeys mods, bool dragging, bool right = false) {
        using Cursor = juce::MouseCursor;
        switch (edit) {
            case Edit::move: setMouseCursor(mods.isCtrlDown() || mods.isCommandDown() ? Cursor::CopyingCursor
                : dragging ? Cursor::DraggingHandCursor : Cursor::PointingHandCursor); break;
            case Edit::exportWav: setMouseCursor(Cursor::CopyingCursor); break;
            case Edit::edge: setMouseCursor(mods.isAltDown() ? Cursor::LeftRightResizeCursor
                : right ? Cursor::RightEdgeResizeCursor : Cursor::LeftEdgeResizeCursor); break;
            case Edit::fadeWidth: setMouseCursor(Cursor::LeftRightResizeCursor); break;
            case Edit::fadeCurve: setMouseCursor(Cursor::UpDownResizeCursor); break;
            case Edit::time: setMouseCursor(Cursor::IBeamCursor); break;
            case Edit::pencil: case Edit::spray: case Edit::knife: case Edit::eraser:
                setMouseCursor(Cursor::CrosshairCursor); break;
            default: setMouseCursor(Cursor::NormalCursor); break;
        }
    }

    void updateGesture(const juce::MouseEvent& e) {
        auto& edit = *gesture;
        ViewportScope viewport(*this, editingDetailViewport() != isDetail(edit.lane));
        pointer = e.getPosition();
        pointerMods = e.mods;
        const auto raw = atX(e.x);
        const auto position = [&](double value) { return e.mods.isShiftDown() ? std::max(0.0, value) : snap(value); };
        const auto& clip = edit.clip;
        previewClip.reset();
        previewRange.reset();
        hoverLane.clear();
        edit.copy = e.mods.isCtrlDown() || e.mods.isCommandDown();
        edit.stretch = e.mods.isAltDown();
        if (edit.action == Edit::move && edit.dragged) {
            const auto* lane = laneAt(e.getPosition());
            const auto* source = laneById(edit.lane);
            if (lane && lane->editable && isDetail(lane->id) == isDetail(edit.lane)
                && (edit.copy || (source && source->editable))) {
                hoverLane = lane->id;
                previewClip = clip;
                previewClip->beat = position(clip.beat + raw - edit.rawStart);
            }
        } else if (edit.action == Edit::edge && edit.dragged) {
            const auto end = clip.beat + clip.beats;
            const auto edge = position((edit.right ? end : clip.beat) + raw - edit.rawStart);
            constexpr double minimum = 0.001;
            const auto first = edit.right ? clip.beat : std::min(edge, std::max(0.0, end - minimum));
            const auto last = edit.right ? std::max(edge, clip.beat + minimum) : end;
            auto next = edit.stretch ? heaven::align::stretchReferenceClip(clip, first, last)
                : heaven::align::resizeReferenceClip(clip, first, last);
            if (heaven::align::validReferenceClip(next)) {
                const auto* lane = laneById(edit.lane);
                const auto collides = lane && std::any_of(lane->clips.begin(), lane->clips.end(), [&](const auto& other) {
                    return other.id != next.id && next.beat < other.beat + other.beats && other.beat < next.beat + next.beats;
                });
                if (!collides) { previewClip = std::move(next); hoverLane = edit.lane; }
            }
        } else if ((edit.action == Edit::fadeWidth || edit.action == Edit::fadeCurve) && edit.dragged) {
            previewClip = clip;
            auto& width = edit.right ? previewClip->fadeOut : previewClip->fadeIn;
            auto& curve = edit.right ? previewClip->curveOut : previewClip->curveIn;
            width = edit.action == Edit::fadeWidth
                ? std::clamp(edit.fadeWidth + (raw - edit.rawStart) * (edit.right ? -1 : 1), 0.0, clip.beats * 0.5)
                : width;
            curve = edit.action == Edit::fadeCurve
                ? std::clamp(edit.curve + (edit.y - e.y) * (edit.right ? -0.01 : 0.01), -1.0, 1.0)
                : edit.curve;
            hoverLane = edit.lane;
        } else if (edit.action != Edit::move && edit.action != Edit::edge
            && edit.action != Edit::fadeCurve && edit.action != Edit::fadeWidth) {
            const auto start = position(edit.rawStart), finish = position(raw);
            const auto first = std::min(start, finish);
            auto last = std::max(start, finish);
            if (last == first && edit.action == Edit::pencil) last += gridStep();
            if (last == first && edit.action == Edit::spray) {
                const auto* seed = laneById(edit.seedLane);
                if (seed) {
                    for (const auto& candidate : seed->clips)
                        if (candidate.id == edit.seedClip) { last += candidate.beats; break; }
                }
                if (last == first && isDetail(edit.lane)) last += gridStep();
            }
            previewRange = Selection{edit.lane, first, last};
        }
        updateCursor(edit.action, e.mods, edit.dragged, edit.right);
        repaint();
    }

    void cutRange(const std::string& lane, const Selection& range, bool dragged) {
        std::vector<double> cuts{range.first};
        ViewportScope viewport(*this, isDetail(lane));
        const auto step = gridStep();
        if (dragged) {
            if (range.last > range.first + 4096 * step) {
                showStatus("The knife range exceeds 4096 grid cuts");
                return;
            }
            for (auto beat = range.first + step; beat <= range.last + 1e-8; beat += step) cuts.push_back(beat);
        }
        if (actions.splitMany) actions.splitMany(lane, cuts);
        else if (actions.split && cuts.size() == 1) actions.split(lane, cuts.front());
    }

    void armExport(const std::string& lane, const heaven::align::ReferenceClip& clip) {
        exportArmed = true;
        exportFile = juce::File{};
        const auto request = ++exportRequest;
        showStatus("Preparing WAV...");
        const SafePointer<AlignReferenceView> self(this);
        actions.renderClip(lane, clip.id, [self, request](juce::File file) {
            auto done = [self, request, file = std::move(file)] {
                if (!self || !self->exportArmed || self->exportRequest != request) return;
                self->exportFile = file;
                self->showStatus(file == juce::File{} ? "Could not render the clip" : "Drag the WAV to a DAW track");
                self->tryExportDrag();
            };
            if (juce::MessageManager::getInstance()->isThisTheMessageThread()) done();
            else juce::MessageManager::callAsync(std::move(done));
        });
    }

    void tryExportDrag() {
        if (!exportArmed || exportFile == juce::File{} || !juce::ModifierKeys::getCurrentModifiersRealtime().isLeftButtonDown()
            || getScreenBounds().contains(juce::Desktop::getMousePosition())) return;
        exportArmed = false;
        juce::DragAndDropContainer::performExternalDragDropOfFiles({exportFile.getFullPathName()}, false, this);
    }

    void cancelGesture() {
        const bool exporting = exportArmed;
        exportArmed = false;
        gesture.reset();
        previewClip.reset();
        previewRange.reset();
        hoverLane.clear();
        if (exporting) status.clear();
        repaint();
    }

    static std::optional<size_t> auditionVoice(const std::string& lane) {
        if (lane == "local") return 0;
        if (lane.size() == 6 && lane.starts_with("voice") && lane.back() >= '2' && lane.back() <= '8')
            return size_t(lane.back() - '1');
        return std::nullopt;
    }

    void refreshAuditionButton() {
        auditionButton.setEnabled(monitorOn() && actions.audition && selectedClip()
            && auditionVoice(isDetail(selection->lane) ? detailLane : selection->lane));
        auditionButton.setButtonText(auditionedLane.empty() || laneAudition ? "Play" : "Stop");
    }

    void stopAudition() {
        if (auditionedLane.empty()) return;
        auditionedLane.clear();
        laneAudition = false;
        if (actions.stopAudition) actions.stopAudition();
        refreshAuditionButton();
        repaint();
    }

    void audition(const std::string& lane, double first, double last, bool wholeLane = false) {
        if (!monitorOn()) { showStatus("Turn on Monitor to audition."); return; }
        const auto slot = auditionVoice(lane);
        if (!slot || !(last > first) || !actions.audition) return;
        const bool same = auditionedLane == lane && laneAudition == wholeLane;
        stopAudition();
        if (same) return;
        auditionedLane = lane;
        laneAudition = wholeLane;
        actions.audition(*slot, first, last);
        refreshAuditionButton();
        repaint();
    }

    void handleLaneHeader(const ReferenceViewLane& lane, juce::Point<int> point) {
        if (isDetail(lane.id)) {
            stopAudition();
            detailLane.clear();
            detailClip.clear();
            setSelection(arrangerSelection);
        } else {
            const auto x = point.x - gridBounds.getX();
            const auto y = point.y - rowBounds(lane).getY();
            const auto id = lane.id;
            if (voiceLane(lane) && y >= 21 && y < 43) {
                if (x >= laneVersionEnd) {
                    if (!lane.clips.empty()) audition(id, lane.clips.front().beat,
                        lane.clips.back().beat + lane.clips.back().beats, true);
                    return;
                }
                stopAudition();
                if (x < laneRefEnd && actions.setVoiceReference) actions.setVoiceReference(id);
                else if (x < laneAlignEnd && !lane.reference && !lane.aligning && actions.alignLane)
                    actions.alignLane(id, renderCompleted(false));
                else if (x >= laneAlignEnd && x < laneTuneEnd && !lane.reference && !lane.aligning && state.tuneAvailable && actions.tuneLane)
                    actions.tuneLane(id, renderCompleted(true));
                else if (x >= laneTuneEnd && lane.hasAligned && actions.useLaneAligned) {
                    if (!actions.useLaneAligned(id, !playbackVersions(lane.clips).processed))
                        showStatus("Could not change lane version");
                }
            } else if (actions.selectReferenceLane) actions.selectReferenceLane(id);
        }
        refresh();
    }

    bool monitorOn() const { return actions.monitorEnabled && actions.monitorEnabled(); }

    std::function<void(juce::String)> renderCompleted(bool tuning) {
        const SafePointer<AlignReferenceView> self(this);
        return [self, tuning](juce::String error) {
            auto done = [self, tuning, error] {
                if (!self) return;
                self->refresh();
                self->showStatus(error.isEmpty() ? (tuning ? "Tune complete" : "Alignment complete") : error);
            };
            if (juce::MessageManager::getInstance()->isThisTheMessageThread()) done();
            else juce::MessageManager::callAsync(std::move(done));
        };
    }

    void renderSelectedClip(bool tuning) {
        const auto* clip = selectedClip();
        const auto& render = tuning ? actions.tuneClip : actions.alignClip;
        if (!clip || !selection || !render || (tuning && !state.tuneAvailable)) return;
        alignClipButton.setEnabled(false);
        tuneClipButton.setEnabled(false);
        showStatus(tuning ? "Tuning selected audio..." : "Aligning selected audio...");
        render(selection->lane, clip->id, renderCompleted(tuning));
        refresh();
    }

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
            self->saveHorizontalViewport();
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

    static const char* versionLabel(const ReferencePlaybackVersions& version) {
        return version.processed ? (version.original ? "Mixed" : "Processed") : "Original";
    }

    void refreshVersionToggle(const heaven::align::ReferenceClip* clip) {
        alignedToggle.setEnabled(clip && actions.useAligned && heaven::align::hasAlignedReference(*clip));
        alignedToggle.setButtonText(clip ? versionLabel(playbackVersions(*clip)) : "Original");
    }

    void setSelection(std::optional<Selection> next) {
        selection = std::move(next);
        if (!selection || !isDetail(selection->lane)) {
            arrangerSelection = selection;
            selectedLane.clear();
            selectedIds.clear();
        }
        const auto* lane = selection ? laneById(selection->lane) : nullptr;
        erase.setEnabled(lane && lane->editable && selection->last > selection->first);
        split.setEnabled(lane && lane->editable);
        const auto* clip = selectedClip();
        alignClipButton.setEnabled(clip && actions.alignClip);
        refreshVersionToggle(clip);
        refreshAuditionButton();
        repaint();
    }

    const heaven::align::ReferenceClip* selectedClip() const {
        if (!selection) return nullptr;
        const auto* lane = laneById(selection->lane);
        if (!lane) return nullptr;
        const auto it = std::find_if(lane->clips.begin(), lane->clips.end(), [this](const auto& clip) {
            return std::abs(clip.beat - selection->first) < 1e-8 && std::abs(clip.beat + clip.beats - selection->last) < 1e-8;
        });
        return it == lane->clips.end() ? nullptr : &*it;
    }

    const ReferenceViewLane* laneById(const std::string& id) const {
        const auto it = std::find_if(state.lanes.begin(), state.lanes.end(), [&](const auto& lane) { return lane.id == id; });
        return it == state.lanes.end() ? nullptr : &*it;
    }

    juce::Rectangle<int> detailBounds() const {
        if (detailLane.empty()) return {};
        const int height = std::min(120, std::max(65, gridBounds.getHeight() / 3));
        return gridBounds.withTop(gridBounds.getBottom() - height);
    }

    int arrangerBottom() const { return detailLane.empty() ? gridBounds.getBottom() : detailBounds().getY(); }

    const ReferenceViewLane* laneAt(juce::Point<int> point) const {
        const auto detail = detailBounds();
        if (!detail.isEmpty() && detail.withTrimmedTop(rulerHeight).contains(point)
            && !state.lanes.empty() && state.lanes.back().id.rfind("detail/", 0) == 0) return &state.lanes.back();
        if (point.y >= arrangerBottom()) return nullptr;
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

    bool editingDetailViewport() const { return detailViewportActive; }

    double gridStep() const {
        return heaven::align::referenceGridStep(std::max(1, gridBounds.getWidth() - laneHeaderWidth) / visibleBeats,
            editingDetailViewport() ? 1.0 : state.beatUnit, editingDetailViewport() ? 4 : state.beatsPerBar);
    }

    double gridAnchor() const {
        return editingDetailViewport() ? 0.0 : state.barStartBeat - double(state.barNumber) * state.beatUnit * state.beatsPerBar;
    }

    double snap(double beat) const {
        const auto step = gridStep();
        const auto anchor = gridAnchor();
        return std::max(0.0, anchor + std::round((beat - anchor) / step) * step);
    }

    void fitTimeline() {
        double high = std::max(16.0, state.playheadBeat);
        for (const auto& lane : state.lanes)
            if (!isDetail(lane.id))
                for (const auto& clip : lane.clips) high = std::max(high, clip.beat + clip.beats);
        firstBeat = 0.0;
        visibleBeats = std::ceil((high + 1.0) / 4.0) * 4.0;
        repaint();
    }

    void zoom(double factor, double at) {
        const double old = visibleBeats;
        visibleBeats = std::clamp(old * factor, 0.25, 65536.0);
        firstBeat = std::max(0.0, firstBeat + (old - visibleBeats) * at);
        saveHorizontalViewport();
        repaint();
    }

    const auto& peaksFor(const heaven::align::ReferenceClip& clip) {
        auto& entry = waves[clip.samples.get()];
        if (entry.pcm.lock() != clip.samples || entry.rightPCM.lock() != clip.rightSamples) {
            entry.pcm = clip.samples;
            entry.rightPCM = clip.rightSamples;
            const auto& samples = *clip.samples;
            for (size_t i = 0; i < entry.peaks.size(); ++i) {
                const auto start = i * samples.size() / entry.peaks.size();
                const auto end = (i + 1) * samples.size() / entry.peaks.size();
                float peak = 0.0f;
                for (auto j = start; j < end; j += std::max<size_t>(1, (end - start) / 128)) {
                    peak = std::max(peak, std::abs(samples[j]));
                    if (clip.rightSamples) peak = std::max(peak, std::abs((*clip.rightSamples)[j]));
                }
                entry.peaks[i] = std::clamp(peak, 0.0f, 1.0f);
            }
        }
        return entry.peaks;
    }

    void paintRuler(juce::Graphics& g, const ThemePalette& p, juce::Rectangle<int> ruler) const {
        if (ruler.getWidth() <= 0) return;
        const auto beatUnit = editingDetailViewport() ? 1.0 : state.beatUnit;
        const auto beatsPerBar = editingDetailViewport() ? 4 : state.beatsPerBar;
        const auto anchor = gridAnchor(), step = gridStep();
        const auto pixelsPerBeat = ruler.getWidth() / visibleBeats;
        const auto barSpacing = pixelsPerBeat * beatUnit * beatsPerBar;
        const auto labelStride = std::max<int64_t>(1, int64_t(std::pow(2.0, std::ceil(std::log2(std::max(1.0, 43.0 / barSpacing))))));
        const auto bottom = editingDetailViewport() ? detailBounds().getBottom() : arrangerBottom();
        g.setFont(themeFont(*this, 10.0f));
        for (auto beat = anchor + std::ceil((firstBeat - anchor) / step) * step;
             beat < firstBeat + visibleBeats; beat += step) {
            const auto x = beatX(beat);
            const auto count = (beat - anchor) / beatUnit;
            const auto offset = std::llround(count);
            const bool wholeBeat = std::abs(count - double(offset)) < 1e-8;
            const auto beatInBar = (offset % beatsPerBar + beatsPerBar) % beatsPerBar;
            const bool barStart = wholeBeat && beatInBar == 0;
            g.setColour(p.border.withAlpha(barStart ? 1.0f : wholeBeat ? 0.62f : 0.30f));
            g.drawVerticalLine(x, float(ruler.getY() + (wholeBeat ? 0 : rulerHeight - 4)), float(bottom));
            if (!wholeBeat || (!barStart && pixelsPerBeat * beatUnit < 43.0)
                || (barStart && (offset / beatsPerBar) % labelStride != 0)) continue;
            const auto bar = (offset - beatInBar) / beatsPerBar + 1;
            const auto label = barStart ? juce::String(int64_t(bar))
                : juce::String(int64_t(bar)) + "." + juce::String(int(beatInBar + 1));
            g.setColour(p.muted);
            g.drawText(label, x + 3, ruler.getY(), 40, rulerHeight, juce::Justification::centredLeft);
        }
        if (pointer && ruler.contains(*pointer)) {
            const auto x = beatX(pointerMods.isShiftDown() ? atX(pointer->x) : snap(atX(pointer->x)));
            g.setColour(p.accent.withAlpha(0.7f));
            g.drawVerticalLine(x, float(ruler.getY()), float(bottom));
        }
    }

    static bool voiceLane(const ReferenceViewLane& lane) {
        return lane.id == "local" || (lane.id.size() == 6 && lane.id.starts_with("voice"));
    }

    void paintLaneHeader(juce::Graphics& g, const ThemePalette& p, juce::Rectangle<int> head, const ReferenceViewLane& lane) {
        const bool active = state.activeLane == lane.id;
        g.setColour(active ? p.accent.withAlpha(0.18f) : p.panel);
        g.fillRect(head);
        g.setColour(lane.reference || active ? p.accent : p.text);
        g.setFont(themeFont(*this, 12.0f, juce::Font::bold));
        g.drawFittedText(lane.name, head.withHeight(21).reduced(5, 0), juce::Justification::centredLeft, 1);
        if (isDetail(lane.id))
            g.drawText("x", head.withHeight(21).removeFromRight(18), juce::Justification::centred);
        auto controls = head.withTrimmedTop(21).withHeight(22).reduced(2, 1);
        g.setFont(themeFont(*this, 10.0f, juce::Font::bold));
        const auto button = [&](int width, const juce::String& name, bool enabled, bool on) {
            const auto box = controls.removeFromLeft(width).reduced(2, 0);
            g.setColour(on ? p.accent.withAlpha(0.24f) : p.inset);
            g.fillRoundedRectangle(box.toFloat(), 3.f);
            g.setColour(on ? p.accent : enabled ? p.text : p.muted);
            g.drawFittedText(name, box, juce::Justification::centred, 1);
        };
        if (voiceLane(lane)) {
            button(35, "REF", true, lane.reference);
            const auto icon = controls.removeFromLeft(24).reduced(2, 0);
            if (!lane.reference) {
                g.setColour(p.inset);
                g.fillRoundedRectangle(icon.toFloat(), 3.f);
                g.setColour(lane.aligning ? p.accent : p.text);
                const auto x = float(icon.getCentreX()), y = float(icon.getCentreY());
                if (lane.aligning) g.drawText("...", icon, juce::Justification::centred);
                else {
                    g.drawVerticalLine(int(x), y - 6, y + 6);
                    g.drawArrow({x - 7, y - 3, x - 1, y - 3}, 1.2f, 3.2f, 4.f);
                    g.drawArrow({x + 7, y + 3, x + 1, y + 3}, 1.2f, 3.2f, 4.f);
                }
            }
            button(32, "Tune", state.tuneAvailable && !lane.reference && !lane.aligning, false);
            const auto version = playbackVersions(lane.clips);
            button(55, versionLabel(version), lane.hasAligned, version.processed);
            const auto play = controls.removeFromLeft(20).reduced(1, 0);
            const bool playing = laneAudition && auditionedLane == lane.id;
            g.setColour(p.inset);
            g.fillRoundedRectangle(play.toFloat(), 3.f);
            g.setColour(lane.clips.empty() || !monitorOn() ? p.muted : playing ? p.accent : p.text);
            const auto playX = float(play.getCentreX()), playY = float(play.getCentreY());
            if (playing) g.fillRect(playX - 3.f, playY - 3.f, 6.f, 6.f);
            else {
                juce::Path triangle;
                triangle.addTriangle(playX - 3.f, playY - 4.f, playX + 4.f, playY, playX - 3.f, playY + 4.f);
                g.fillPath(triangle);
            }
            if (lane.alignmentMessage.isNotEmpty() && head.getHeight() >= 63) {
                g.setColour(p.muted);
                g.drawFittedText(lane.alignmentMessage, head.withTrimmedTop(44).reduced(4, 0), juce::Justification::centredLeft, 2);
            }
        } else if (!lane.editable) {
            g.setColour(p.muted);
            g.drawText("Read only", controls.withTrimmedLeft(4), juce::Justification::centredLeft);
        }
    }

    static juce::String clipBadge(const heaven::align::ReferenceClip& clip, bool compact) {
        const bool tuned = heaven::align::hasTunedAlignment(clip);
        const bool aligned = heaven::align::hasTimingAlignment(clip);
        if (compact) return tuned && aligned ? "T/A" : tuned ? "T" : aligned ? "A" : "";
        return tuned && aligned ? "Tuned / Aligned" : tuned ? "Tuned" : aligned ? "Aligned" : "";
    }

    void paintClip(juce::Graphics& g, const ThemePalette& p, juce::Rectangle<int> row,
                   const ReferenceViewLane& lane, const heaven::align::ReferenceClip& clip, bool highlight) {
        if (clip.beat + clip.beats <= firstBeat || clip.beat >= firstBeat + visibleBeats) return;
        const auto left = beatX(std::max(firstBeat, clip.beat));
        const auto right = beatX(std::min(firstBeat + visibleBeats, clip.beat + clip.beats));
        auto area = juce::Rectangle<int>::leftTopRightBottom(left, row.getY() + 2, std::max(left + 1, right), row.getBottom() - 3);
        if (area.isEmpty()) return;
        const auto ink = highlight ? p.accent : lane.editable ? p.secondary : p.muted;
        g.setColour(ink.withAlpha(0.24f));
        g.fillRect(area);
        g.setColour(ink);
        g.drawRect(area);
        const auto header = area.removeFromTop(clipHeaderHeight);
        g.setColour(ink.withAlpha(highlight ? 0.9f : 0.67f));
        g.fillRect(header);
        const auto notch = [&](int x, int sign) {
            if (x < header.getX() || x > header.getRight() || header.getWidth() < 15) return;
            juce::Path shape;
            const auto y = float(header.getBottom());
            shape.startNewSubPath(float(x), y - 6.f);
            shape.lineTo(float(x + sign * 6), y);
            shape.lineTo(float(x), y);
            shape.closeSubPath();
            g.setColour(p.inset);
            g.fillPath(shape);
        };
        notch(beatX(clip.beat), 1);
        notch(beatX(clip.beat + clip.beats), -1);
        const auto font = themeFont(*this, 10.f, juce::Font::bold);
        auto badgeArea = header.reduced(8, 0).withTrimmedBottom(3);
        auto badge = clipBadge(clip, false);
        if (juce::GlyphArrangement::getStringWidthInt(font, badge) > badgeArea.getWidth()) {
            badge = clipBadge(clip, true);
            if (juce::GlyphArrangement::getStringWidthInt(font, badge) > badgeArea.getWidth())
                badgeArea = header.reduced(1, 0).withTrimmedBottom(6);
        }
        const auto badgeWidth = juce::GlyphArrangement::getStringWidthInt(font, badge);
        if (header.getWidth() > 26 && (badge.isEmpty() || badgeArea.getWidth() - badgeWidth >= 14)) {
            const auto x = float(badge.isEmpty() ? header.getCentreX() : badgeArea.getX() + 5);
            const auto y = float(header.getCentreY());
            g.setColour(ink.contrasting(0.65f));
            for (float dy : {-2.f, 2.f}) g.drawLine(x - 5.f, y + dy, x + 5.f, y + dy, 1.f);
        }
        if (badge.isNotEmpty() && badgeWidth <= badgeArea.getWidth()) {
            g.setColour(ink.contrasting(0.75f).withMultipliedAlpha(playbackVersions(clip).processed ? 1.f : .65f));
            g.setFont(font);
            g.drawText(badge, badgeArea, juce::Justification::centredRight);
        }
        g.setColour(ink.withAlpha(clip.muted ? 0.37f : 0.88f));
        const auto drawWave = [&](const heaven::align::ReferenceClip& event, double start) {
            const auto& audible = event.useAligned && event.aligned ? *event.aligned : event;
            if (!audible.samples || audible.samples->empty()) return;
            const auto& peaks = peaksFor(audible);
            const int begin = std::max(area.getX() + 1, beatX(start));
            const int end = std::min(area.getRight() - 1, beatX(start + event.beats));
            for (int column = begin; column < end; ++column) {
                const auto sample = heaven::align::sourceSecondsAt(audible, atX(column) - start) * audible.sampleRate;
                const auto bin = size_t(std::clamp(sample * double(peaks.size()) / double(audible.samples->size()), 0.0, double(peaks.size() - 1)));
                const auto y = float(area.getCentreY());
                const auto h = peaks[bin] * float(area.getHeight() - 2) * 0.5f;
                g.drawVerticalLine(column, y - h, y + h);
            }
        };
        if (clip.container && !(clip.useAligned && clip.aligned)) {
            for (const auto& event : clip.events) drawWave(event, clip.beat + event.beat);
        } else drawWave(clip, clip.beat);
    }

    void paintFade(juce::Graphics& g, const ThemePalette& p, juce::Rectangle<int> row,
                   double start, double end, double curve, bool outgoing, bool cross) const {
        if (!(end > start) || end < firstBeat || start > firstBeat + visibleBeats) return;
        const int from = beatX(std::max(start, firstBeat)), to = beatX(std::min(end, firstBeat + visibleBeats));
        const auto y = float(row.getY() + clipHeaderHeight + 3);
        const auto height = float(row.getBottom() - 4) - y;
        g.setColour(p.accent.withAlpha(cross ? 0.24f : 0.13f));
        g.fillRect(float(from), y, float(std::max(1, to - from)), height);
        juce::Path line;
        for (int x = from; x <= to; ++x) {
            const auto t = std::clamp((atX(x) - start) / (end - start), 0.0, 1.0);
            const auto gain = heaven::align::bendReferenceFade(t, curve);
            const auto point = y + float(outgoing ? gain : 1.0 - gain) * height;
            if (x == from) line.startNewSubPath(float(x), point);
            else line.lineTo(float(x), point);
        }
        g.setColour(p.accent.withAlpha(0.8f));
        g.strokePath(line, juce::PathStrokeType(1.f));
    }

    void paintLane(juce::Graphics& g, const ThemePalette& p, juce::Rectangle<int> row, const ReferenceViewLane& lane) {
        const auto head = row.removeFromLeft(laneHeaderWidth);
        paintLaneHeader(g, p, head, lane);
        juce::Graphics::ScopedSaveState save(g);
        g.reduceClipRegion(row.withBottom(std::min(row.getBottom(), isDetail(lane.id) ? detailBounds().getBottom() : arrangerBottom())));
        const auto selected = selection && selection->lane == lane.id ? &*selection
            : arrangerSelection && arrangerSelection->lane == lane.id ? &*arrangerSelection : nullptr;
        const auto previewing = gesture && previewClip && hoverLane == lane.id;
        const auto fading = previewing && (gesture->action == Edit::fadeWidth || gesture->action == Edit::fadeCurve);
        auto fades = heaven::align::referenceFadeEnvelopes(lane.clips);
        if (fading) {
            auto lanePreview = lane.clips;
            const auto it = std::find_if(lanePreview.begin(), lanePreview.end(), [&](const auto& clip) { return clip.id == previewClip->id; });
            if (it != lanePreview.end()) {
                const auto right = gesture->right;
                *it = *previewClip;
                const auto width = right ? it->fadeOut : it->fadeIn;
                const auto curve = right ? it->curveOut : it->curveIn;
                const auto neighbor = right ? std::next(it) : it == lanePreview.begin() ? lanePreview.end() : std::prev(it);
                if (neighbor != lanePreview.end()) {
                    const auto gap = right ? neighbor->beat - it->beat - it->beats : it->beat - neighbor->beat - neighbor->beats;
                    if (gap <= 0.1) {
                        (right ? neighbor->fadeIn : neighbor->fadeOut) = width;
                        (right ? neighbor->curveIn : neighbor->curveOut) = curve;
                    }
                }
                fades = heaven::align::referenceFadeEnvelopes(lanePreview);
            }
        }
        for (size_t i = 0; i < lane.clips.size(); ++i) {
            const auto& clip = lane.clips[i];
            const bool moving = gesture && previewClip && gesture->lane == lane.id && gesture->clip.id == clip.id
                && ((gesture->action == Edit::move && !gesture->copy) || gesture->action == Edit::edge);
            if (moving) continue;
            const bool highlighted = (selectedLane == lane.id && std::find(selectedIds.begin(), selectedIds.end(), clip.id) != selectedIds.end())
                || (selected && selected->first == clip.beat && selected->last == clip.beat + clip.beats);
            paintClip(g, p, row, lane, clip, highlighted);
        }
        for (size_t i = 0; i < lane.clips.size(); ++i) {
            const auto& clip = lane.clips[i];
            if (gesture && previewClip && gesture->lane == lane.id && gesture->clip.id == clip.id
                && ((gesture->action == Edit::move && !gesture->copy) || gesture->action == Edit::edge)) continue;
            const auto& shape = fades[i];
            const bool crossIn = i > 0 && shape.start == fades[i - 1].outStart && shape.inEnd == fades[i - 1].end;
            const bool crossOut = i + 1 < fades.size() && shape.outStart == fades[i + 1].start && shape.end == fades[i + 1].inEnd;
            paintFade(g, p, row, shape.start, shape.inEnd, shape.inCurve, false, crossIn);
            paintFade(g, p, row, shape.outStart, shape.end, shape.outCurve, true, crossOut);
            if (lane.editable && !clip.muted) {
                const auto& controlClip = fading && clip.id == previewClip->id ? *previewClip : clip;
                for (const bool right : {false, true}) {
                    const auto heads = fadeHeads(controlClip, shape, row, right);
                    for (size_t j = 0; j < heads.size(); ++j) {
                        const auto box = heads[j];
                        if (box.isEmpty() || box.getRight() < row.getX() || box.getX() > row.getRight()) continue;
                        const float x = float(box.getCentreX()), y = float(box.getCentreY());
                        g.setColour(p.accent.withAlpha(0.5f));
                        g.fillRoundedRectangle(box.reduced(1).toFloat(), 2.f);
                        g.setColour(p.accent.contrasting(0.85f).withAlpha(0.5f));
                        if (j == 0) g.drawLine(x - 2.f, y, x + 2.f, y, 1.2f);
                        else {
                            g.drawLine(x - 2.f, y - 2.f, x + 2.f, y + 2.f, 1.2f);
                            g.drawLine(x - 2.f, y + 2.f, x + 2.f, y - 2.f, 1.2f);
                        }
                    }
                }
            }
        }
        if (previewing && !fading) paintClip(g, p, row, lane, *previewClip, true);
        const auto* range = previewRange && previewRange->lane == lane.id ? &*previewRange : selected;
        const bool clipSelected = range && range == selected && std::any_of(lane.clips.begin(), lane.clips.end(), [&](const auto& clip) {
            return range->first == clip.beat && range->last == clip.beat + clip.beats;
        });
        if (range && !clipSelected && range->last >= firstBeat && range->first <= firstBeat + visibleBeats) {
            const int x = beatX(std::max(firstBeat, range->first));
            const int right = beatX(std::min(firstBeat + visibleBeats, range->last));
            g.setColour(p.accent.withAlpha(0.27f));
            if (gesture && previewRange && range == &*previewRange && gesture->action == Edit::knife) {
                const auto step = gridStep();
                for (auto beat = range->first; beat <= range->last + 1e-8 && beat - range->first < step * 4096; beat += step)
                    g.drawVerticalLine(beatX(beat), float(row.getY()), float(row.getBottom()));
            } else g.fillRect(x, row.getY(), std::max(1, right - x), row.getHeight());
        }
        const auto indicator = filePointer ? filePointer : pointer;
        if (!gesture && indicator && row.contains(*indicator)) {
            const auto hit = hitAt(lane, *indicator, pointerMods);
            const auto x = beatX(!filePointer && pointerMods.isShiftDown() ? atX(indicator->x) : snap(atX(indicator->x)));
            if (filePointer || tool > 0) {
                if (hit.action == Edit::pencil || hit.action == Edit::spray || hit.action == Edit::eraser) {
                    auto start = x;
                    auto end = beatX(atX(x) + gridStep());
                    if (hit.action == Edit::eraser && hit.clip) {
                        start = beatX(hit.clip->beat);
                        end = beatX(hit.clip->beat + hit.clip->beats);
                    } else if (hit.action == Edit::spray) {
                        if (isDetail(lane.id) && hit.clip) end = beatX(atX(x) + hit.clip->beats);
                        else if (const auto* seed = laneById(seedLane))
                            for (const auto& clip : seed->clips)
                                if (clip.id == seedClip) { end = beatX(atX(x) + clip.beats); break; }
                    }
                    g.setColour(p.accent.withAlpha(0.18f));
                    g.fillRect(start, row.getY(), std::max(1, end - start), row.getHeight());
                }
                g.setColour(p.accent.withAlpha(0.77f));
                g.drawVerticalLine(x, float(row.getY()), float(row.getBottom()));
                if (!filePointer && tool > 1)
                    AlignToolButton::drawGlyph(g, tool, juce::Rectangle<float>(float(x + 4), float(row.getY() + 2), 14.f, 14.f), p.accent);
            } else if (hit.clip && hit.action != Edit::time) {
                const auto edge = beatX(hit.right ? hit.clip->beat + hit.clip->beats : hit.clip->beat);
                g.setColour(p.accent.withAlpha(0.85f));
                if (hit.action == Edit::edge) {
                    g.drawVerticalLine(edge, float(row.getY() + 2), float(row.getBottom() - 3));
                    if (pointerMods.isAltDown()) g.drawText("Stretch", juce::Rectangle<int>(edge + 4, row.getY(), 58, 18), juce::Justification::centredLeft);
                } else if (hit.action == Edit::move || hit.action == Edit::exportWav) {
                    const auto box = juce::Rectangle<float>(float(indicator->x + 6), float(row.getY() + 3), 13.f, 13.f);
                    if (hit.action == Edit::exportWav) g.drawText("WAV", box.toNearestInt().withWidth(32), juce::Justification::centredLeft);
                    else AlignToolButton::drawGlyph(g, 0, box, p.accent);
                }
            }
        }
        g.setColour(p.border);
        g.drawHorizontalLine(row.getBottom() - 1, float(row.getX()), float(row.getRight()));
    }

    ReferenceViewCallbacks actions;
    ReferenceViewSnapshot state;
    ReferenceViewport savedViewport;
    std::optional<std::uint64_t> viewportRestoreRevision;
    std::optional<Selection> selection, arrangerSelection;
    std::optional<Gesture> gesture;
    std::unordered_map<const std::vector<float>*, WaveCache> waves;
    std::string hoverLane, seedLane, seedClip, detailLane, detailClip, selectedLane;
    std::vector<std::string> selectedIds;
    std::optional<heaven::align::ReferenceClip> previewClip;
    std::optional<Selection> previewRange;
    std::optional<juce::Point<int>> pointer, filePointer;
    juce::ModifierKeys pointerMods;
    double firstBeat = 0.0, visibleBeats = 16.0;
    double detailFirstBeat = 0.0, detailVisibleBeats = 16.0;
    int firstLane = 0, tool = 0;
    unsigned exportRequest = 0;
    bool exportArmed = false;
    juce::File exportFile;
    bool detailViewportActive = false;
    bool laneAudition = false;
    std::string auditionedLane;
    juce::Rectangle<int> gridBounds, statusBounds;
    juce::String status;
    juce::TextButton local{"Local"}, shared{"Shared"}, copyLink{"Copy link"}, join{"Join..."}, newGroup{"New group"},
        erase{"Delete"}, split{"Split"}, zoomOut{"-"}, zoomIn{"+"}, fit{"Fit"};
    AlignToolButton pointerTool{"Pointer"}, timeTool{"Time"}, pencilTool{"Pencil"}, sprayTool{"Spray"}, knifeTool{"Knife"}, eraserTool{"Erase"};
    juce::TextButton alignClipButton{"Align"}, tuneClipButton{"Tune"}, alignedToggle{"Original"}, monitor{"Monitor"}, auditionButton{"Play"};
};

} // namespace vocalstack
