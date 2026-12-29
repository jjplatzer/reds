# REDS iPad keyboard

The iPad runs a foreground Swift app. A macOS STARS window owns the USB connection while the desktop mouse or trackpad continues to control the scope.

## Build and connect

1. Install Xcode 16 or newer with iPadOS and Metal development tools. Install Go and FontForge with `brew install go fontforge`. Only the iPad asset build needs FontForge. Use `xcodebuild -downloadComponent MetalToolchain` if Xcode reports a missing Metal compiler.
2. Build REDS with `./build.sh --build-only` from the repository root. CMake builds the Go helper and puts `reds-keyboard` next to the executable inside `stars.app`. Keep them together.
3. Create the ignored `keyboard/ios/Local.xcconfig` with `DEVELOPMENT_TEAM = YOUR_TEAM_ID` and optionally `PRODUCT_BUNDLE_IDENTIFIER = your.unique.identifier` on a separate line. Open `keyboard/ios/Keyboard.xcodeproj`. Connect a trusted iPad running iPadOS 17 or later by USB data cable, enable Developer Mode and run the Keyboard scheme on the device.
4. In the desired STARS window choose **Assign USB Keyboard** from the hamburger menu. The 8-point dot in the top-right safe area stays red until REDS acknowledges the handshake with a pane assignment. It turns green on assignment and red on disconnect. Choosing the entry again disconnects it. Assigning from another window transfers control. Assignment is local to the session and survives focus changes. It is independent of adaptation and PREF sets.
5. For a hardware check, disable Wi-Fi, type a command, slew with the mouse, try two simultaneous touches and adjust a DCB control with the wheel. Test reassignment with two windows, cable removal and reconnection. Keep the app in the foreground.

For an unsigned build check from the repository root run

```sh
xcodebuild -project keyboard/ios/Keyboard.xcodeproj -scheme Keyboard \
  -destination generic/platform=iOS -derivedDataPath /tmp/reds-kb-derived \
  CODE_SIGNING_ALLOWED=NO build
```

## Input

Keys send one event on press. Release and cancellation clear local travel. Slide horizontally across the roller to step the active DCB adjustment or zoom around the scope center.

- Letters, numbers, punctuation, delta, editing keys, MULTI FUNC, TRK SUSP (E/I), MIN, CA, F12, CNTR and PREF SET use the desktop command handlers. SHIFT invokes playback and DCB toggles the control bar.
- With the DCB visible, BRITE and CHAR SIZE open their pages. Select the parameter with the mouse and turn the wheel. RNG RING selects spacing. LDR uses the printed arrow directions (23698741 clockwise from north). Space switches to length where direction entry is available. Enter confirms the value.
- RANGE takes a range in NM, MAPS a map number or delta to clear, and WX a weather command. Finish with Enter.
- Blank keys, CORE, SIGN ON, SITE, MODE, INIT CNTL, TRK RPOS, TERM CNTL, HND OFF, FLT DATA, F8–F10, F13, F14, TGT GEN and F16 have local feedback only. REDS does not implement these operations through the companion. There is no auto-repeat.

## Transport

The bundled helper talks directly to macOS usbmuxd at `/var/run/usbmuxd`. It enumerates USB devices, tries port 9876 and retries after disconnection. No iproxy or LAN service is required. Network.framework listens on iPad loopback for one peer. Use trusted devices only. The protocol is plaintext and the version handshake does not authenticate either peer.

Messages are newline-delimited UTF-8. The helper sends `REDS/1`, expects `READY/1`, then sends `pane <title>`. The iPad sends `key <switch ID>`, `wheel 1`, `wheel -1` and periodic `ping`. The helper answers `pong` and forwards input over a private process pipe. Disconnected input is discarded. Desktop commands are suppressed during modal dialogs and while the pane menu is open.

## Assets and validation

Xcode and the macOS preview both run `make assets` from this directory. The Go tools compile the supplied SFD with FontForge and write the atlas and layout to `generated/fonts/`. Only `gorton.r8`, `gorton.json` and `stars.json` go into the app. No fonts are rasterized on the iPad. Generated resources and previews stay out of version control.

The atlas contains 45 ExtraHeavy glyphs at 700 font units and four Medium glyphs at 315 units (U+002A, U+002B, U+2022 and U+25B3). The hooked one and arrows use the reconstructed outlines with a vector offset from their reference stroke. The compiler lowers the A crossbar and shortens the S terminals in a temporary copy of the source to keep the counters and apertures open at 700 units.

[stars.json](assets/layout/stars.json) defines the board, key IDs, legend rows and relative glyph compositions. The generator centers each line horizontally and the entire block vertically on the crown. The 15 standalone letters have a nominal ink height of 0.20 key pitches. Other text uses 0.18, with 0.018 tracking and 0.04 between lines. Keypad arrow and digit positions move together. The measured keypad 7 touches its arrow. Tests limit this overlap and reject other collisions.

