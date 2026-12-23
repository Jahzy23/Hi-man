# Tests

These cover every part of the project that does not need the game running:

| File | Covers |
|---|---|
| `test_projection.cpp` | `FRotationMatrix` port, world-to-screen, viewport and FOV rejection |
| `test_aimmath.cpp` | angle wrapping, look-at, smoothing, clamps, FOV gates |
| `test_pattern.cpp` | signature parsing, matching, uniqueness, RIP-relative arithmetic |
| `test_offsetsfile.cpp` | offset config: kinds, provenance, zero-versus-unset, feature gating |
| `test_features.cpp` | ESP box geometry and draw-list filtering, aim target selection |

Nothing here touches process memory, Windows, or Direct3D, so they build and
run on any platform with a C++20 compiler:

```
cmake -B build-tests -DRON_BUILD_TESTS=ON
cmake --build build-tests
ctest --test-dir build-tests --output-on-failure
```

What they do **not** prove: that any offset is correct, that the hook installs,
that the overlay draws, or that the aim moves the view in-game. Those need the
real build.
