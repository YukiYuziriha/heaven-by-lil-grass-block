# Run after FetchContent so previously patched and source override builds
# receive the state reader update as well as clean checkouts.
set(wrapper "${clap_juce_SOURCE_DIR}/src/wrapper/clap-juce-wrapper.cpp")
file(READ "${wrapper}" contents)
if(NOT contents MATCHES "Vocal Stack large CLAP state reader")
    set(before [=[        juce::ScopedLock lock(stateInformationLock);
        chunkMemory.reset();

        // Read the stream blockwise until completeion or error
        constexpr int32_t blockSize{4096};
        char block[blockSize];
        int64_t rd;
        try
        {
            while ((rd = stream->read(stream, block, blockSize)) > 0)
                chunkMemory.append(block, (size_t)rd);

            // A stream which ends with < 0 has an IO error
            if (rd < 0)
            {
                return false;
            }
        }
        catch (std::bad_alloc &)
        {
            // it is unlikely to be that useful to return false if you can't
            // incrementally allocate a 4096 sized block. But try anyway.
            return false;
        }

        // On newer JUCE versions we can use chunkMemory.isEmpty(), but older JUCE didn't have that
        if (chunkMemory.getSize() == 0)
            return false;

        // Vocal Stack uses JUCE's binary XML envelope for plugin state.
        if (chunkMemory.getSize() > 1024 * 1024 ||
            !juce::AudioProcessor::getXmlFromBinary(chunkMemory.getData(), (int)chunkMemory.getSize()))
        {
            chunkMemory.reset();
            return false;
        }

        processor->setStateInformation(chunkMemory.getData(), (int)chunkMemory.getSize());
        chunkMemory.reset();]=])
    set(after [=[        const juce::ScopedLock lock(stateInformationLock);
        juce::MemoryBlock state;
        // Vocal Stack large CLAP state reader: Align embeds recorded audio in the state.
        // JUCE's state API takes an int byte count.
        constexpr auto maxStateSize = static_cast<size_t>((std::numeric_limits<int>::max)());
        char block[4096];
        try
        {
            for (;;)
            {
                const auto read = stream->read(stream, block, sizeof(block));
                if (read == 0)
                    break;
                if (read < 0 || read > static_cast<int64_t>(sizeof(block)) ||
                    static_cast<size_t>(read) > maxStateSize - state.getSize())
                    return false;
                state.append(block, static_cast<size_t>(read));
            }

            const auto size = static_cast<int>(state.getSize());
            if (size == 0 || !juce::AudioProcessor::getXmlFromBinary(state.getData(), size))
                return false;
            processor->setStateInformation(state.getData(), size);
        }
        catch (const std::bad_alloc &)
        {
            return false;
        }]=])
    string(FIND "${contents}" "${before}" found)
    if(found EQUAL -1)
        message(FATAL_ERROR "Pinned CLAP state reader changed; review large state support")
    endif()
    string(REPLACE "#include <new>" "#include <new>\n#include <limits>" contents "${contents}")
    string(REPLACE "${before}" "${after}" contents "${contents}")
    file(WRITE "${wrapper}" "${contents}")
endif()
