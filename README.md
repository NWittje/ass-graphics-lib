# ASS Graphics

Windows x64 graphics/UI library, C++20, version 1.25.0 / C ABI 1. Build one native runtime DLL containing the UI/rendering modules, compiled shaders and static C/C++ runtime. B612 Regular/Bold is an external dependency. Optional .NET 10 Windows/WinForms bindings use the same native renderer.

Version 1.21 adds lifetime-bound worker wake tokens, owned modeless windows and accessible ID-bound row lists through `ass_graphics/ui.h` and `ui.hpp`. Only wake signalling runs on workers; window/list operations use the creating UI thread. Version 1.22 adds opt-in anchored transient selectors/command menus, native segmented or custom ASCII fields, colour swatches, compact transactional percent sliders, mouse-only button hover, and heading/muted/icon roles. Existing controls retain their default behaviour. The UI additions currently have native C/C++ wrappers; existing managed bindings remain compatible.

Version 1.22.1 corrects integer percentage labels, centres segmented-field glyphs inside a stable square grid through focus/repaint changes, and scales selector chevrons in DIPs. Public ABI1 layouts and native editing remain unchanged.

Version 1.23 adds a coherent opt-in native appearance through `appearance.h` /
`appearance.hpp`: role typography and real content/baseline/fit metrics, independent
light/inverse palettes, literal native edits, joined buttons and retained path
icons, styled checkbox/slider groups, named swatches and richer popup footers.
Use `UiControl` for new styled editors; existing controls keep legacy behaviour.
`UiAppearance` copies its profile per target. System font families such as Inter
are optional; unavailable families fall back to private B612. The required B612
files and existing native input/transaction/ownership contracts remain unchanged.
The additions have native C/C++ wrappers; existing managed bindings remain compatible.

Version1.23.1 corrects opted-in slider geometry and native input alignment,
profile fill for disabled readonly fields, list/popup outlines and inherited GDI
text alignment. Existing API layouts and legacy control behaviour are preserved.

Version1.23.2 coalesces native geometry repaint, limits hover to controls with
hot styling, buffers complete custom-control pixels and skips unchanged slider,
bounds and visibility refreshes. Flat label/panel fills use native GDI; active
native editing and public ABI1 entry points remain unchanged.

Version1.24.0 adds explicit sibling placement through layout.h/layout.hpp and
corrects opaque panel background erasure during live layout. Legacy setters and
ABI1 remain compatible.

Version1.23.4 rejects sibling-overlapped move sources and preserves pending
slider paint across native redraw suppression. Public API/ABI1 remain unchanged.

Version1.23.3 retains pixels on position-only moves, regenerates changed-size
content, and reuses completed button images with explicit visual-state invalidation.
Owned windows prepare visible button images before reveal; cold work remains part
of show time. Existing native editing, appearance and ABI1 entry points are retained.

This repository contains implementation source, public headers, shader/resource inputs, external-font notices/licenses, build definitions and source examples. Compiled SDKs, binaries, tests, testing tools, logs, local automation and investigation records are intentionally excluded.

