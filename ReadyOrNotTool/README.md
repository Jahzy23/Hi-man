# Ready or Not — ESP and aim assistance

An internal (injected) DLL with an ImGui overlay: box/health/name/distance ESP
and FOV-gated aim assistance, for Ready or Not.

**Architecture choice:** internal DLL rather than external, because the game is
single-player and co-op PvE with no competitive integrity to protect, and an
internal tool reads the UE object graph by plain pointer dereference instead of
paying for a `ReadProcessMemory` round trip per field.

## State of this build

| | |
|---|---|
| Platform-independent code | **written and tested** — 5 suites, ~4700 assertions, all passing |
| Windows code (hooks, overlay, memory, SDK traversal) | **written, never compiled** — no MSVC was available where it was authored |
| Offsets | **none** — every value is `UNSET`; see `docs/OFFSET_RECIPES.md` |
| In-game behaviour | **not verified** |

Nothing here will do anything until you fill in `offsets.ini` from a dump of
your own build. That is deliberate: a wrong offset that looks plausible costs
more time than a missing one.

## Build

Windows 11, MSVC (VS 2022), x64. CMake fetches Dear ImGui `v1.93.1` and MinHook
`v1.3.4` from GitHub.

```
cmake -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config RelWithDebInfo
```

Output: `build/RelWithDebInfo/ron_tool.dll`.

Tests build anywhere with a C++20 compiler and no Windows SDK:

```
cmake -B build-tests -DRON_BUILD_TESTS=ON
cmake --build build-tests
ctest --test-dir build-tests --output-on-failure
```

## Use

1. Copy `offsets.example.ini` next to the DLL as `offsets.ini` and fill it in.
   Every line needs `kind=` and `src=`; the loader rejects values without them.
   If `offsets.ini` is missing the tool writes a fresh template beside itself.
2. Inject the DLL with whatever loader you use.
3. **Insert** toggles the menu. **End** unloads.
4. Hold **Mouse5** for the aim assist while it is enabled.

The menu shows, for anything that is not working, exactly which key is missing
and how to find it — hover a missing key for its recipe.

## Layout

```
src/
  math/        UEMath, Projection, AimMath      pure, tested
  core/        Log, SafeMemory, ModuleInfo, ModuleScan, PatternScan
  config/      Offsets, OffsetsFile             pure, tested
  sdk/         UeTypes, NameResolver, WorldSnapshot
  features/    Esp, Aim (pure, tested) + AimApplier (Windows)
  hooks/       Hook           MinHook batching with all-or-nothing install
  render/      PresentHook, Overlay
  Tool.cpp     per-frame orchestration and the menu
  dllmain.cpp  entry point
tests/         five suites, buildable without Windows
docs/          OFFSET_RECIPES.md
```

The split is deliberate: everything that can be checked without the game —
projection, angle math, box geometry, target selection, signature matching,
config parsing — is a pure function, lives in `ron_core`, and is covered by
tests. Only memory access, hooking, input and drawing touch Windows.

## Design notes worth knowing before you change anything

**Offsets.** One config, one place. Every key records its kind (RVA, runtime VA,
struct offset, scalar) and its provenance, and `UNSET` is a sentinel distinct
from `0`, because plenty of real struct offsets *are* zero. Loading an RVA into
a slot the code treats as a struct offset is rejected rather than accepted.

**Module identity.** Features stay disabled until the running module's name and
`SizeOfImage` match what the config says the offsets were measured against. You
can override it in the menu, but you have to do so knowingly.

**Per-frame snapshot.** ESP and aim both read one `WorldSnapshot` built once per
Present, so they agree on what they are looking at and pointers are validated
once rather than per use.

**Guarded reads.** Every dereference goes through `core::mem`, which range-checks
against user-space bounds and wraps the copy in SEH. A stale pointer costs one
dropped entity, not the process.

**Hook rollback.** Hooks install as a batch: if any one fails, the ones already
installed are removed, so the process is never left half-patched. Failed
initialisation and normal shutdown run the same teardown path.

**Unload.** The detours keep a thread counter. Unload waits for it to reach zero
and **refuses to free the module** if it does not — a detour that is still
reachable after its code is unmapped is an instant crash.

**Uncalibrated values are labelled.** `degreesPerCount` ships as 0 and the
applier sends nothing until it is measured. The aim point uses a stated
170-unit height above the root, not a measured head bone, and the menu says so.

## Known gaps

* **D3D12 is not implemented.** `Present` lives on `IDXGISwapChain`, which both
  APIs share, so the hook installs either way — but the overlay needs an ImGui
  D3D12 backend and a command queue grabbed from `ExecuteCommandLists`. On a
  D3D12 swap chain the overlay reports this once and stops. Which API Ready or
  Not uses on your build is **not known here**; UE4 defaults to D3D11, and
  `-dx12` is opt-in, but check it rather than taking that as given.
* **No bone access.** `USkeletalMeshComponent_ComponentSpaceTransforms` is in
  the config but unused: the aim point is a fixed height above the root. Real
  head-bone aiming and skeleton ESP need that offset measured first.
* **No visibility check.** There is no line-of-sight test, so ESP shows
  everything the filter keeps and aim will happily track a target through a
  wall. A trace needs `UWorld::LineTraceSingleByChannel`, which means calling
  into the game rather than only reading it.
* **Class filtering needs name resolution.** Without `GObjects`, `FNamePool` and
  the `FName` layout values, actors cannot be classified and the filter does
  nothing. Unfiltered mode is how you discover the class names in the first
  place.
* **`UStruct::SuperStruct` is not in the config**, so `ClassChain` returns only
  the leaf class name rather than walking the inheritance chain.
