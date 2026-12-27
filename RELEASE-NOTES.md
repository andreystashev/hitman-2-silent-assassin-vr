# Alpha 4 (0.1.0.4)

## Changes since Alpha 3

- Optimized weapon and item handling using findings from the [Hitman 2 decompilation project](https://github.com/Darithos/hitman2-decomp). Reduced native geometry, inventory and attachment processing overhead.
- Scoped rifle and binocular views now use GPU-backed frame transfer on supported rendering paths, reducing CPU readback overhead.
- Move and sprint with the left stick while using scopes or binoculars. Movement continues when leaving the optical view, and releasing Grip drops the held item.
- Refined optical tool grips, attachment rendering and handling of native actions.

## Known limitations

The weapon and item optimizations may have changed grip alignment on some models and the behavior of certain item interactions. Some items or scripted uses may behave differently from Alpha 3. Not all item-use cases, missions or equipment combinations have been tested in this release.

## Installing

Use the **Setup.exe** asset with your own supported Steam or GOG copy. Close the game, launcher and VR host before updating. Existing settings are preserved. A fresh installation starts with Auto, Original and physical reloads enabled.

The **Source.zip** asset contains the MIT-licensed mod source, build tools and tests. See **SHA256SUMS.txt** for the checksums.
