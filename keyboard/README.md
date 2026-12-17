# REDS iPad keyboard

The iPad runs a foreground Swift app. A macOS STARS window owns the USB connection while the desktop mouse or trackpad continues to control the scope.

## Build and connect

1. Install Xcode 16 or newer with iPadOS and Metal development tools. Install Go and FontForge with `brew install go fontforge`. Only the iPad asset build needs FontForge. Use `xcodebuild -downloadComponent MetalToolchain` if Xcode reports a missing Metal compiler.
2. Build REDS with `./build.sh --build-only` from the repository root. CMake builds the Go helper and puts `reds-keyboard` next to the executable inside `stars.app`. Keep them together.
3. Open `keyboard/ios/Keyboard.xcodeproj`. In Signing & Capabilities choose your team and change the bundle identifier if necessary. Connect a trusted iPad running iPadOS 17 or later by USB data cable, enable Developer Mode and run the Keyboard scheme on the device.
4. In the desired STARS window choose **Assign USB Keyboard** from the hamburger menu. Check that the iPad shows that window's name. Choosing the entry again disconnects it. Assigning from another window transfers control. Assignment is local to the session and survives focus changes. It is independent of adaptation and PREF sets.
5. For a hardware check, disable Wi-Fi, type a command, slew with the mouse, try two simultaneous touches and adjust a DCB control with the wheel. Test reassignment with two windows, cable removal and reconnection. Keep the app in the foreground.

For an unsigned build check from the repository root run

```sh
xcodebuild -project keyboard/ios/Keyboard.xcodeproj -scheme Keyboard \
  -destination generic/platform=iOS -derivedDataPath /tmp/reds-kb-derived \
  CODE_SIGNING_ALLOWED=NO build
```

## Input

Keys send one event on press. Release and cancellation clear local travel. Slide horizontally across the roller to step the active DCB adjustment or zoom around the scope center.

- Letters, numbers, punctuation, delta, editing keys, MULTI FUNC, MIN, CA, F12, CNTR and PREF SET use the desktop command handlers. SHIFT invokes playback and DCB toggles the control bar.
- With the DCB visible, BRITE and CHAR SIZE open their pages. Select the parameter with the mouse and turn the wheel. RNG RING selects spacing. LDR uses the printed arrow directions (23698741 clockwise from north). Space switches to length where direction entry is available. Enter confirms the value.
- RANGE takes a range in NM, MAPS a map number or delta to clear, and WX a weather command. Finish with Enter.
- Blank keys, CORE, SIGN ON, SITE, MODE, INIT CNTL, TRK RPOS, TRK SUSP, TERM CNTL, HND OFF, FLT DATA, F8–F10, F13, F14, TGT GEN and F16 have local feedback only. REDS does not implement these operations through the companion. There is no auto-repeat.

## Transport

The bundled helper talks directly to macOS usbmuxd at `/var/run/usbmuxd`. It enumerates USB devices, tries port 9876 and retries after disconnection. No iproxy or LAN service is required. Network.framework listens on iPad loopback for one peer. Use trusted devices only. The protocol is plaintext and the version handshake does not authenticate either peer.

Messages are newline-delimited UTF-8. The helper sends `REDS/1`, expects `READY/1`, then sends `pane <title>`. The iPad sends `key <switch ID>`, `wheel 1`, `wheel -1` and periodic `ping`. The helper answers `pong` and forwards input over a private process pipe. Disconnected input is discarded. Desktop commands are suppressed during modal dialogs and while the pane menu is open.

## Assets and validation
### ExtraHeavy trial

Run `make -C keyboard preview test STROKE=480` from the repository root. Compare 420 (original Heavy), 460, 480 (default) and 500. For iPad builds, set the user-defined Xcode build setting `STROKE` or pass `STROKE=460` to xcodebuild. Rebuild the app for each comparison. The supported range is 420–800 font units (inclusive).

FontForge expands the SFD centerlines at the selected width. The custom one and arrows use an outward vector offset of half the stroke difference from Heavy before rasterization. The asterisk, dot and triangle retain their Medium outlines and raster scale. The build reflows the checked-in centered layout into `generated/fonts/stars.json` using the selected atlas widths. Text height, tracking, leading and keypad center offsets stay fixed. Photo registration uses the 420 reference.

The mask tests check for lost counters, clipping and ink collisions. The keypad 7 already touches its arrow at 420. To preserve its composition, the test allows up to the original 52 overlapping samples on a 600 samples per pitch grid. At 480 this measured 31 samples. No other overlaps were detected at 480.

Higher weights are experimental. Use `make -C keyboard preview STROKE=800` to inspect one, then `make -C keyboard test STROKE=800` to check it. Generation permits the full range even when the visual checks fail. Above 500 units the vector offset merges short contour segments before computing normals to suppress spikes caused by coordinate rounding.

With the 64 px atlas, 520, 575, 600, 625 and 650 passed. At 550 the keypad 7 touched its arrow over 56 samples, exceeding the 52-sample limit. At 675 through 800 in 25-unit steps, A's counter fell below the 25-pixel minimum. S formed one unintended enclosed region at 700, 725 and 750 and two at 775 and 800. No clipping was detected. These are sampled results. Pixel rounding can change the outcome at intermediate widths.

### Crown-centered typography trial

