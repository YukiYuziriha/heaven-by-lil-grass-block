# HEAVEN 1.16.0 Windows validation

## Changes

- **Auto Level** targets sustained RMS for vocal gain staging, with a live correction history and the shared top-row Mix slider in Stack and Routing. It adds no reported latency.
- **3D EQ** keeps its existing state and automation IDs. Auto Level is a separate node type and appends 150 parameters after the existing 3,914. Identifiable standalone Auto Level state migrates; host automation recorded against the standalone test build's old numeric indices may need rebinding.
- **DOUBLE** fades out and suspends generated voices on any route, including direct connections. Those nodes and cards dim without changing their controls or wiring. Lead and Sidechain are unaffected. Turning DOUBLE on can require host reactivation if the new routing needs vocal latency.
- Stack keeps Sidechain Mix at the top left and widens only the voice viewport. Compact tabs open the full row without selecting a voice. Routing uses the preset footer's button typography and wraps the toolbar only when needed.

## Checks

Windows x64 Release CLAP and VST3 built through `tools/Invoke-HalfCpu.ps1`. CLAP and VST3 format smoke tests, Auto Level, Vocal Latency, Utility Filters, Modulation Processor, and Routing Splitter State passed. Focused Editor checks passed for 3D EQ (including mixed Auto Level recall), legacy Auto Level migration, Utility integration, and Routing toolbar typography. The Stack Rack UI and focused Sidechain workflows passed, with native windows placed on the verified non-primary monitor. Separate offscreen geometry checks covered all four skins.

Both per-user installed binaries were verified as 1.16.0 and matched the package SHA-256 hashes. Bitwig was not opened or used. These checks do not substitute for listening or host-specific transport validation.