The Go generator resolves each key’s crown profile from the same board file and exports its dimensions and radius to Metal. It reserves 0.01 key pitches inside the shoulder and checks all nonzero atlas ink, including the extent of linear filtering. If needed, it scales the whole legend about the crown center, including tracking and line spacing. The build prints the affected switch IDs and scale factors. No fitting runs on the iPad.

### Crown calibration

The 80 standard keys use F13, near the optical axis of the 2000 × 2000
reference. Its switch cell spans about 141 px between gaps. At the visible
rim, the face measures 96.4 × 92.4 px, centered at (912, 1047.5).
This gives a width of .684 and height of .656 pitches, with shoulders
of .158 and .172 pitches per side. The fitted corner radius parameter is
.092 pitches. Each side recedes quadratically from its midpoint, by .021
pitches times the squared fraction of the perpendicular half-extent.
Metal and the Go ink fitter apply this displacement before rounding
the corners. The key base and touch area stay fixed.

The fit sampled 160 rays around F13, averaging green-channel contrast
across five tangential pixels. At 2, 3 and 4 px sampling depths the fitted
half-extents varied by less than .4 px, radius ranged from 12 to 14.4 px
and bow from 2.7 to 3.5 px. Median absolute contour residual was about
.4 px. This measures agreement with the visible rim in one photograph.
Lighting, perspective and the raised face introduce additional uncertainty.

The four command keys retain separate measurements from the wider bank.
The pooled standard-key row below is a cross-check on F13.

The reference is the 2000 × 2000 STARS photograph. I rectified the lower 10 × 6 switch bank to 150 pixels per pitch using its four corners (87,261), (529,260), (530,526), (86,526) in a 624-square reference frame. The sample covers columns 3–8 of the first four lower rows, close to the optical axis with all four rims visible, plus the four command keys. The raised faces have a different apparent pitch from the switch bases. Median pairwise slopes between aligned crown centers gave 152.27 px horizontally and 153.70 vertically. These scales remove residual magnification at face height.

I located each straight rim by maximizing clipped luminance contrast and highlight response along the side, excluding corners, then fitted a common quarter-circle radius across its four corners. I repeated the fit at 2, 3 and 4 pixel sampling distances and pooled the medians by cap size. The diagnostic overlay projects the pooled boundaries at the detected centers back through the homography.

All measurements below use standard key pitches. Bevel is the projected run per side from the switch cell edge to the crown, including the thin skirt clearance. The photo cannot resolve the true 3D slope. Spread is median absolute deviation in width, height and radius. Repeated measurements of a single key quantify sensitivity only.

| Profile | Keys | Width × height | Radius | Bevel X / Y | Spread W / H / R | Residual center X / Y |
|---|---:|---|---:|---|---|---|
| Standard (pooled reference) | 24 | .650 × .625 | .111 | .175 / .188 | .013 / .020 / .013 | −.015 / −.015 |
| CLEAR and ENTER | 2 | 1.169 × .641 | .105 | .166 / .180 | .007 / .016 / .007 | −.016 / +.013 |
| BACK SPACE | 1 | .624 × .651 | .072 | .188 / .175 | .007 / .013 / .007 | −.047 / +.018 |
| SPACE | 1 | 5.602 × .657 | .065 | .199 / .172 | <.007 / .013 / <.007 | −.001 / +.034 |

Residuals are relative to the nominal grid after removing radial displacement about the image center, with positive Y down. Grid registration varies by several pixels across the bank. The largest residuals occur on single command keys with diffuse yellow rims. A single view cannot separate these offsets reliably from local pitch and perspective error, so the app centers the face on the switch and the ink on the face. The upper banks use the standard profile. The table reports fit precision only, with additional systematic uncertainty from perspective and lighting.

For a reproducibility check, run the following twice with the same Go, FontForge and Xcode versions and compare the hashes.

```sh
make -C keyboard preview
shasum -a 256 keyboard/generated/fonts/* keyboard/generated/preview.png
```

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

Lighting, bevel depth, plastic grain, shadowing, travel, roller response and synthesized mechanical sounds approximate the hardware. Pixel fidelity, touch feel, audio and the complete USB session still need evaluation on an iPad.

FontForge 20251009 reported an internal overlap warning while stroking the supplied source. The build completed and all masks passed bounds, ink, weight and overlap checks. Inspect the preview after changing FontForge versions.

## Attribution

[Gorton Digital](https://github.com/drdnar/GortonDigital#licensing) © 2017 R. S. Bartgis (drdnar). The supplied font source, native stroke script and derived geometry are included here for the keyboard build. The upstream author allows noncommercial use and asks commercial users to obtain a license. See the upstream terms before redistributing or using the font commercially.
