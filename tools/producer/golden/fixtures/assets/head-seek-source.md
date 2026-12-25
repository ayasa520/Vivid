# Fractional seek head assets

The selected model and texture come unchanged from workshop scene `3486806915`,
head owner 697 and its 120-frame, 30 Hz clip 690. The scene's percentage slider allows
noninteger values and calls `setFrame(frameCount * percentage)` during initialization.

- `models/头_puppet.mdl`: SHA256 `364da68ac111ea3a18c6baf1fa2446a8b8090d0853267e08d609b54d1e198895`
- `materials/头.tex`: SHA256 `227425f91268fdec1309da5b053e7f52e22f92cfc51667617f587a2a2a0848ed`

The fixture reuses the existing fixed head consumer with its authored material, additive
weight and disabled base clip. It pauses after each seek to isolate the selected pose.
Six half-frame positions and six integer controls reach local bone observations and the
actual skinning upload. The first sample retains the initialization seek; later samples
call the same percentage helper. This fixture covers ordinary in-range seeks only.
