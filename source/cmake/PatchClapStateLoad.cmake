# Run after FetchContent so previously patched and source override builds
# receive the state reader update as well as clean checkouts.
set(wrapper "${clap_juce_SOURCE_DIR}/src/wrapper/clap-juce-wrapper.cpp")
file(READ "${wrapper}" contents)
if(NOT contents MATCHES "Vocal Stack geometric CLAP state reader")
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
    set(previous [=[        const juce::ScopedLock lock(stateInformationLock);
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
    set(after [=[        const juce::ScopedLock lock(stateInformationLock);
        juce::MemoryBlock state;
        // Vocal Stack geometric CLAP state reader: track used bytes separately
        // from capacity so large Align projects do not reallocate on each read.
        constexpr auto maxStateSize = static_cast<size_t>((std::numeric_limits<int>::max)());
        constexpr size_t blockSize = 64 * 1024;
        char block[blockSize];
        size_t used = 0;
        try
        {
            for (;;)
            {
                const auto read = stream->read(stream, block, blockSize);
                if (read == 0)
                    break;
                if (read < 0 || read > static_cast<int64_t>(blockSize) ||
                    static_cast<size_t>(read) > maxStateSize - used)
                    return false;

                const auto count = static_cast<size_t>(read);
                const auto required = used + count;
                const auto capacity = state.getSize();
                if (required > capacity)
                {
                    const auto grown = (std::max)(blockSize, capacity + capacity / 2);
                    state.setSize((std::min)(maxStateSize, (std::max)(required, grown)));
                }
                std::memcpy(static_cast<char*>(state.getData()) + used, block, count);
                used = required;
            }

            const auto size = static_cast<int>(used);
            if (size == 0 || !juce::AudioProcessor::getXmlFromBinary(state.getData(), size))
                return false;
            processor->setStateInformation(state.getData(), size);
        }
        catch (const std::bad_alloc &)
        {
            return false;
        }]=])
    string(FIND "${contents}" "${previous}" previous_found)
    if(NOT previous_found EQUAL -1)
        set(before "${previous}")
    endif()
    string(FIND "${contents}" "${before}" found)
    if(found EQUAL -1)
        message(FATAL_ERROR "Pinned CLAP state reader changed; review large state support")
    endif()
    if(NOT contents MATCHES "#include <limits>")
        string(REPLACE "#include <new>" "#include <new>\n#include <limits>" contents "${contents}")
    endif()
    string(REPLACE "#include <limits>" "#include <limits>\n#include <cstring>" contents "${contents}")
    string(REPLACE "${before}" "${after}" contents "${contents}")
    file(WRITE "${wrapper}" "${contents}")
endif()

if(NOT contents MATCHES "Vocal Stack checked CLAP state save")
    set(save_before [=[        juce::ScopedLock lock(stateInformationLock);
        chunkMemory.reset();

        processor->getStateInformation(chunkMemory);

        auto dat = (uint8_t *)chunkMemory.getData();
        auto sz = chunkMemory.getSize();
        auto sofar = 0U;
        while (sofar < sz)
        {
            auto written = stream->write(stream, dat, (uint32_t)(sz - sofar));
            if (written <= 0)
            {
                return false;
            }
            dat += written;
            sofar += (uint32_t)written;
        }
        return sz == sofar;]=])
    set(save_after [=[        // Vocal Stack checked CLAP state save. Release the host buffer on all paths.
        const juce::ScopedLock lock(stateInformationLock);
        try
        {
            juce::MemoryBlock state;
            processor->getStateInformation(state);
            const auto* data = static_cast<const uint8_t*>(state.getData());
            const auto size = state.getSize();
            if (size == 0)
                return false;
            for (size_t offset = 0; offset < size;)
            {
                const auto remaining = size - offset;
                const auto written = stream->write(stream, data + offset, remaining);
                if (written <= 0 || static_cast<uint64_t>(written) > remaining)
                    return false;
                offset += static_cast<size_t>(written);
            }
            return true;
        }
        catch (const std::bad_alloc &)
        {
            return false;
        }]=])
    set(load_before [=[            if (size == 0 || !juce::AudioProcessor::getXmlFromBinary(state.getData(), size))
                return false;
            processor->setStateInformation(state.getData(), size);]=])
    set(load_after [=[            auto* loader = dynamic_cast<vocalstack::HostStateLoader*>(processor.get());
            if (loader == nullptr || !loader->loadHostState(state.getData(), size))
                return false;]=])
    string(FIND "${contents}" "${save_before}" save_found)
    string(FIND "${contents}" "${load_before}" load_found)
    if(save_found EQUAL -1 OR load_found EQUAL -1)
        message(FATAL_ERROR "Pinned CLAP state methods changed; review HEAVEN state support")
    endif()
    string(REPLACE "#include <cstring>" "#include <cstring>\n#include \"HostStateLoader.h\"" contents "${contents}")
    string(REPLACE "    juce::MemoryBlock chunkMemory;\n" "" contents "${contents}")
    string(REPLACE "${save_before}" "${save_after}" contents "${contents}")
    string(REPLACE "${load_before}" "${load_after}" contents "${contents}")
    file(WRITE "${wrapper}" "${contents}")
endif()
