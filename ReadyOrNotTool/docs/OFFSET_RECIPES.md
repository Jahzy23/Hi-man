# Finding the offsets

Nothing in this project ships with a measured value. Everything below is a
procedure for producing one against **your** build. Work top to bottom: each
step's verification depends on the ones above it.

Record every value in `offsets.ini` with its `kind` and its `src`. The parser
refuses a line without both, on purpose.

---

## 0. Engine version — do this first

Everything else branches on it. UE4 and UE5 differ in ways that silently corrupt
every later reading:

| | UE4 | UE5 |
|---|---|---|
| `FVector` | 3 × `float` (12 bytes) | 3 × `double` (24 bytes) |
| `FTransform` translation offset | `0x10` | `0x20` |
| `FName` | usually `{int32, int32}` | same, but `FNamePool` internals moved |

How to tell:

1. `strings -el ReadyOrNot-Win64-Shipping.exe | grep -E "^\+\+UE[45]\+"` — stock
   builds carry a `++UE4+Release-4.27`-style branch string.
2. Failing that, check the executable's file version in Properties → Details.
3. Failing that: in ReClass, look at any actor's root component transform. If
   the three position floats read as sensible world coordinates, it is UE4; if
   you need doubles to get sensible values, it is UE5.

Set `RON_DOUBLE_VECTORS` in `src/math/UEMath.h` if it turns out to be UE5, and
use `0x20` for `FTransform_Translation`.

**Status in this repo: not determined.** I have not had the binary.

---

## 1. Get a dump

The fastest path for a UE4 title is **Dumper-7** (an injected SDK generator).
It writes a full C++ SDK plus an offsets header containing `GObjects`,
`GNames`, and the struct offsets for every class it finds.

Map what it gives you onto this project's keys:

| Dumper-7 output | `offsets.ini` key | kind |
|---|---|---|
| `Offsets::GObjects` | `GObjects` | `rva` |
| `Offsets::GNames` / `NamePoolData` | `FNamePool` | `rva` |
| `Offsets::GWorld` or `UEngine::GWorld` | `GWorld` | `rva` |
| `UWorld::PersistentLevel` | `UWorld_PersistentLevel` | `struct` |
| `ULevel::Actors` | `ULevel_Actors` | `struct` |
| … and so on for each key in `offsets.example.ini` | | |

Dumper-7 reports module-relative values, so they are **RVAs**, not runtime
addresses. If you take a value from a debugger instead, subtract the module
base before writing it down, or record it as `kind=va` — the two are not
interchangeable and the parser will not let you mix them up.

If Dumper-7 does not run, the fallbacks are:

* **`GWorld`**: cross-reference the string `SeamlessTravel` or `GameNetDriver`.
  The function using it loads a global pointer with a `mov rax, [rip+disp32]`.
  `ScanForRipRelative(module, "48 8B 05 ?? ?? ?? ??", 3, 7)` resolves that form.
  Confirm: the pointer is null in the main menu and non-null in a mission.
* **`FNamePool`**: cross-reference the literal `"None"`. Name lookup indexes a
  global array from there.
* **`GObjects`**: cross-reference `STAT_UObjectsStatGroupTester`.

Use `ScanModule(..., requireUnique = true)`. A signature that matches twice is
not a signature; narrow it rather than taking the first hit.

---

## 2. Verify the chain before trusting any of it

In order, each step gated on the one before:

1. **`GWorld`** — read the pointer. Null in the menu, non-null in a mission,
   and stable within a mission.
2. **`UWorld_PersistentLevel`** — the pointer's class name must decode to
   `Level`. If name resolution is not up yet, check it is 8-byte aligned and
   that the actor array below it is sane.
3. **`ULevel_Actors`** — read the `TArray` header. `Count` should be in the
   hundreds in a loaded mission, `Count <= Max`, and `Data` 8-byte aligned.
   A count in the millions means the offset is wrong. The tool's
   `ArrayHeader::IsUsable` enforces exactly this.
