# Syphon implementation notes

VRU has `Syphon In` (VRU–08) and `Syphon Out` (VRU–17) Rack modules and a bridge boundary in
`src/syphon_bridge.hpp`. On Apple silicon the bridge is linked by default and talks
to the vendored `Frameworks/RLSyphon.framework`. Other builds (`RASTERLAB_SYPHON=0`)
use null bridge objects that report `NO SYPHON`.

## Production choices

Use Syphon for Rack-to-visual-app interop:

- `SyphonInputBridge` enumerates available servers and copies the latest frame
  into an external-frame bus node.
- `SyphonOutputBridge` publishes an OpenGL texture uploaded from the resolved
  video bus.

For Rack, OpenGL is the lowest-friction first implementation because Rack's UI
already uses OpenGL/NanoVG. A later standalone Mac app should use Metal.

## Camera helper

Camera (VRU–41) uses the bundled `helpers/VRU Camera.app` to open devices. The app
has its own camera usage description (plus a microphone usage description as
insurance for combined picture-and-sound devices, though it never requests or opens
audio) and is launched via `NSWorkspace`. Its catalog instance lists cameras and
their capabilities. A capture instance publishes one camera at a time through a
private `RLSyphonOpenGLServer` (`RLSyphonServerOptionIsPrivate`) so the camera feed
is not listed to other applications on the Mac. The helper sanitizes
`serverDescription` to property-list-safe fields and passes it through the private
control file; the plugin connects directly via `SyphonInputBridge::connectServerDescription`.
Syphon In and Syphon Out are unaffected and continue to use the public server directory.

The control files live in a private temporary directory and are opened with
`O_NOFOLLOW`, ownership and 256 KiB size checks, and full field-type validation.
Active modules renew a 30-second lease so modal dialogs and window drags do not drop
the camera; when the last subscriber on a device leaves (bypass, removal or camera
change), the client writes an explicit `quit` request for prompt release and clears
any stale `quit` marker before a new launch. A worker lock prevents duplicate helpers
for the same lease. A helper shuts down cleanly (stopping capture and retiring its
Syphon server, with a 1.5-second fallback exit) on lease expiry, a quit request,
`SIGTERM` or host process exit. Camera's frame processing lives on the Rack UI and
render threads.

The app links the same framework as the plugin using
`@executable_path/../../../../Frameworks`. Package tests verify the signature,
check both `plugin.dylib` and `RLSyphon.framework` against camera API patterns, and
run the extracted helper with `--test-pattern`.

## Current slice

1. `OpenGlVideoTexture` uploads CPU RGBA bus frames to `GL_TEXTURE_2D`.
2. `Syphon Out` renders the selected bus at 1024x768 (default) or 1440x1080, from
   its right-click menu, and publishes that texture. The server name is
   `VRU – <module id>`, or a `serverLabel` stored in the patch. The name and
   frame size survive Publish Off, bypass, loss of signal, and context recreation.
   Syphon Out advertises its server again after it can publish a picture.
3. `Syphon In` receives the server chosen in its right-click menu. Servers
   with the same display name are distinguished by their live UUID. Patches
   keep `selectedServerName` and save the UUID when known. When a server
   restarts with a new UUID, the module reconnects if exactly one running
   server has the saved name. The menu shows a saved selection that is missing
   or ambiguous so it can be replaced or cleared with `None`.
4. Syphon In shows the receiving server and its actual frame size. `FRM`
   lights when an external frame is held and `OUT` when it is published
   on the module's bus. Receive Off, bypass, and None stop reception and
   clear the frame. A lost server clears the frame and the module retries the
   selection. A connected server can hold a still frame.

Syphon Out withdraws its server on Publish Off, bypass, and confirmed loss of
the input picture, including when step runs without a draw. SIG follows the
selected bus independently of the Publish switch while the module is active.
LINK shows bridge availability. OUT goes dark after 250 ms without a draw
that had a picture ready for publication. Syphon Out registers its bus from
step for hidden or threaded rendering. It publishes from the GL draw callback. If Rack culls that callback, clients keep the last
picture while the server and signal remain available. Repeated draws of the
same render result leave the existing Syphon frame available for late-joining
clients.

