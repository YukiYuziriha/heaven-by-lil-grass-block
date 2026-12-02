# The WGL drawable is a child HWND of the editor peer, not of its JUCE
# Viewport. Apply the same ancestor clip without resizing the drawable.
set(wgl_file "${juce_SOURCE_DIR}/modules/juce_opengl/native/juce_OpenGL_windows.h")
file(READ "${wgl_file}" wgl_source)

macro(replace_wgl_anchor before after)
    string(FIND "${wgl_source}" "${before}" wgl_anchor)
    if(wgl_anchor EQUAL -1)
        message(FATAL_ERROR "Pinned JUCE WGL clipping anchor changed: ${before}")
    endif()
    string(REPLACE "${before}" "${after}" wgl_source "${wgl_source}")
endmacro()

if(NOT wgl_source MATCHES "updateVocalStackAncestorClip")
replace_wgl_anchor([=[                                      private AsyncUpdater]=]
                   [=[                                      private AsyncUpdater,
                                      private ComponentListener]=])
replace_wgl_anchor([=[        cancelPendingUpdate();
        renderContext.reset();]=]
                   [=[        cancelPendingUpdate();
        disconnectClipAncestors();
        renderContext.reset();]=])
replace_wgl_anchor([=[                          SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOOWNERZORDER);]=]
                   [=[                          SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOOWNERZORDER);
            updateVocalStackAncestorClip();]=])
replace_wgl_anchor([=[        nativeWindow->setVisible (true);
    }]=]
                   [=[        updateVocalStackAncestorClip();
        nativeWindow->setVisible (true);
    }

    void disconnectClipAncestors()
    {
        for (auto& watched : clipAncestors)
            if (auto* component = watched.getComponent())
                component->removeComponentListener (this);

        clipAncestors.clear();
    }

    void watchClipAncestors()
    {
        disconnectClipAncestors();
        for (auto* component = safeComponent.getComponent(); component != nullptr; component = component->getParentComponent())
        {
            clipAncestors.emplace_back (component);
            component->addComponentListener (this);
        }
    }

    void componentMovedOrResized (Component&, bool, bool) override { updateVocalStackAncestorClip(); }

    void componentParentHierarchyChanged (Component&) override
    {
        watchClipAncestors();
        updateVocalStackAncestorClip();
    }

    void updateVocalStackAncestorClip()
    {
        if (nativeWindow == nullptr || safeComponent == nullptr)
            return;

        auto* peer = safeComponent->getPeer();
        if (peer == nullptr || GetParent (getNativeHandle()) != peer->getNativeHandle())
            return;

        const auto scaleToPixels = [this] (Rectangle<int> r)
        {
            return approximatelyEqual (nativeScaleFactor, 1.0) ? r : (r.toDouble() * nativeScaleFactor).toNearestInt();
        };
        const auto full = scaleToPixels (peer->getAreaCoveredBy (*safeComponent));
        auto visible = full;
        for (auto* ancestor = safeComponent->getParentComponent(); ancestor != nullptr; ancestor = ancestor->getParentComponent())
            visible = visible.getIntersection (scaleToPixels (peer->getAreaCoveredBy (*ancestor)));

        const auto clip = visible.isEmpty() ? Rectangle<int>{} : visible.translated (-full.getX(), -full.getY());
        const auto wanted = visible == full ? std::optional<Rectangle<int>>{} : std::optional<Rectangle<int>> { clip };
        if (wanted == appliedClip)
            return;

        auto region = wanted ? CreateRectRgn (clip.getX(), clip.getY(), clip.getRight(), clip.getBottom()) : nullptr;
        if (wanted && region == nullptr)
            return;

        if (SetWindowRgn (getNativeHandle(), region, TRUE) != 0)
            appliedClip = wanted; // Windows owns the region after a successful call.
        else if (region != nullptr)
            DeleteObject (region);
    }]=])
replace_wgl_anchor([=[            safeComponent = Component::SafePointer<Component> (&component);

            nativeScaleFactor]=]
                   [=[            safeComponent = Component::SafePointer<Component> (&component);
            appliedClip.reset();
            watchClipAncestors();

            nativeScaleFactor]=])
replace_wgl_anchor([=[    Component::SafePointer<Component> safeComponent;]=]
                   [=[    Component::SafePointer<Component> safeComponent;
    std::vector<Component::SafePointer<Component>> clipAncestors;
    std::optional<Rectangle<int>> appliedClip;]=])
file(WRITE "${wgl_file}" "${wgl_source}")
endif()

# JUCE setTransform reports (false, false). The movement watcher normally
# ignores this, even when an ancestor's transformed drawable has moved/scaled.
set(wgl_file "${juce_SOURCE_DIR}/modules/juce_opengl/opengl/juce_OpenGLContext.cpp")
file(READ "${wgl_file}" wgl_source)
if(NOT wgl_source MATCHES "VOCALSTACK_WGL_TRANSFORM")
    replace_wgl_anchor([=[    using ComponentMovementWatcher::componentMovedOrResized;

    void componentPeerChanged() override]=]
                       [=[   #if JUCE_WINDOWS
    // VOCALSTACK_WGL_TRANSFORM
    void componentMovedOrResized (Component& changed, bool moved, bool resized) override
    {
        ComponentMovementWatcher::componentMovedOrResized (changed, moved, resized);
        if (! moved && ! resized)
            componentMovedOrResized (true, true);
    }
   #endif

    using ComponentMovementWatcher::componentMovedOrResized;

    void componentPeerChanged() override]=])
    file(WRITE "${wgl_file}" "${wgl_source}")
endif()