The human lifted the update hold on 2026-12-05. Consumers may opt into qualified editions; no automatic consumer migrations or update pushes are initiated. Version 1.17.0 adds asymmetric Scene perspective and internal blur guards while retaining monitor-sized child windows and swap chains. Existing literal transcripts and plain controls remain available. Version 1.19.0 adds explicit native D3D11 surface interop with owning-adapter pooling and caller-controlled grouped presentation. Both Debug and Release builds are verified. Downloadable SDKs are under [GitHub releases](https://github.com/NWittje/ass-graphics-lib/releases).

## Required external B612 files

Obtain B612-Regular.ttf and B612-Bold.ttf from https://github.com/polarsys/b612. Use the proportional upright Regular (weight 400) and Bold (weight 700) variants; do not use Mono or italic files.

Each filename is resolved independently:
1. Beside the consuming application's EXE.
2. If absent there, exactly one directory above that EXE.

An adjacent file overrides the shared parent copy. If a selected adjacent file is unreadable, corrupt, the wrong family/style/weight, or a broken explicit path, Context creation fails with a diagnostic; it never substitutes the parent or an installed font. Missing either required variant also fails. Lookup never uses the working directory, PATH, this DLL's location, a grandparent directory or global font installation.

For example, Shared/B612-Regular.ttf and Shared/B612-Bold.ttf serve Shared/MyApp/MyApp.exe. Optional MyApp/B612-Regular.ttf overrides only Regular for that application. Application startup reads and validates both selected files once per Context, retains their bytes for that Context, and registers them privately for DirectWrite/native controls. The WinForms theme uses owned copies of those validated bytes. Restart/recreate the Context after replacing dependencies. No runtime checksum, expected digest or font revision is pinned; compatible upstream font updates are independent of the DLL.

The shared preparation folder uses the exact empty marker place_norm_and_b612_here.txt as a placement reminder. The marker is not a font or an automatic downloader. ASS Graphics does not load NORM and does not distribute either dependency. Its operating guide should link the appropriate upstream projects. B612 needs no machine-wide font installation.

## Components

| Application need | Classes / mechanisms |
|---|---|
| Basic native utility | Context and Window: lifetime, message loop, DPI, placement and resizing |
| Tray connector | Tray: show/hide, close-to-tray, explicit exit, single-instance activation and Explorer recovery |
| Common appearance | Theme and privately registered B612 Regular/Bold |
| Settings/readout UI | Control: labels, numeric edits, checkboxes, sliders with values/units, scrolling, tabs and keyboard navigation |
| Copyable live status | Native status control and WinForms StatusTextBox: unchanged-text suppression and deferred updates during selection |
| Configuration storage | Settings: typed UTF-8 sections/values, defaults, diagnostics, temporary replacement and backups |
| Instrument/schematic drawing | Canvas and Viewport: Direct2D/DirectWrite, batched geometry/text/images, paths, transforms, clipping and PNG export |
| Telemetry history | Chart: panels/series, legends/units, linear and symmetric-log scales, patterns and missing-data gaps |
| Simple orientation/platform preview | CPU wire projection plus Canvas lines |
| Solid engineering 3D | Scene: Direct3D11 mesh/camera/depth, wireframe, lighting, blur and shared Direct2D overlays |
| Cached hover/ownership image | Scene GPU triangle-ID readback: current opaque mesh, physical pixels, one bulk synchronous read per camera commit |
| Projection comparisons and 3D labels | Scene projection options: perspective/orthographic, viewport-derived span, bulk client-DIP projection and linear camera depth |
| Continuous multi-monitor 3D with caller shaders | `D3D11Device` / `D3D11Surface`: owning-adapter devices shared by LUID, caller-owned HWNDs, exact client-sized RGBA/DISCARD or BGRA/flip buffers, internal guards and explicit grouped Present; see `d3d11_surface.h` |
| Simple asymmetric Scene views | Scene frustum: visible camera-space slopes per monitor; internal scene/depth guard and cropped blur; one child/swap chain per caller-owned monitor window |
| Water and translucent reference walls | Scene: four bounded mesh slots, fixed color/opacity, terrain depth, optional horizontal Fresnel and independent vertex-weight fog/fade |
| Ordered mask-dependent vector paint | Display stencil scenes: two independent byte masks, retained GPU path meshes, opaque paint and complete reset replay |
| Stateful integer pixel materials | OrderedDisplay: explicit FL11.1/ROV, copied trusted programs/records, retained path coverage, two integer planes and one resolve |
| Images interleaved with integer materials | OrderedImage and shader contract 2: immutable packed uint images, two point-load inputs, existing ordered masks and coverage |
| Selectable connected-path rasterization | Ordered or Vector coverage: complete paths, Direct2D antialiasing, reusable coverage pages and ordered material composition; see docs/coverage.md |

Window-backed Displays support installing a graph before their first render. An eligible visible render ensures the HWND swap chain independently of effect-target preparation; no preliminary render or resize workaround is needed. Stable chains are reused. See docs/window-presentation.md in the SDK for first-use, suspension and reset qualification.

For changing complete raster images, `ag_display_lookup_pixels` copies the latest fixed-shape lookup image into retained CPU storage and defers upload until rendering. Graph/shader/texture resources remain installed; viewport resize is independent. C++ and C# wrappers call the same endpoint. See docs/lookup-pixels.md in the SDK for ownership, bounds and acceptance-versus-upload limits.

`ag_display_submit_stencil` accepts a complete ordered retained recipe on a fixed source raster. Mask coverage/updates/tests and opaque path paint run on D3D11; unmasked replay keeps Direct2D drawing. One selected mask per test, explicit byte values and unsupported combinations are documented in include/ass_graphics/stencil.h and the SDK's docs/stencil.md. The C++ and C# wrappers share the same native renderer. No CPU colour raster precedes this path.

Stencil paint also supports an owned opaque4x4 ARGB8 tile for filled and positive-width stroked paths. `AG_REPLAY_TILE` resources and `AG_STENCIL_PAINT_TILE` select context paint; ordinary colour restores solid paint. Tiles stay anchored to source-raster pixels while geometry moves. A64-byte shader constant buffer supplies colours directly; no full-size tile image or CPU colour raster is generated. See the SDK's docs/tile-paint.md for the descriptor, bounds and qualification scope.

Stencil resource/descriptor preparation has a separate16MiB ceiling inside its existing64MiB counted owner budget. Ordinary replay and the shared resource cache keep their3MiB limits; path/mesh/texture limits and the public ABI are unchanged. See the SDK's docs/preparation.md for disconnected-path stress results and the distinction between preparation and rendering.

The application owns simulator protocols, data acquisition, units, coordinate conversion, physical limits, settings meaning and scene geometry. The DLL contains generic mechanisms. Native API comments in include/ass_graphics define coordinates, bounds and ownership.

For editable paragraphs and prompts, `AG_MULTILINE_EDIT` creates a wrapping native
input with vertical scrolling. Use the existing control C API; Enter/Shift+Enter
policy remains with the host. `AG_EDIT` and `AG_STATUS` retain their existing
public contracts. All text controls now use Windows Rich Edit in plain-text mode;
see [native text controls](docs/native-text.md) and [multiline input](docs/multiline-edit.md).

## Build native Debug and Release

Install Visual Studio 2026 Desktop C++ tools, a Windows SDK including FXC, and CMake 3.25+. The native API floor is Windows 10 1703 because of DirectWrite5; execution on Windows 10 has not been qualified. Windows 11 builds use the system graphics APIs.

Choose an external build/work directory. On the maintained NWITTJE-MAIN workspace, use an actual task-owned O: cleanup lease; no E: toolkit is required. Other machines can choose their own external work directory.

~~~powershell
$env:ASS_GRAPHICS_WORK = 'O:\psx\bin\.work\<owned-task>\graphics'
cmake --preset vs2026-x64
cmake --build --preset debug
cmake --build --preset release
cmake --install "$env:ASS_GRAPHICS_WORK/native" --config Debug --prefix "$env:ASS_GRAPHICS_WORK/install/Debug"
cmake --install "$env:ASS_GRAPHICS_WORK/native" --config Release --prefix "$env:ASS_GRAPHICS_WORK/install/Release"
~~~

No Python, donor checkout or font binary is needed to compile this source-only build. Supply B612 externally before creating a graphics Context. HLSL compiles during the build; full matching PDBs are installed for both configurations. The default build includes native basic, tray and gallery source examples. Set ASS_GRAPHICS_BUILD_EXAMPLES=OFF when only the DLL is needed.

The installed prefix contains bin/ass_graphics_lib.dll, lib/ass_graphics_lib.lib, public headers, CMake exports, symbols, source bindings and licenses. Use separate Debug/Release prefixes and keep their matching files together.

## Native integration

~~~cmake
find_package(AssGraphics 1.18.0 CONFIG REQUIRED)
add_executable(MyTool WIN32 main.cpp)
target_compile_features(MyTool PRIVATE cxx_std_20)
target_link_libraries(MyTool PRIVATE ass::graphics)
~~~

Set CMAKE_PREFIX_PATH to the matching installation prefix. Include ass_graphics/graphics.hpp for move-only C++ RAII classes, or ass_graphics/ass_graphics.h for the C ABI. Deploy the matching native DLL beside the executable and distribute the required notices. The import library, headers and PDB are development/debugging artifacts.

examples/basic.cpp shows a minimal window. examples/tray.cpp adds tray lifetime. examples/gallery.cpp uses synthetic 2D/chart/3D data and controls.

## C# / WinForms

Install .NET 10 SDK to build optional managed assemblies and the source gallery:

~~~powershell
dotnet build examples/ManagedGallery/ManagedGallery.csproj -c Debug --artifacts-path "$env:ASS_GRAPHICS_WORK/managed"
dotnet build examples/ManagedGallery/ManagedGallery.csproj -c Release --artifacts-path "$env:ASS_GRAPHICS_WORK/managed"
~~~

To deploy one ASS runtime DLL, compile binding source into your own .NET 10 Windows x64 application:

~~~xml
<PropertyGroup>
  <TargetFramework>net10.0-windows</TargetFramework>
  <AssGraphicsUseWinForms>true</AssGraphicsUseWinForms>
  <AssGraphicsPackage>C:\path\to\matching\install\Release</AssGraphicsPackage>
</PropertyGroup>
<Import Project="$(AssGraphicsPackage)\bindings\Ass.Graphics.Source.props" />
~~~

The import includes the native DLL in build/publish output. Omit AssGraphicsUseWinForms for core bindings alone. Alternatively reference the optional Ass.Graphics and Ass.Graphics.WinForms assemblies; do not also import their source. Managed applications retain their normal .NET runtime requirements.

## Ownership and update rules

Create UI objects on the owning UI thread. Keep Context and caller-owned parent HWNDs alive until their children are disposed. Destroy C++ wrappers or dispose C# objects on that same UI thread. Stop/join producers before destruction, and defer destruction from callbacks until the callback returns. Callbacks must not throw across the ABI.

Only documented canvas/chart/status snapshot submissions are worker-safe. They retain bounded latest snapshots; acquisition history belongs to the application. Submit arrays in batches. Mesh, camera, window/control and export operations use the owning thread. GPU readback/export is synchronous and belongs outside a live rendering loop.

Opaque C handles have explicit ownership. No STL objects, exceptions or allocator ownership cross the ABI. Never free a borrowed library resource in the application. A consumer's CRT setting is independent of the DLL's static CRT.

## Scope and licenses

Scene is a small engineering renderer: no scene graph, model importer, material system, geodesy, physics or transparent-object sorting. Chart renders supplied data and validity; it is not a telemetry database. Settings does not migrate a donor application's schema. Existing projects are not migrated by this repository.

B612 binaries are not embedded or redistributed in this SDK or source tree. Obtain the upright proportional B612-Regular.ttf and B612-Bold.ttf from https://github.com/polarsys/b612 (not B612 Mono or italic variants). The retained upstream attribution and SIL Open Font License are in licenses/B612-OFL.txt. licenses/NOTICE.txt covers attribution and the in-house source's proprietary status. No new open-source license is granted merely by publishing this repository.

This source publication does not establish Windows 10, physical mixed-monitor, simulator or hardware acceptance, and makes no new performance claim.

Ordered integer materials use the additive ordered.h / ordered.hpp API and Ordered.cs source bindings. This explicit FL11.1/ROV lane has no automatic software fallback; desc.warp selects WARP diagnostics deliberately. CPU acceptance, actual submission and GPU completion are distinct; the last completed image remains on candidate rejection. See docs/ordered-materials.md in the SDK for trusted shader bindings, logical-part coverage, ownership, limits and measured qualification.

Version 1.6.1 creates complete source targets when an ordered effect graph is installed before the first render, including initially hidden child windows. Existing populated sources stay shared across graph changes, resize and zero-sized output suspension. A device reset recreates the source from the retained recipe. See docs/ordered-initialization.md in the SDK.

Version 1.6.1 also adds sample-correlated display timing through timing.h / timing.hpp and the C# Timing extension. The legacy GPU metric now includes ordered rendering. Source GPU, graph/output GPU, CPU submission, CPU Present and independent CPU admission scopes remain distinct; sequence/flags distinguish new material submissions from cached viewport redraws. Collection stays nonblocking. See docs/display-timing.md in the SDK.

Version 1.6.3 adds ordered_images.h / ordered_images.hpp and OrderedImages.cs. Create immutable R32_UINT image handles outside the frame loop, create a trusted contract 2 program using ordered_images_contract.hlsl, and submit with two explicit image slots. Existing FILL/STROKE coverage, clipping, masks, integer planes and draw ordering apply to image samples. The caller defines source coordinates, bounds treatment and packed-channel arithmetic. No per-pixel path expansion, automatic decoding or per-frame image upload is performed. Accepted/pending scenes retain image data after handles are released; device reset reconstructs from the copied pixels. Contract 1, its public headers and previous SDKs remain available. See docs/ordered-images.md in the SDK for limits, ownership, examples and measurement scope.

Scene 1.15.0 adds opt-in directional sunlight, hemispheric fill and camera-distance fog; see the SDK's docs/scene-lighting.md. Existing rendering stays on its legacy path unless enabled. C, C++ and managed source bindings share the same native renderer.

Scene 1.15.0 also adds independent world-XZ radial fog and a world-up procedural sky gradient. Both are disabled by default. See the SDK's docs/scene-environment.md; terrain data, roughness coloring and gradient normals remain caller-owned.

Scene 1.15.0 adds opt-in vertex fog: alpha carries an interpolated fog amount and output becomes opaque only in that mode. This supports deformed surfaces without another vertex stream. See SDK docs/scene-vertex-fog.md.

Version 1.18.0 fixes hidden live-status visibility, chart theme pairs and PNG alpha, and bounded Canvas/Chart/Scene device recovery. Transcript formatting skips redundant native applications while retaining its original literal-text style recipe. The additive timing policy in timing.h/timing.hpp and Timing.cs selects Legacy (default), Off, or first/every-N sampling. Off disables diagnostic timestamp work while preserving required rendering/completion submission; it does not disable basic metrics or ordered admission diagnostics. Managed source imports replace the selected native DLL on every build and publish, including --no-build, independently of timestamps. Use the matching SDK headers, bindings, DLL and symbols; consumers opt in independently.


## Native D3D11 integration (1.19 / ABI1)

Include `ass_graphics/d3d11_surface.hpp` for C++ RAII or `d3d11_surface.h` for C.
Use `d3d11_monitors(context)` / `ag_d3d11_monitors` for physical desktop rectangles
and owning adapter IDs. `D3D11Device(context, monitor)` shares its device/immediate
context with other same-adapter owners in the Context. Attach `D3D11Surface` to an
existing per-monitor-aware HWND; the application keeps ownership of that HWND.

Cache precompiled domain shaders and geometry per native device ID/generation.
Begin a frame, bind/render using its borrowed targets, and commit/end it. Internal
scene/depth targets include the requested physical-pixel guard; output/swap buffers
remain exactly client-sized. The frame supplies guard texel size and visible crop.
The caller expands its camera projection and runs its original material/blur code.
No domain renderer or runtime shader compiler is substituted. Defaults are windowed
RGBA8/one-buffer/DISCARD; BGRA8/two-buffer/flip is an explicit alternative.

Draw all views from one application snapshot, then present secondaries at interval0
and one primary at interval1. The raw lane has no automatic paint/render timer or
Present. Positive occlusion results remain visible; device reset invalidates all
view targets and requires rebuilding the caller's bucket for the new generation.
Target resize/reset retains the device. Dispose frames/views/resources on the UI
thread before their Context; host/controller lifetime, layered alpha, fade, triggers
and simulator behavior remain application-owned.

Private-desktop hardware/WARP qualification covers negative/offset/unequal synthetic
panoramas, exact 13-tap caller blur, seam guard bands (maximum channel difference
2/255 versus continuous reference), actual3840x2160/1920x1080 client-sized buffers,
shared same-adapter identities, explicit group Present, layered top-level/child
hosts, resize/reset/minimize/disposal and installed C/C++/C# callers. Warmed raw-frame
loops allocate no ordinary module C++ storage or managed frame-wrapper objects in
the measured checks. Windows10, physical device removal, a second hardware adapter,
visible scanout/fade and optical/IDP acceptance remain unverified. No hardware frame
lock or general speedup is claimed. SDK docs/api.md, scene-projection.md and
deployment.md contain the complete ownership, projection and qualification contract.


## Canvas editing input (1.20 / ABI1)

canvas_interaction.h / Canvas::interaction opts a canvas into hover, captured left/
right drags, raw signed partial wheel and configurable gesture keys. Window::run
routes wheel at the pointer while sibling edits retain focus. One registration owns
the gesture; leave/loss/resize/target failure cancels exactly once. Optional coalesced
FRAME events carry current snapshot/target readiness for a final pending preview,
without polling or an idle timer. Canvas::cancel_interaction covers domain/view
replacement. The application owns hit testing, zoom/pan, geometry, snapping and undo.
Legacy Canvas::input remains available. See SDK docs/canvas-input.md for the complete
C/C++ API, callback lifetime and authored-message/physical-input qualification limits.

Both clean configurations pass38 background test groups, including180 authored
interaction and61 legacy Canvas checks, with installed C/C++/C# compatibility. The
input fixture uses an inactive private desktop at144 DPI; physical mouse/mixed-DPI
and Windows10 remain unverified. SDKs include complete contracts and producer proofs.

Version 1.22.2 enforces restricted-field validation and ASCII uppercase for UI Automation replacements, preserves selections on unavailable/empty paste, and scales swatch disclosures and palette ring gaps in DIPs. Public ABI 1 is unchanged.

Version 1.24 adds explicit same-parent child geometry groups in `layout.h` /
`layout.hpp` and `Layout.Place` managed source bindings. Commit parent containers
before measuring and placing their children. Opaque styled panels erase exposed
old footprints; ordinary content paint remains queued. This reduces live layout
break-up without an atomic screen-frame guarantee. See `docs/api.md` for limits.

Version 1.24.1 completes pending native UI clients after an explicit sibling group,
including dirt inherited from a parent move and rounded edit size changes. Normal
painting reuses ready button images and preserves native text/input state. Clean
targets create no paint work; Canvas/GPU submissions and scalar setters retain their
queued behaviour. See docs/api.md for the presentation-barrier contract.

Version 1.24.2 retains exact clipped edit-frame pixels, avoids full text-format
resets for width-only ordinary single-line edits, and gives styled sliders one
native layout owner with geometry-dependent endpoint probing. Public interfaces
and native input/accessibility stay unchanged. These reduce repeated native work;
they do not make a multi-HWND resize an atomic displayed frame.

Version 1.25.0 adds C/C++ Canvas split-disc batches in the same complete snapshot
as ordinary commands, points and cached paths. Each record supplies local centre,
radius, clockwise diameter angle and two straight RGBA colours; side A is local
+Y after rotation. Either side may be transparent. One ellipse fill applies outer
coverage once, with complementary premultiplied internal antialiasing. Existing
submission semantics and public structure layouts remain ABI1.