Syphon In captures in Rack's UI step when **Keep video running when hidden**
is on. It uses the current OpenGL context or an offscreen one when needed.
With the setting off it captures when drawn. Each readback follows a new
Syphon frame. The audio thread publishes the frame-slot id on the video bus.

Frames are top-down RGBA, like the CPU renderer. The bridge publishes with
`flipped = true` and reads the Syphon surface back into top-down rows. The bridge
preserves all four channels. Syphon In sets alpha to 255 when importing the
frame to the VRU video bus and keeps the received RGB values.

## Vendored framework

`Frameworks/RLSyphon.framework` is built by `scripts/build-syphon-framework.sh`:

- Source: `https://github.com/Syphon/Syphon-Framework`, pinned to commit
  `f4761677a45b8034a3c2069ec0f3d2553da81fba` (BSD licence, copied to
  `Frameworks/RLSyphon-LICENSE.txt`).
- Prefix: `scripts/syphon_rename.py` renames every `Syphon<Uppercase>` identifier,
  the framework, module and umbrella names, and the Syphon source and header file
  names to `RLSyphon`. This keeps two copies of Syphon in one Rack process from
  colliding, both at class level and at C symbol level.
- Wire protocol unchanged: string literals are not renamed. The notification and
  server description strings (for example `info.v002.Syphon.ServerAnnounce` and
  `SyphonServerDescriptionNameKey`) must stay as they are, so other Syphon clients can see VRU servers.
- Build: arm64 only, Release, `MACOSX_DEPLOYMENT_TARGET=12.0`. The Metal shader
  file is left out because it needs the Metal Toolchain component. VRU uses
  only Syphon's OpenGL server.
- Signing: ad-hoc (`codesign -s -`) for development and packaging. A release
  would need Developer ID signing and Apple notarization with your own
  Apple Developer account.

## Linking

- The plugin links `@rpath/RLSyphon.framework/Versions/A/RLSyphon`. Its rpath is
  `@loader_path/Frameworks`, and its install name is `@rpath/plugin.dylib`.
- `make dist` copies the versioned binary, its `Info.plist`, its seal, its headers
  and module map, and the licence into `dist/VideoResearchUnit/Frameworks/`. The framework's
  top-level symlinks are not shipped because plugin.mk's `rsync -r` does not copy
  symlinks. The loader path does not need them.
- Tests: `make test` builds `tests/syphon_roundtrip.mm`, which runs the real
  bridges in one process on an offscreen legacy GL context. It publishes a
  patterned frame with non-opaque alpha and checks that the received bytes match
  exactly, including with non-default pixel pack and unpack settings. It also
  checks UUID selection with two identically named servers and capture with no
  current OpenGL context. The offscreen Syphon Out fixture checks late joins,
  duplicate draws, withdrawal and resume, a size change and context recreation.
  A headless Syphon In fixture covers receiver state changes, saved selections
  and slot exhaustion.

## Native macOS bridge

`src/syphon_bridge_mac.mm` is compiled when `RASTERLAB_SYPHON=1`, which is the
default on Apple silicon. It imports `<RLSyphon/RLSyphon.h>` and links
Cocoa/OpenGL and the vendored framework. Input reads back frames with a framebuffer
and `glReadPixels`. `glGetTexImage` on an IOSurface-backed texture returned only
one row in testing.

## No audio

Syphon carries pictures only. It has no audio channel, and Syphon Out does not take the Display's L and R
audio inputs (those feed REC, see docs/architecture.md, "Audio for REC"). To hear or record Rack's sound
beside a Syphon picture, send Rack's audio out through your audio interface or a loopback device and
capture that in the receiving app.