The final Go pass centers the ink block on the symmetric crown. Text uses a cap height of 0.18 key pitches, tracking of 0.018 and a line gap of 0.04. Each row is centered separately. Arrow and digit pairs move together. All 265 placements preserve atlas proportions. The solid dot diameter decreases by the Heavy-to-Medium stroke difference of 105 font units. The photo overlay and IoU report describe the registration step before centering. Use the Metal preview to judge the final typography.

To compare on iPad, start with a clean working tree for the two files below. From the repository root, run the first command and build the Keyboard scheme in Xcode. Run the second command and rebuild to return to the trial. Both builds use the same local signing settings.

```sh
git restore --source=961d0ea -- keyboard/assets/layout/stars.json keyboard/tools/internal/asset/asset.go
git restore --source=HEAD -- keyboard/assets/layout/stars.json keyboard/tools/internal/asset/asset.go
```


The supplied REDS Go reconstruction tools use the photograph for offline registration. The app takes its enclosure, switch IDs, geometry, colors and individual legend placements from [stars.json](assets/layout/stars.json). The same layout drives drawing and touch tests. A future board needs its own layout and desktop command bindings. Photo registration is specific to this reference.

The Xcode build phase runs `make font`. Go and native FontForge scripting produce temporary outlines and pack 49 masks into a width-dependent R8Unorm texture with two pixels of padding. Glyph keys are canonical Unicode IDs. U+002A, U+2022 and U+25B3 use Medium and the others use the selected stroke. The app bundles the layout, atlas metadata and the raw mask bytes. It performs no legend font rasterization and includes no OTF. The Metal renderer instances a shared keycap mesh and legend quads, animates travel and pauses drawing at rest.

Run these checks from the repository root on macOS with a Metal device. The link test uses local port 9876.

```sh
make -C keyboard test
go -C keyboard/tools test -race ./...
go -C keyboard/tools vet ./...
make -C keyboard preview
make -C keyboard link-test
REDS_MUX_TEST=1 go -C keyboard/tools test -count=1 -run TestHostDaemon ./usb
ctest --test-dir build --output-on-failure
```

The font build writes a complete labeled specimen to `keyboard/generated/fonts/specimen.png`. The preview tests maximal aspect-preserving screen fit, touch round trips, key travel and the Metal shaders and writes `keyboard/generated/preview.png`. The link test pairs the Swift listener with Go on the Mac. The optional daemon check enumerates devices. Neither exercises the complete physical cable path.

To repeat registration with the original 2000 × 2000 reference, run

```sh
make -C keyboard layout PHOTO="$HOME/Downloads/stars_keyboard.png"
cmp keyboard/assets/layout/stars.json keyboard/generated/diagnostics/stars.json
make -C keyboard fit PHOTO="$HOME/Downloads/stars_keyboard.png"
```

The layout tool fits all 265 placements across 84 switches. It splits multiline legends at a valley in horizontal ink density, then optimizes each line's translation, cap height and tracking jointly. One horizontal scale applies to the whole line. The objective is binary ink IoU minus four times the squared departure from unit scale, with a hard ±6% bound. Single glyphs preserve their atlas aspect. The solver rejects empty crops and individual IoUs below 0.40.

Inspect `generated/diagnostics/layout-fit.json` for signed aspect distortion (placed width/height divided by atlas width/height, minus one) and per-glyph IoU. The comparison splits photo ink midway between neighbors and counts missed pixels outside the predicted box. In `ink-comparison.png`, white is shared ink, cyan is photo-only and red is atlas-only. In `layout-overlay.png`, green boxes score at least 0.70. These diagnostics use the calibration photo and nearest mask samples. They do not measure display fidelity independently.

In the photographic baseline (961d0ea), mean absolute distortion fell from 11.79% to 2.03% relative to the first PR layout. Mean individual mask IoU was 0.688, with a minimum of 0.463 on BACK SPACE. MULTI FUNC also has visible residuals. The older cropped-box scores used different masks and omitted some symbols, so they cannot be compared directly.

`make fit` writes candidate Heavy U+0031 and Medium U+2022 contours and measurements to `generated/fit/marks.json` and `mark-measurements.json`. It searches rounded stem and hook strokes against the rectified numeral and fits a solid circle to the bullet. Review before copying the two entries into their respective weight outlines and measurements dictionaries. The command also checks the registered symbols at their selected weights. The photo and generated files remain local.

The Metal view fills the window. The board uses the largest centered rectangle with its original aspect ratio. Only the small connection badge follows the safe area. The Mac preview shows the Metal board without this UIKit overlay.

Lighting, bevel depth, plastic grain, shadowing, travel, roller response and synthesized mechanical sounds approximate the hardware. Pixel fidelity, touch feel, audio and the complete USB session still need evaluation on an iPad.

FontForge 20251009 reported an internal overlap warning while stroking the supplied source. The build completed and all masks passed bounds, ink, weight and overlap checks. Inspect the preview after changing FontForge versions.

## Attribution

[Gorton Digital](https://github.com/drdnar/GortonDigital#licensing) © 2017 R. S. Bartgis (drdnar). The supplied font source, native stroke script and derived geometry are included here for the keyboard build. The upstream author allows noncommercial use and asks commercial users to obtain a license. See the upstream terms before redistributing or using the font commercially.