4. **Camera** — `UWorld_OwningGameInstance` → `LocalPlayers[0]` →
   `PlayerController` → `PlayerCameraManager` → `CameraCache`. Then the three
   inner offsets:
   * `FMinimalViewInfo_Location` must track the camera as you walk.
   * `FMinimalViewInfo_Rotation` pitch must swing to about −90 looking straight
     down, and the yaw must wrap at ±180.
   * `FMinimalViewInfo_FOV` must read about 90 by default and change when you
     aim down sights.

   Stock UE4 puts `POV` at `+0x10` inside `FCameraCacheEntry`, and
   `Location`/`Rotation`/`FOV` at `0x00`/`0x0C`/`0x18` inside `FMinimalViewInfo`
   — which makes the three keys `0x10`, `0x1C`, `0x28` relative to the cache
   base. **Treat that as a starting hypothesis, not a measurement.**
5. **`USceneComponent_ComponentToWorld` + `FTransform_Translation`** — read the
   local pawn's root transform. The translation must equal the camera location
   minus eye height (roughly 60–90 units), and must change as you walk. This is
   the single best check that both offsets are right.

Once step 5 reads correctly, world-to-screen will work, because the projection
itself is already verified (see `tests/`).

---

## 3. Find the pawn class names

Load the tool with no class filter. Open the menu → **Frame** → *Actor list*.
Every actor in the level is listed with its class name. Walk up to a suspect and
watch which entry's distance drops.

Add the substring of that class name as a filter. Ready or Not's pawn classes
are Blueprint-generated, so expect names ending in `_C`.

This is also the step that tells you whether `GObjects`, `FNamePool` and the
`FName` layout values are right: if the class names come out as readable
identifiers, name resolution is correct. The resolver refuses to arm at all
unless `FName` index 0 decodes to `None`, which catches a wrong pool address
before it can produce plausible-looking garbage.

---

## 4. Health

Health is a game class member, not an engine field, so no dump will label it.

1. Cheat Engine, attach, 4-byte float, unknown initial value.
2. Take damage → *decreased value*. Repeat until a handful of addresses remain.
3. `Find out what writes to this address`, take damage again. The writing
   instruction's base register is the pawn pointer; the displacement is the
   offset.
4. Confirm: subtract the pawn address you see in the tool's actor list from the
   health address. The difference is `Pawn_Health`. `Pawn_MaxHealth` is
   usually adjacent — check in ReClass.

The tool validates what it reads (`0 <= health <= maxHealth * 1.5`, both
finite, `maxHealth > 0`) and simply reports no health rather than drawing a
nonsense bar.

---

## 5. Calibrating `degreesPerCount`

The mouse-delta aim mode converts degrees of rotation into mouse counts. That
conversion depends on the game's own sensitivity setting, so it has to be
measured per install. **It ships as 0, and at 0 the applier sends no input at
all** rather than guessing.

Procedure:

1. Set in-game sensitivity to whatever you actually play at and do not change
   it afterwards.
2. Stand still. Note the camera yaw from the menu's **Frame** panel.
3. Send a known mouse delta — 1000 counts is a good size — and note the new yaw.
4. `degreesPerCount = (yaw2 - yaw1) / 1000`, taking the ±180 wrap into account.
5. Repeat in the other direction and average. Repeat while aiming down sights:
   most games scale sensitivity with FOV, so if the two differ you need the
   factor to track FOV, not a constant.

Sanity: the result is typically in the 0.01–0.1 range. If it comes out as 0 or
as something wild, the game is probably filtering or accelerating the input,
and the write-rotation mode is the better option.

## 6. `APlayerController_ControlRotation` (write-rotation mode only)

Only needed for the second aim output mode. From the Dumper-7 header. Verify by
reading it while turning: it tracks the camera rotation closely but is not
identical to it, since the camera lags the controller.

---

## What is already verified, and what is not

**Verified by the test suite, no game needed:** the `FRotationMatrix` port and
its orthonormality, world-to-screen including the behind-camera and FOV edge
cases, angle wrapping across ±180, smoothing fractions and step caps, the FOV
gates in both degrees and pixels, ESP box geometry, target selection, signature
parsing and uniqueness, RIP-relative arithmetic, and the offset config's
kind/provenance/zero-versus-unset rules.

**Not verified, and not verifiable without the build:** every offset above,
that the Present hook installs, that the overlay draws, and that the aim moves
the view.
