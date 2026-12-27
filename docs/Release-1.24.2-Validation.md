# HEAVEN 1.24.2

3D EQ now has Wet Out and Wet Return pins in Routing. The pins are visible on
collapsed and expanded cards. Bypassing 3D EQ bypasses the entire wet pocket.

The wet-pocket regression compares the patched 3D EQ with an equivalent serial
FX chain and checks that bypass returns the dry input. The native Routing
workflow exercised cable patching, undo, redo, and recall on the non-primary
monitor.

Broader validation reported failures in voice fan-in, mixed 3D EQ and Auto Level
recall, and Stack Sidechain card placement. The wet-pin checks passed.
