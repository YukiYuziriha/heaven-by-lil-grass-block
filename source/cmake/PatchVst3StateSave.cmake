# Do not turn a failed processor save into a successful JUCE footer-only write.
set(wrapper "${juce_SOURCE_DIR}/modules/juce_audio_plugin_client/juce_audio_plugin_client_VST3.cpp")
file(READ "${wrapper}" contents)
if(NOT contents MATCHES "VOCALSTACK_VST3_CHECK_STATE_SIZE")
    set(before [=[        pluginInstance->getStateInformation (destData);

        // With bypass support]=])
    set(after [=[        pluginInstance->getStateInformation (destData);

       #if VOCALSTACK_VST3_CHECK_STATE_SIZE
        if (destData.isEmpty())
            return;
       #endif

        // With bypass support]=])
    string(FIND "${contents}" "${before}" found)
    if(found EQUAL -1)
        message(FATAL_ERROR "Pinned JUCE VST3 state writer changed")
    endif()
    string(REPLACE "${before}" "${after}" contents "${contents}")
    set(before [=[        if (mem.isEmpty())
            return kResultFalse;

        if (shouldWriteStateWithVst2Compatibility())]=])
    set(after [=[       #if VOCALSTACK_VST3_CHECK_STATE_SIZE
        if (mem.getSize() >= static_cast<size_t> ((std::numeric_limits<Steinberg::int32>::max)()))
            return kResultFalse;
       #endif
        if (mem.isEmpty())
            return kResultFalse;

        if (shouldWriteStateWithVst2Compatibility())]=])
    string(FIND "${contents}" "${before}" found)
    if(found EQUAL -1)
        message(FATAL_ERROR "Pinned JUCE VST3 state stream changed")
    endif()
    string(REPLACE "${before}" "${after}" contents "${contents}")
    file(WRITE "${wrapper}" "${contents}")
endif()
target_compile_definitions(VocalStack_VST3 PRIVATE VOCALSTACK_VST3_CHECK_STATE_SIZE=1)
