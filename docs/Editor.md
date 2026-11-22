# The Editor (PikzelEd)

PikzelEd is the engine's editor. This document describes how it is put together: how Dear ImGui is hosted and drawn, how a consistent look and feel is kept across panels, how the 3D viewport fits into a 2D layout, and how it works with a project's assets.

```
PikzelEd [<project directory> [scene.pkscene]] [--d3d12]
```

Without a project, the editor starts with the project launcher (see [Choosing a project](#choosing-a-project)).

## Pieces

The editor is split in two. `src/PikzelEd` is the editor program: its panels, viewport, undo history and project handling. `src/PikzelImGui` is a static library holding what any program with an ImGui interface built on the engine needs: the ImGui layer and its renderer backend, the theme and fonts, the standard widgets, and the widgets for described fields. Code inside an executable cannot be linked by another program, so keeping these in a library lets examples and other tools (the `NodeGraph` example's graph editor, a future asset viewer) look and behave like the editor without linking it. `examples/HelloImGui` is the smallest such program: an `ImGuiLayer` over a window and swap chain, and a struct edited through `DrawField`. The engine library itself has no ImGui dependency.

| Type | File | Responsibility |
|---|---|---|
| `Editor` | `PikzelEd/Editor.h` | Owns the window, device, swap chain, project assets, renderers, scene and panels; runs the frame loop; opens, saves and plays scenes. |
| `ImGuiLayer` | `PikzelImGui/ImGuiLayer.h` | The ImGui context, the GLFW platform backend, and the renderer backend. |
| `ImGuiRenderer`, `ImGuiImage` | `PikzelImGui/ImGuiRenderer.h` | Draws ImGui's output with the engine's renderer; makes engine textures drawable by ImGui. |
| `Theme` | `PikzelImGui/Theme.h` | Colors, sizes and fonts, in one place. |
| `Branding` | `PikzelImGui/Branding.h` | Draws the Pikzel mark and wordmark from their geometry. |
| `_lp` | `PikzelImGui/LogicalPixels.h` | Sizes in logical pixels, scaled for the display. |
| `Widgets`, `PropertyTable`, `EditResult` | `PikzelImGui/Widgets.h` | The standard property editors every panel is built from. |
| `DrawField`, `RotationEditor` | `PikzelImGui/FieldWidgets.h` | A property row for a described field of any struct, chosen by its `FieldType`; rotations edited as Euler angles. |
| `GraphEditor`, `GraphHistory` | `PikzelImGui/GraphEditor.h`, `GraphHistory.h` | The node graph editor widget and its undo history (see [NodeGraph.md](NodeGraph.md#the-editor)). |
| `ScopedId`, `ScopedStyle`, ... | `PikzelImGui/Scoped.h` | RAII guards for ImGui's push/pop pairs. |
| `Panel`, `EditorContext` | `PikzelEd/Panels/Panel.h` | A dockable window; the state panels share (scene, selection, undo history, assets). |
| `AssetBrowserPanel` | `PikzelEd/Panels/AssetBrowserPanel.h` | The project's sources and their assets; import settings; dragging models into the scene. |
| `GraphPanel` | `PikzelEd/Panels/GraphPanel.h` | Graph files open in tabs, each edited with the graph editor, with its own undo history. |
| `ClipViewerPanel` | `PikzelEd/Panels/ClipViewerPanel.h` | Plays one clip on its model in a preview scene of its own; scrubbing, stepping, and editing the clip's events. |
| `RagdollEditorPanel` | `PikzelEd/Panels/RagdollEditorPanel.h` | Edits one ragdoll file: fitting it to a skeleton's meshes, its bones, shapes and limits, and its relaxed pose; previewed on characters in the viewport. |
| `AddRagdollLines` | `PikzelEd/PhysicsDebugLines.h` | Draws ragdoll shapes and joint limits in the viewport, from the skeleton's pose. |
| `UndoHistory`, `EntityEditRecorder` | `PikzelEd/UndoHistory.h` | Undo and redo steps, as before-and-after entity snapshots; turning in-place edits into steps. |
| `CreateEntity`, `DeleteEntity`, `ReparentEntity` | `PikzelEd/EntityEdits.h` | Creating, deleting and reparenting entities, each as one undo step. |
| `ViewportPanel` | `PikzelEd/Panels/ViewportPanel.h` | Renders the scene off screen and shows it; drives the camera. |
| `SelectionOutline` | `PikzelEd/SelectionOutline.h` | Draws an outline around the selection in the viewport. |
| `HierarchyPanel` | `PikzelEd/Panels/HierarchyPanel.h` | The entity tree; sets the selection; creates, deletes and reparents entities. |
| `ConsolePanel` | `PikzelEd/Panels/ConsolePanel.h` | Shows messages logged to the app logger; compiler errors open their file at the error. |
| `ScriptsPanel` | `PikzelEd/Panels/ScriptsPanel.h` | The project's C# source files and the classes they declare; New Script; opening them in the code editor. |
| `ScriptProject` | `PikzelEd/ScriptProject.h` | The project's Scripts folder: building it, finding its source files and classes, adding scripts. |
| `CodeEditorSettings`, `OpenInCodeEditor` | `PikzelEd/CodeEditor.h` | Opening a file at a line, or a project, in the user's chosen code editor (see [Scripting.md](Scripting.md#editing-scripts)). |
| `InputPanel` | `PikzelEd/Panels/InputPanel.h` | Shows the game's input actions and devices live (see [Input.md](Input.md#in-the-editor)). |
| `PropertiesPanel` | `PikzelEd/Panels/PropertiesPanel.h` | Shows and edits the selected entity's components. |
| `EditorCamera` | `PikzelEd/EditorCamera.h` | The viewport camera, which orbits or flies; independent of ImGui. |
| `FileDialogs`, `FileFilter` | `PikzelEd/FileDialogs.h` | The operating system's open, save and folder dialogs. |
| `ProjectLauncher` | `PikzelEd/ProjectLauncher.h` | The window for choosing a project when none is given: recent, new, or browsed for. |
| `RecentProjects` | `PikzelEd/RecentProjects.h` | The projects opened lately, kept in `RecentProjects.json` next to the executable. |

## A client of the engine

The editor is a separate executable that links the engine library, as a game would. The engine has no dependency on the editor or on ImGui: the runtime still builds and runs without either. The editor uses only the engine's public interfaces, with one exception: `Window::GetGlfwWindow()`, which ImGui's GLFW platform backend needs. That accessor is marked "platform internal", like the renderer's NRI accessors.

Three small additions to the engine came with the editor, each useful beyond it:

- `SceneRenderer` can render into any color and depth target, not just the swap chain's back buffer, and can be created for formats rather than for a swap chain (`SceneRendererSettings`).
- `TextureState::ColorAttachment`, for textures that are rendered into and later sampled.
- `Texture::Upload`, to replace a texture's contents (used for ImGui's font atlas).

## Immediate mode, and why there is no retained layer

Dear ImGui is an immediate-mode UI: there is no tree of widget objects. Each frame, code calls `ImGui::DragFloat("Intensity", &light.Intensity)`, and that call both draws the control and reports whether it changed. The UI is a function of the program's state, re-run every frame, so it can never be out of step with that state.

A retained-mode layer on top of ImGui (widget objects that persist, are laid out, and synchronise with data) was considered and rejected. It would give the UI two sources of truth, its own widget tree and ImGui's internal state, and the synchronisation between them is a source of bugs that immediate mode exists to avoid. The things a retained layer is usually wanted for have more direct solutions:

| Want | Answer here |
|---|---|
| A consistent look | One theme for all colors and sizes; standard widget functions. |
| Generic property editing | Component reflection driving the standard widgets (below). |
| Undo and redo | Snapshots of the data before and after each edit (below), not widget state. |
| Saved layouts | ImGui docking, saved to `PikzelEd.ini` next to the executable. |

If the editor ever needs what retained-mode toolkits are good at (complex data binding, animated transitions, styling cascades), the right move is a different UI library, not one built on top of ImGui.

## Look and feel

Consistency comes from conventions captured in code, not from abstraction:

**Theme.** `Theme::ApplyStyle()` fills ImGui's global style, so ImGui's own widgets match. What the style has no slot for (axis colors, muted text, warnings) is named in `Theme`, and editor code uses those names, never literal colors. Colors are written in sRGB, as in any color picker.

Sizes are written in logical pixels with the `_lp` literal, in the theme and in panels alike. See "Display scaling" below.

**Branding.** The accent, which marks selection, focus and active controls, is the indigo of the Pikzel mark (see `docs/branding/README.md`), and the mark's colours are named in `Theme` alongside it. Coral, the mark's other colour, is kept out of the interface's states: it is too close to the X axis red. The launcher shows the wordmark across its top, and the editor's menu bar starts with the mark. Both are drawn with ImGui's draw list straight from the SVGs' polygons (`Branding::DrawMark`, `Branding::DrawWordmark`), so they are sharp at any display scale with no SVG rasteriser and no texture. Where faces of the cube meet, ImGui's anti-aliasing would let the background show through as a faint seam, so the cube's outline is filled first and its faces drawn over it.

On Windows the executable and its windows get the mark as their icon from `src/PikzelEd/Resources/PikzelEd.ico`, embedded by `PikzelEd.rc` under the name `GLFW_ICON`, which GLFW looks for when it registers its window class, so no code sets it. The `.ico` is generated from the SVGs by `docs/branding/make_icon.py`, with each size drawn from the geometry rather than scaled down from the largest; at 16 pixels it uses the flat, pixel-snapped mark.

**Fonts.** Interface text is Noto Sans, a proportional font designed for screen text. Its digits are all the same width, so a number being dragged in the properties panel does not shift sideways as its digits change. Console messages are Cascadia Mono, a monospaced font (`Theme::GetMonoFont()`, drawn with a `ScopedFont`). Both are under the SIL Open Font License and are kept in the repository, in `src/PikzelImGui/Resources/Fonts` with their licences and where they came from. They are not downloaded at build time because neither project publishes a font on its own: Cascadia's release is a 150 MB archive of every weight and format. The build copies them to a `Fonts` folder in the shared runtime output directory, next to every executable, as it does with shaders.

**Icons.** The editor's icons are [Phosphor](https://phosphoricons.com)'s, an MIT-licensed family of about 1,500, kept with the other fonts and imported, with the headers that name them, by `tools/import_phosphor.py`. Phosphor comes in several weights, and two are used.

- The regular weight is merged into Noto Sans (`ImFontConfig::MergeMode`), so an icon is a character like any other, and goes wherever text does: `ImGui::MenuItem(PKZL_ICON_FLOPPY_DISK " Save Scene")`. The `PKZL_ICON_` names in `PikzelImGui/Icons.h` are macros, rather than constants, so that they join a label at compile time. Every icon is given at least an em of width, so the labels of a menu line up whatever their icons' widths, and is moved down slightly to centre it on Noto Sans's capitals rather than on its own em. Menus, buttons, panel tabs and the asset tree use these.
- The duotone weight draws each icon as two glyphs on top of each other: a background, the shapes to fill, and the outlines over it. In CSS, Phosphor draws the background at 20% of the outline's color; here it is drawn in the accent (`Theme::IconBackground`), which gives the icons the brand's indigo, and sets them apart from the flat, single-color icons of most tools. A two-glyph icon cannot go in a label, so these are drawn by `Widgets::IconButton`, `Widgets::Icon` and `Widgets::DrawIcon`, from the constants in `PikzelImGui/DuotoneIcons.h`, in a font of their own: their code points are the same as the regular weight's. They are for icons that stand alone and are drawn larger: the play controls, the viewport's toolbar, the clip viewer's transport, and the pencil beside an editable heading. At text size, the faint fill would read as a smudge.

Panels give their icon to `Panel`'s constructor, and their window title becomes the icon, the name, and `###` and the name. ImGui identifies a window by what follows `###`, so the window's ID, and its saved place in the layout, do not depend on the icon. Code that finds a panel's window by name, such as `DockBuilderDockWindow`, uses `###` and the name.

**Widgets.** Panels build property editors from `Widgets::*` rather than raw ImGui calls. Each property is a row of a `PropertyTable`: a muted label on the left, the value filling the right. `Widgets::Vec3` draws X, Y and Z in the axis colors, and clicking an axis label resets it. `Widgets::Angle` stores radians and shows degrees. `Widgets::LinearColor` edits linear colors (such as a light's) in sRGB, so the swatch looks right. Raw ImGui is still fine for layout and one-off controls, such as the viewport's overlay.

**EditResult.** Every widget returns an `EditResult`. It converts to `bool` for "did the value change", and also says when an edit started and finished. A drag changes the value every frame, and `isStarted` and `isFinished` mark where it begins and ends. (Undo finds the ends of an edit another way; see [Undo and redo](#undo-and-redo).)

**Scoped guards.** `ScopedId`, `ScopedStyle`, `ScopedColor` and `ScopedDisabled` push in their constructor and pop in their destructor. A forgotten pop is one of the most common ImGui mistakes, and with these it cannot happen.

## Display scaling

High-DPI displays are usually run at a scale setting (150% on a 4K monitor, say) so that text and controls are a comfortable physical size. The window reports that setting as its content scale (`Window::GetContentScale`: 1.5 at 150%), and the editor follows it in these places:

- **The window.** `WindowSettings::isScaledToMonitor` (on by default) multiplies the requested size by the content scale, so a 1440x810 window is 2160x1215 pixels at 150%. PikzelEd opens maximized, and uses that size when restored. GLFW also resizes the window when it moves to a monitor with a different scale.
- **Sizes.** ImGui works in physical pixels, so every size the editor gives it is written in *logical* pixels (the size at 100%) with the `_lp` literal, which multiplies by the content scale: `ImGui::SetNextItemWidth(60_lp)` is 90 pixels at 150%. Results are rounded to whole pixels, so frame edges stay crisp. Sizes that come from ImGui (`GetFrameHeight()`, `GetContentRegionAvail()`, the style) are already physical and are used as they are.
- **The style.** `Theme::ApplyStyle` builds the style from scratch with every size in `_lp`, including those left at ImGui's defaults, which are for 100%. `ImGuiLayer::BeginFrame` checks the content scale every frame and rebuilds the style when it changes. ImGui's `ImGuiStyle::ScaleAllSizes` is not used: it multiplies whatever the sizes currently are and truncates the results, which is harder to reason about than writing each size once, in the units it was designed in.
- **Text.** Font sizes are the one exception to `_lp`: they are given at 100%, and ImGui scales them by `style.FontScaleDpi`. Glyphs are rasterised on demand at the final size, so text is sharp rather than enlarged, and nothing needs rebuilding when the scale changes. `_lp` reads its scale from `FontScaleDpi` too, so text and sizes always agree.
- **Pixels.** On Windows, GLFW makes the process per-monitor DPI aware, and ImGui's coordinates are physical pixels. On macOS they are scaled units, and `DisplayFramebufferScale` converts them to pixels: the renderer uses it for clip rectangles, and the viewport for its texture size, so the scene is always rendered at one texel per pixel.
- **The saved layout.** ImGui records window and dock node positions and sizes in physical pixels. `ImGuiLayer` reads and writes `PikzelEd.ini` itself (ImGui's `io.IniFilename` is null), dividing those values by the content scale when saving and multiplying when loading, so the file is in logical pixels and a layout saved at 150% comes back in the same proportions at 100%. Table column widths need nothing: ImGui saves the font size they were measured at and rescales them itself.

When the scale changes while the editor runs, the style follows at once, but ImGui does not resize panels that already exist. The layout keeps its pixel sizes, and is saved using the scale it was loaded at, so it is restored in proportion on the next start.

## Drawing ImGui with the engine's renderer

ImGui draws nothing itself. Each frame it produces `ImDrawData`: vertex and index lists, and commands that each draw a range of triangles with a texture and a clip rectangle. A *renderer backend* turns that into GPU work.

ImGui ships backends for each graphics API, and NRI has one too. `ImGuiRenderer` is written instead against the engine's own `Pipeline`, `Buffer`, `Texture`, `DescriptorSet` and `CommandList`. That keeps NRI out of the editor entirely, makes the editor one more client of the renderer's public interface, and is short enough to read in one sitting. It shows how a 2D UI maps onto a GPU:

- One pipeline: alpha blending, no culling, no depth test, a vertex layout matching `ImDrawVert`.
- Push constants map ImGui's pixel coordinates to clip space.
- Vertex and index buffers are host-writable and exist once per frame in flight, growing when a frame needs more.
- Each draw command sets a scissor rectangle and, if its texture differs from the last, binds that texture's descriptor set.

**Textures.** Since version 1.92, ImGui rasterises font glyphs on demand, at whatever sizes are used, so the font atlas grows while the program runs. The backend handles ImGui's texture requests (`ImGuiBackendFlags_RendererHasTextures`): create, update, destroy. Updates are rare, so they drain the GPU and upload the whole atlas again (`Texture::Upload`) rather than copying just the changed rectangles into a texture that frames in flight are reading. Destroyed textures' descriptor sets are kept for reuse, because sets are never returned to the device's pool.

An `ImTextureID` is the address of the `DescriptorSet` that binds the texture. `ImGuiImage` wraps such a set for any engine texture, which is how the viewport's image is drawn.

**sRGB.** The back buffer is sRGB, so the GPU encodes the shader's output as if it were linear. ImGui's colors are sRGB values, so the vertex shader decodes them to linear first. Blending then happens on linear values, unlike ImGui's own backends, so anti-aliased text looks slightly heavier. See `ImGui.slang`.

## The viewport

The scene is rendered off screen into a texture the size of the viewport panel, and the panel draws that texture as an ImGui image. Each frame has two steps, because ImGui decides layout while the UI is built, but GPU work is recorded only once a frame begins:

1. While the UI is built, `ViewportPanel::OnImGui` works out the panel's size, recreates the textures if it changed, places the image, draws the transform gizmo, and handles camera input and clicks.
2. In the frame, `ViewportPanel::Render` renders the scene into the texture, outlines the selection (see [The selection outline](#the-selection-outline)), and, after a click, runs the entity id pass (see [Picking](#picking)).

```
BeginFrame (ImGui)  ->  build UI  ->  UpdateWorldTransforms  ->  SwapChain::BeginFrame
   ->  ViewportPanel::Render: color texture ShaderResource -> ColorAttachment, render scene, outline selection, -> ShaderResource
   ->  ImGuiLayer::Render: draw the UI (sampling the viewport texture) into the back buffer
   ->  SwapChain::EndFrame
```

One color texture serves every frame in flight. The barriers order this frame's rendering after the previous frame's sampling, as they do for shadow maps. Resizing the panel waits for the GPU to go idle before replacing the textures. That stalls the CPU while dragging a splitter, but avoids a queue of resources waiting to be destroyed, which the editor does not need yet.

Camera input comes from an invisible button covering the panel. Once a drag starts there, the button stays active even if the cursor leaves the panel, so the camera keeps turning. `EditorCamera` takes plain deltas (`CameraInput`), not ImGui state, so it can be used and tested without the UI.

**The camera.** `EditorCamera` is placed by a target point it looks at, a distance from that point, and yaw and pitch angles. It moves in two ways:

| Input | Action |
|---|---|
| Left drag | Orbit around the target |
| Middle drag | Pan: move the target across the view |
| Wheel | Zoom toward or away from the target |
| Right drag | Fly: look around from where the camera is |
| Right button + W/A/S/D | Fly forward, left, back, right |
| Right button + Q/E | Fly down, up |
| Right button + Shift | Fly faster |
| Right button + wheel | Change flying speed |

Orbiting suits looking at an object. On its own it gets stuck inside a large scene such as Sponza: each wheel notch moves a fixed fraction of the remaining distance to the target, and panning moves the target at a speed proportional to that distance, so close to the target both slow to nothing. Two things fix this. Zooming in stops at a minimum distance, and further notches push the target ahead of the camera, so the wheel always moves it forward. Flying, as in most editors, keeps the camera where it is while turning and carries the target along in front of it, so leaving fly mode orbits around a point just ahead. The minimum distance and the starting flying speed are fractions of the distance the scene was framed from, so they suit both small models and large scenes.

## The transform gizmo

The selected entity gets handles in the viewport that move, rotate or scale it when dragged. W, E and R switch between the three, as in most 3D editors, as do the buttons in the viewport's overlay; the overlay also switches the handles between the world's axes and the entity's own. Holding Ctrl snaps: moves to steps of 0.25 units, turns to steps of 15 degrees, and scales to steps of 0.1.

The gizmo is ImGuizmo's. Drawing handles at a constant size on screen, finding the one under the mouse, and projecting a drag onto an axis or plane that may be nearly edge-on to the camera are fiddly to get right, and none of it is engine technology the editor gains anything by reimplementing. ImGuizmo is immediate mode like the rest of the editor, and is given the same view and projection matrices the scene is rendered with, so the handles sit exactly on the entity. Its matrix layout (16 floats, row after row, translation last) is RTM's row-vector layout, so the matrices pass through unchanged; and it copes with the engine's reversed-Z projection and infinite far plane.

**From a world matrix back to a Transform.** ImGuizmo edits a world matrix. The scene stores a `Transform` relative to the parent, split into translation, rotation and scale. `TransformGizmo` converts both ways:

1. The entity's world transform comes from `Scene::ComputeWorldTransform`, which combines the `Transform`s down the hierarchy, rather than from `WorldTransform`, which is only updated after the UI is built and may lag behind an edit made earlier in the frame. ImGuizmo is given its matrix.
2. After a drag, the part the operation changed is read from the new matrix into the world transform: the translation when moving, the rotation when rotating, the scale when scaling.
3. The world transform is expressed relative to the parent with `RelativeTransform` (see [Scene.md](Scene.md#world-transforms)), and only the part the operation changes is written into the entity's `Transform`.

Writing back only one part matters because the other two come back equal only up to rounding, and writing them on every frame of a drag would, for example, change a moved entity's scale from 1 to 0.9999999. Reading a part from the matrix also involves a choice: a mirror can be put on any axis. When rotating, the axes are divided by the scale the entity already has, sign included, and `TransformFromMatrix` takes the rotation from what is left. When scaling, each axis's new length becomes its scale, keeping the old sign.

None of this approximates. The scene combines transforms so that a world transform always has perpendicular axes, even under a parent with non-uniform scale, so the matrices ImGuizmo is given and returns are always exact `Transform`s, and going back to the parent's space undoes each part separately rather than multiplying by an inverse matrix. Under the usual matrix product, rotating a child of a stretched parent would produce *shear*, which no `Transform` can store, and the gizmo would have to settle for the nearest one, so the child would drift as it was dragged. Under a parent with a zero scale on some axis, nothing can move the child along that axis, and the gizmo leaves its translation and scale on that axis alone.

**Sharing the mouse with the camera.** The viewport's camera listens to an invisible button covering the panel, and ImGuizmo only starts a drag when no ImGui item is hovered: it draws into the window but is not an ImGui item, so it cannot take part in ImGui's usual arbitration of the mouse. So while the mouse is over a handle the button is left out of that frame, and a click there reaches the gizmo alone. ImGuizmo reports hovering a frame late, so a handle takes over the mouse a frame after the cursor reaches it, which is too short to notice. While the camera is being dragged, the gizmo is drawn but ignores the mouse.

A drag of the gizmo changes the `Transform` every frame, and is recorded for undo as one step when it ends (see [Undo and redo](#undo-and-redo)).

## Picking

Clicking an entity in the viewport selects it; clicking empty space clears the selection. A left click counts only if the mouse did not stray past ImGui's drag threshold while the button was held, so orbiting the camera never changes the selection.

**Finding what is under the mouse.** There are two usual ways. One casts a ray from the camera through the mouse and intersects it with every mesh's triangles on the CPU. That needs a CPU copy of all the geometry, an acceleration structure (a bounding volume hierarchy) to be fast in a large scene, and a CPU repeat of anything the GPU does to vertices, such as skinning once characters animate. The other asks the GPU, which already knows exactly what it drew: render each entity's id instead of its color, and read back the pixel under the mouse. Pikzel does the second. It needs no extra data, and it picks exactly what is visible, including through the holes in cut-out materials.

`SceneRenderer::RenderEntityIds` draws every mesh into an `R32Uint` texture, writing the entity's handle plus one, so that the cleared value 0 means "nothing". It reuses the shadow pass's vertex shader, since it too needs only positions and texture coordinates, with the camera's view-projection in place of a light's; its fragment shader tests cut-out alpha and returns the id. Blended surfaces are drawn as if opaque, so clicking a window picks the window. The pass runs only on the frame after a click, and a one-pixel scissor rectangle around the mouse means only that pixel is shaded: the cost is little more than transforming the vertices.

**Getting the result back.** The CPU cannot read GPU memory the moment a command is recorded: the frame has not run yet, and the GPU runs a frame or two behind. Waiting for it (`WaitIdle`) would stall the editor for a frame on every click. Instead:

1. The clicked pixel is copied (`CommandList::CopyTextureToBuffer`) into a small host-readable buffer, one per frame in flight.
2. When that in-flight slot comes round again, `SwapChain::BeginFrame` has already waited for the GPU to finish the frame that used it, so `ViewportPanel::Render` reads the buffer then (`CollectPick`).
3. The next time the UI is built, the selection changes to the entity found.

The selection therefore changes two or three frames after the click, which is too short to notice, and nothing ever waits for the GPU. The same pattern suits any small GPU result the CPU needs: occlusion query counts, GPU timings, or the depth under the mouse.

The id is turned back into an entity with `Scene::FindEntityByHandle`, which checks that the entity still exists: a handle includes the entity's version, so if it was destroyed between the click and the readback, nothing is selected rather than whichever entity took its slot.

Clicking picks the entity whose mesh was hit, which for an imported model is the node inside it rather than the model's root. Selecting the root, or cycling up the hierarchy with repeated clicks, can come later if it proves useful.

## The selection outline

The selected entity is outlined in the viewport, in orange, with its children: selecting an imported model's root outlines the whole model. The outline follows the entity's silhouette and shows through anything in front of it, so a selection hidden behind something else can still be found.

It takes two passes, both after the scene is rendered:

1. `SceneRenderer::RenderEntityMask` draws only the selected entities' meshes into an `R32Uint` mask, nonzero where they cover a pixel. It is the picking pass over the whole image, with every other mesh skipped, so nothing hides the selection. It reuses the viewport's depth buffer, which the scene no longer needs.
2. `SelectionOutline.slang` runs over every pixel of the viewport's image. A pixel outside the mask, but within the outline's width of a pixel inside it, is blended towards the outline color. The distance to the nearest inside pixel fades the outline's outer pixel, so its edge is smooth rather than stair-stepped.

**Why a mask.** The common alternative uses the stencil buffer: draw the selection, marking its pixels, then draw it again, pushed outwards along its normals, only where nothing is marked. It needs no extra texture, but pushing vertices along normals splits hard edges apart and gives thin parts uneven outlines, and the width is in world units, not pixels, unless the vertex shader corrects for distance. The renderer has no stencil support either. The mask gives an outline of even width in screen space, whatever the mesh, and needs only the picking pass and a small shader.

**Cost.** The mask pass draws only the selection. The outline pass reads up to (2w + 1)² mask texels per pixel, 25 for the default 2 pixel width, which is negligible at editor resolutions. Wide outlines would want a jump flood instead, which finds every pixel's nearest inside pixel in log₂(w) passes. Neither pass runs when nothing is selected.

The width is 2 logical pixels, scaled by the display scale like the rest of the UI (see [Display scaling](#display-scaling)).

## Panels and shared state

A `Panel` is a dockable ImGui window with a name and an open flag that the View menu toggles. Panels never talk to each other. They share an `EditorContext`, which holds the scene, the current selection, the component registry, the undo history and the project's assets: the hierarchy writes the selection, the properties panel reads it. A panel can be added, removed or studied on its own.

**Revealing the selection.** The selection can change without the hierarchy's involvement, by picking in the viewport or adding a model. The hierarchy then opens the selected entity's ancestors and, if the entity is out of view, scrolls to centre it. It notices by comparing the selection with the one it saw last frame, rather than being told: panels share state, not messages, and a selection made while the hierarchy was closed is still revealed when it reopens. Selections made by clicking in the hierarchy are already in view, and are left alone so the tree does not move under the mouse.

The default layout (hierarchy above properties on the left, the asset browser and console sharing a tabbed area along the bottom, viewport filling the rest, with the graph panel and clip viewer as tabs behind it) is built with ImGui's dock builder when there is no saved layout. The hierarchy, properties and viewport start with their tab bars hidden; the triangle in a panel's corner shows it again. View > Reset Layout gets it back, as does deleting `PikzelEd.ini`.

**The console.** `ConsolePanel` shows what is logged to the app logger (`PKZL_LOG_INFO` and the rest), colored by level, with informational messages in terminal green. It adds an spdlog *sink*, a destination for log messages, to the app logger alongside the one that writes to standard output, and removes it when the panel is destroyed. The sink keeps the most recent 10,000 messages. Messages can be logged from any thread, so the sink guards them with the mutex spdlog's `base_sink` already locks while a message is added, and the panel takes the same lock while drawing. Only the visible messages are drawn (`ImGuiListClipper`), however many there are. The view follows new messages while scrolled to the bottom. The engine's own core logger is not shown: the panel is for the application's messages. A message that starts with a place in a source file, as compiler errors do (`X:\Game\Scripts\Spinner.cs(12,7): error ...`), is parsed for it as it arrives, and is drawn as a link that opens the file there in the code editor (see [Scripting.md](Scripting.md#editing-scripts)).

**The scripts panel.** `ScriptsPanel` lists the C# files in the project's `Scripts` folder and the classes each declares, and opens them in the user's code editor; New Script adds one from a template. It reads the files when the editor builds the scripts (on opening the project, regaining focus and starting play), and on its Refresh button, rather than every frame.

**Iteration and structural changes.** The hierarchy collects root entities before drawing them, so nothing a click does can change the scene's storage during iteration (see [Scene.md](Scene.md)). The same rule will apply when panels can create and destroy entities: they will record commands, applied after the UI is built, rather than changing the scene from inside a loop over it.

**The properties panel** lists components from the `ComponentRegistry` in the `EditorContext`, so it shows every registered component, including ones the editor knows nothing about (see [ComponentReflection.md](ComponentReflection.md)). Each is drawn from its field descriptions by default, one widget per field chosen by its `FieldType` and hint, disabled when the field is not editable (`DrawField`, in `PikzelImGui/FieldWidgets.h`, which other tools such as the graph editor share). The one exception is an entity field (an `Id` with `FieldHint::Entity`, such as a third person camera's target): the shared widgets know nothing of scenes, so the panel draws it itself, as a list of the scene's entities by name that an entity dragged from the hierarchy can also be dropped on. Components whose editing needs more than their fields get a hand-written section instead: `Light` shows only the fields its type of light uses, with units that follow the type, `Transform` resets scale to 1, `Socket` chooses its joint from the parent's skeleton, `Collider` is fitted around the entity's meshes when it is added or its shape changes, or on request, and `CharacterController` is sized to the model when it is added, or on request, with a warning when the model's feet are not at the entity's origin (see [Physics.md](Physics.md#components)). A `Script`'s class (a `String` with `FieldHint::ScriptClass`) is chosen from a list of the script classes in the project's built scripts. Right-clicking a section's header removes the component (except core components, which every entity has), and Add Component lists the registered components the entity does not have.

**Rotations.** The properties panel edits rotations as Euler angles (X, then Y, then Z, about the world axes), but the scene stores quaternions. Several sets of angles describe the same rotation, so converting edited angles to a quaternion and straight back can give a different set, and the fields would jump while being dragged. The properties panel keeps the angles it last showed, and only works them out afresh when the rotation was changed by something else. Generated sections edit every `Quaternion` field the same way.

**Characters in the scene.** Clips play in the editor all the time, as they will in the game, so that characters can be seen moving while a scene is put together; a long frame advances them by at most a tenth of a second. The properties panel's Animator section edits what the scene saves: the graph or clip, the speed and looping. It offers the clips made for the skeleton the Animator plays (those imported with it), then those of other models, which are retargeted to it (see [Animation.md](Animation.md#retargeting)), or takes one dragged from the asset browser, and shows which skeleton that is, and on which entity, but does not choose it: the Animator plays the skeleton at or below it (see [Animation.md](Animation.md#in-the-scene)). The Graph row chooses a graph, from the project's graphs or dragged from the asset browser; with one set, the clip and looping are shown disabled, and once the graph has loaded its inputs are listed below the section, under a heading of their own so that an input named like one of the Animator's fields (Speed, say) is not mistaken for it, with the values the Animator gives them. Those values are part of the Animator, saved with the scene and undone like any other edit; an input the Animator has no value for shows the graph's default, muted, and editing it gives the Animator a value of its own, which *Reset* removes. Values for inputs the graph no longer has (renamed or removed) are listed after the graph's, unused, to be removed, rather than dropped without a word. Removing the Animator leaves the character standing in its rest pose. Root motion is not applied while editing, since moving characters would change the scene being saved and bypass undo: a clip with root motion plays in place. Playing the scene applies it (see [Play mode](#play-mode)).

**The clip viewer.** Looking closely at a clip is done away from the scene. Double-clicking a clip in the asset browser opens it in `ClipViewerPanel`, playing on the model it was imported with: a clip is made for its model's skeleton, so that is the one model it can play on. The viewer builds a private `Scene` holding the model, a sun and a sky, plays the clip with an `AnimationSystem` of its own, and renders it with a `SceneRenderer` of its own into a texture, as the viewport does, with the same orbit, pan and zoom. Nothing in it touches the scene being edited, so pausing, scrubbing and stepping disturb no character there and leave nothing to undo, and its clock keeps running when the scene is paused.

The second renderer is the simplest way to show a second scene. A `SceneRenderer` keeps per-frame state (frame constants, the frame's skinned vertices, shadow maps), so it renders one view of one scene per frame; a second one costs another copy of the previewed model's GPU resources and of the shadow maps, which an editor can afford. Teaching the renderer to draw several views a frame would avoid the cost, and will be worth it once more than a preview needs it (multiple viewports, say). The viewer's renderer is made the first time a clip is opened, so a viewer never used costs nothing.

The viewer plays forwards and backwards, pauses, steps a frame at a time, and jumps to either end, from buttons or the keyboard (Space, the arrow keys, Home and End), at a speed of its own. It changes only its Animator's runtime state, its time and a playback rate that multiplies its speed. Its timeline has two lanes: the clip's frames, with a tick per frame where there is room and a label every second, and above them the clip's events, as flags. Clicking or dragging the timeline scrubs: the clip pauses at the frame under the mouse. Scrubbing passes no events and moves the character by nothing, as a time set is not playback (see [Animation.md](Animation.md#events)). A clip has nothing between its frames but interpolation, so scrubbing snaps to them, unless Alt is held. A clip with root motion plays in place, and the viewer says how far one play of it would move and turn the character, and names the last event played past.

**Clip events** are authored in the viewer. They are kept in the import settings of the model the clip came from, since glTF and FBX cannot carry them, as names and times in seconds. The viewer edits a copy: flags are dragged along the timeline to move them (snapping to frames, as scrubbing does), double-clicking the timeline adds one where it was clicked, *Add Event* adds one at the playhead, and the list below edits their names and times, jumps to one, or removes it. The copy is drawn as it is edited, and saved to the model's `.meta` file and compiled in only on **Apply & Reimport**, as the asset browser applies its settings; **Revert** discards it. Applying writes only the clip's events, leaving the rest of the saved settings as they are, and the asset browser's copy of the settings follows the saved events, so neither panel applies, or undoes, what the other edits. When the compile reloads the model and clip, the viewer builds its preview again and carries on from where the clip was.

## Play mode

The Play button in the middle of the menu bar, Play > Play, or Ctrl+P runs the scene as the game would: gameplay systems run (a player character steers by the input and a third person camera follows it, see [Gameplay.md](Gameplay.md)), characters are moved by their clips' root motion, physics simulates (see [Physics.md](Physics.md)), C# scripts run (see [Scripting.md](Scripting.md#game-scripts)), and AI will run here too when it arrives. The project's scripts are built first, if they changed: if they fail to build, the errors are in the console and play does not start. The frame is the runtime's own: the editor's `World` (see [Scene.md](Scene.md#the-world-running-a-scene)) previews the scene while it is edited and simulates it while it plays, running the same steps in the same order a game will, so a scene behaves the same in the editor as out of it. Stop (the same button, menu item or shortcut) puts the scene back exactly as it was when Play was pressed. Pause, or Ctrl+Shift+P, freezes the scene while it plays, to look around it or inspect it. Step, beside it, or Ctrl+Alt+P (as in Unity), pauses and advances the scene by one frame of 1/60 s, to watch something happen frame by frame. While playing, the Play button becomes a highlighted Stop, the viewport is framed in the accent color, and the title bar says `[Playing]`, so a played scene is not mistaken for the one being edited.

**Capturing and restoring.** When play starts, the editor captures every entity in the scene (`CaptureScene`, see [Scene.md](Scene.md#entity-snapshots)), and when it stops it restores them (`RestoreScene`). The usual alternative is to play a copy of the scene and throw the copy away. Restoring in place was preferred because everything in the editor (the panels' `EditorContext`, the renderer, the selection) refers to the one `Scene`, and because it changes only what playing changed: entities that survived keep their `Entity` handles and their place in storage, so the selection stays selected and the hierarchy panel keeps its order. Entities destroyed while playing are recreated with their `Id`s, and those created while playing are destroyed. The capture is the snapshot the undo history takes of single entities, applied to all of them, so it costs a copy of each entity's registered components: small next to the meshes and textures they refer to, which are shared rather than copied.

**Edits while playing.** The scene can still be edited while it plays, to try things out: the properties panel, the gizmo (through the editor camera; see below) and the hierarchy all work, and Ctrl+Z undoes their edits. Those edits go into a history of their own. Play sets the editing history aside, and Stop brings it back and throws the play history away, so the editing history again matches the scene it refers to. Starting or stopping play waits, like undo, for an edit under way (a drag) to finish, so that it is recorded in the history it began in.

**No saving while playing.** Saving would keep whatever playing did to the scene, which is almost never what is meant: Save Scene and Save Scene As are greyed out, and Ctrl+S says to stop first. Opening or creating another scene ends play, discarding the played scene with the rest.

**Input.** While playing, clicking in the viewport gives the game the mouse and keyboard: the cursor is captured, the UI ignores the mouse, and the editor's shortcuts other than Ctrl+P, Ctrl+Shift+P and F8 are off, and those keys never reach the game. Escape, F8, pausing, stopping or switching windows gives them back. Until then the game sees nothing pressed. The Input panel shows which way input is going. See [Input.md](Input.md#in-the-editor).

**Time.** The scene advances by the time since the last frame, capped at a tenth of a second, as clips do while editing. Paused, it advances by nothing, except a frame at a time when stepped, but is still posed every frame, so edits made while paused show. Clips play while editing too; what playing adds is that the scene is allowed to change as a result. All of this is the world's clock (see [Scene.md](Scene.md#the-world-running-a-scene)), not the editor's.

**The game camera.** While playing, the viewport shows the scene through the active `Camera` entity, as the world's `CameraSystem` decides (see [SceneRenderer.md](SceneRenderer.md#choosing-the-camera)), as the game will, using the camera's own exposure. The grid, the camera frustums and the transform gizmo are left out of that view, since they are editing aids, and the editor camera stays where it was. F8, Play > Editor Camera, or the toolbar's *Game Camera* toggle switches to the editor camera to look around the scene mid-play, and back again, as Unreal's eject does. F8 works while the game has the mouse and keyboard, and switching to the editor camera gives them back, since the editor camera needs the mouse; through it, a click selects as it does while editing, rather than giving the game control. Switching back leaves the mouse with the editor until the viewport is clicked. Each play starts with the game camera. A scene with no camera is seen through the editor camera, and the toggle's tooltip says how to add one. Stopping play clears the cameras pushed while playing (they are the world's runtime state), so the next play starts from the primary camera. When a scene has several cameras and not exactly one is marked Primary, the properties panel warns over each camera's fields.

Cameras have no mesh, so they cannot be seen or clicked in the viewport. Through the editor camera, every camera's frustum is drawn instead, out to a metre in front of it, with a triangle over its top edge to show which way is up; the selected camera's is drawn in the accent color. Its shape uses the viewport's aspect ratio, which is what the game would use in a window of that size. Select a camera in the hierarchy to move it with the gizmo.

**Camera preview.** While a camera is selected and the scene is seen through the editor camera, an inset in the bottom-right corner shows the scene through it, named after the camera, at a quarter of the viewport's size. It has the viewport's aspect ratio, which is what the camera would show in a game window of that shape, and uses the camera's own exposure, with no grid, frustums or outline. It is a second view of the same scene in the same frame, rendered by the same `SceneRenderer` (see [SceneRenderer.md](SceneRenderer.md#several-views-per-frame)), so it costs a second pass over the scene, shadows included, but no second copy of the scene's assets.

Running the game in a window of its own and a fixed time step belong with the systems that need them.

## Undo and redo

Edit > Undo and Redo, or Ctrl+Z and Ctrl+Y (or Ctrl+Shift+Z), step back and forth through edits made in the properties panel, with the gizmo, in the hierarchy, and by importing models. The menu names the step ("Undo Move Lamp"), and undoing or redoing selects the entity it changed. The history holds the last 256 steps, and is cleared when another scene is created or opened.

**Snapshots rather than commands.** The usual design is the command pattern: a class per kind of edit (set a field, add a component, import a model), each knowing how to apply and reverse itself. `UndoHistory` instead records, for each step, the state of every entity it changed before and after, as `EntitySnapshot`s (see [Scene.md](Scene.md#entity-snapshots)): copies of the entity's registered components, its `Id` and its parent's `Id`. Undo restores the "before" snapshots, redo the "after" ones; a missing "before" means the step created the entity, and a missing "after" that it destroyed it. The reasons:

- **One mechanism for every edit.** Field edits, renames, added and removed components, gizmo drags and imports all become the same thing, and a new kind of edit (deleting or reparenting entities) needs no new command class and no hand-written inverse to get wrong.
- **It fits immediate mode.** ImGui widgets and ImGuizmo write straight into the values they are given, so edits happen before any code could wrap them in a command. Capturing state around them needs no change to the widgets.
- **It works for any registered component**, including a game's own, through the registry's `copy` and `assign` functions (see [ComponentReflection.md](ComponentReflection.md)).

The cost is memory: a step holds whole copies of the entities it changed, rather than one field's old and new values. Components are small and hand edits touch one entity, so this is little; an import's step holds a copy of every entity in the model, but not its meshes, which stay uploaded.

Steps name entities by `Id`, not `Entity` handle. Undoing an import destroys its entities and redoing recreates them, and the recreated entities may land in different storage slots, which would invalidate any handle a later step held. Their `Id`s are the same, so the steps after stay valid.

A step is applied in two passes: first every entity with a state on the side being restored is restored, in the step's order, which is parents before children; then every entity without one is destroyed, children first. Restoring in order is what lets undoing a deletion recreate a subtree, since a child can only be recreated under a parent that already exists.

## Editing the hierarchy

Right-clicking an entity in the hierarchy offers to create a child of it or delete it; right-clicking empty space creates a root entity. Edit > Create Entity creates a root entity too. The Create Primitive submenus, in Edit and in both of the hierarchy's right-click menus, create a box, sphere, capsule, cylinder, cone, torus, plane or ramp: an entity with a built-in mesh and a matching static collider (see [Physics.md](Physics.md#components)). Each creation is one undo step. The Delete key, or Edit > Delete, deletes the selection wherever the focus is (a text field being typed in keeps the key for itself). Deleting an entity deletes its descendants.

Dragging an entity onto another makes it that entity's last child; dragging it onto empty space makes it a root. An entity cannot be dropped onto itself or its own descendants, which would make the hierarchy a cycle: those nodes do not highlight, and show a "not allowed" cursor. The whole window is also a drop target, for "make it a root", and ImGui gives an overlapping drop to the smallest target, so a node wins over the window behind it. A node that rejects the entity still claims the drop, or it would fall through to the window and the entity would become a root. The drag carries the entity's `Id`, not its handle.

A reparented entity keeps its place in the world, as in most editors: its world transform is taken from its old place and expressed relative to its new parent with `RelativeTransform`. `Scene::SetParent` alone keeps the local `Transform` instead, and the entity would jump. The result is exact under any parent, because the hierarchy never shears (see [Scene.md](Scene.md#world-transforms)), so moving an entity under a stretched parent and back leaves it as it was. The one exception is a parent with a zero scale on some axis, which flattens everything under it: the translation and scale on that axis are kept as they were. An entity attached to a joint (a `Socket`) is the other: it keeps its offset from the joint, so that a sword dragged onto another character lands in the same hand rather than staying where it was. Onto a character of another skeleton, the socket's joint is mapped through the joint map and its offset corrected for the other rig's joint axes, size and rest pose, in the same undo step (see [Animation.md](Animation.md#sockets-on-another-rig)).

Each of these is one undo step (`PikzelEd/EntityEdits.h`), taken in one go rather than by `EntityEditRecorder`, since the action is over as soon as it is made. A reparent step holds only the moved entity, because its descendants are relative to it and do not change; a deletion holds the whole subtree.

The tree is drawn from inside `Scene::ForEachChild`, which must not see the hierarchy change, so the panel notes what was asked for and makes the edit once the tree is finished.

Siblings cannot be reordered: the scene keeps no sibling order of its own yet, and an entity given a new parent always becomes its last child. Undoing a deletion or a reparent likewise puts the entity back as its parent's last child.

**Recording in-place edits.** By the time a widget reports a change, the old value is gone. `EntityEditRecorder` therefore captures the selected entity's state before the panel draws, every frame, for as long as no edit is under way; for one entity that is a copy of a few components, which costs nothing measurable. When an edit finishes, the state captured before it and the state now become one step. An edit is under way while any widget is held (a drag, a text field being typed in), or, for the gizmo, while ImGuizmo reports a drag, so a drag lasting a hundred frames is one step. Single-click edits, such as checkboxes and menu items, finish in the frame they happen. This asks whether any item is active rather than using each widget's `isStarted` and `isFinished`, because clicking a field without changing it starts an edit that never reports finishing, and because the panel's own actions (Add Component, Remove Component) are not widgets with an `EditResult`.

Undo and redo are ignored in the middle of an edit, which has not been recorded yet: undoing underneath it would restore an earlier state that the edit, once recorded, would then overwrite. While a text field has focus, Ctrl+Z goes to the field's own undo, since the editor's shortcuts use ImGui's global route, which only gets keys that no focused item claims.

## Choosing a project

Started without a project, PikzelEd shows a small launcher window instead of the editor. It lists the recent projects, newest first, each with its folder's name, its path and when it was last opened. Double-clicking one, or selecting it and choosing Open, opens it. The launcher can also:

- **Create a new project**: a name and a parent folder (by default the folder holding the most recent project). `AssetDatabase::CreateProject` makes the folder, its empty `Assets` folder and its `Project.json`; it refuses a folder that exists and is not empty, so a project is never mixed into somebody else's files.
- **Open another project**, chosen in the operating system's folder dialog. A folder without an `Assets` folder is not a project, and the launcher says so.
- **Remove a project from the list**, leaving its files alone, or **delete it**: the folder and everything in it, permanently, after a confirmation. Deleting skips the recycle bin, which has no portable API, and is only offered for folders that are still projects, so a stale entry that now names some other folder cannot be used to delete it.

A project that no longer exists stays in the list, greyed out and marked "Not found", until it is removed: a project on a drive that is unplugged should not be forgotten.

**One window after another.** The launcher has its own window, graphics device and `ImGuiLayer`, and they are destroyed before the editor creates its own. Sharing them would save creating a second device, a fraction of a second, but the editor would then need a state with no project, which the asset database, renderer and every panel would have to handle. Kept apart, an `Editor` always has a project, from construction to destruction, and the launcher can be read on its own. Going back works the same way: File > Close Project ends `Editor::Run` with `EditorExit::CloseProject` rather than `Quit`, and `main` destroys the editor and shows the launcher again, so the two simply take turns. Closing the project discards unsaved changes to the scene, as Exit does, until the editor tracks them (see [Not yet](#not-yet)). The launcher's layout is fixed, so its `ImGuiLayer` is given no settings file, and cannot overwrite the editor's layout in `PikzelEd.ini`.

**The recent list.** A project goes to the top of the list once the editor has opened it, whether it came from the launcher or the command line, so the list never offers a project that failed to open. The list is kept in `RecentProjects.json`, next to the executable like `PikzelEd.ini`. Both are per-user settings and would belong in the user's settings folder (`%APPDATA%`, `~/.config`) in an installed editor; next to the executable keeps them together, and keeps separate builds from sharing them, while the editor is only run from its build directory. Paths are normalised (absolute, `..` removed, the platform's separators) before they are compared, so the same project is never listed twice. A list file that is missing or unreadable gives an empty list, never an error: it is a convenience.

## Assets

The editor works on a project: a directory with an `Assets` folder of source files (see [AssetSystem.md](AssetSystem.md)). It owns the project's `AssetDatabase`, which knows the sources and compiles them, and an `AssetManager`, which loads the compiled assets for the renderer.

**Compiling.** When the editor starts, it compiles every source that changed since the project was last open: everything, the first time, or after `Library` has been deleted. It checks again whenever its window regains focus, so a model re-exported from a modelling tool appears as soon as the user switches back. Checking costs a scan of the `Assets` folder and a comparison of file sizes and times, which is why it happens on focus rather than every frame. The asset browser's Refresh button does the same on demand.

After any compile, the assets that changed are reloaded: the asset manager forgets its copies and the renderer its GPU copies, which are loaded again from the new files as soon as they are drawn (see [AssetSystem.md](AssetSystem.md#reloading)). Entities already in the scene keep the hierarchy they were created with; only the meshes and materials they show are replaced.

Sources are imported in parallel on the editor's background job pool (see [AssetSystem.md](AssetSystem.md#compiling-in-parallel)), and in the background: the editor goes on drawing, with the old assets in use, while a compile runs (see [AssetSystem.md](AssetSystem.md#compiling-in-the-background)). Once a frame, between frames, as it does for a script build, the editor asks the database whether every import is done, and if so commits them and reloads what changed. The menu bar and the asset browser show how many sources are done.

Everything that wants a compile only asks for one: the window regaining focus, the Refresh, Reimport and Reimport All buttons, a saved graph, applied import settings, events, mask or material. The editor keeps what was asked for (whether to look for changed sources, and which sources to compile regardless) and starts one compile with all of it once the running one is committed, so compiles never overlap, and five requests during a long compile make one compile after it rather than five. Looking for changed sources waits too, as the database cannot rescan its sources while a compile is committing into them.

While a source is being compiled, its files are being read on other threads, so it is not changed: the asset browser marks it *(compiling)* and greys out its Apply buttons, and the clip viewer's and material editor's Apply wait, with a tooltip saying why, keeping the edit until the compile is done. Saving a graph that is being compiled logs a warning and leaves it unsaved. Sources not in the compile can be edited and applied as normal; their compile follows.

The first compile, when the project opens, is the one the editor waits for: the scene it opens next needs its assets, which is what a user opening a project waits for anyway. Closing the editor during a compile stops it: imports not yet started are skipped, the editor waits for the running ones, and nothing is committed, so the sources are compiled again next time.

**The asset browser** (`AssetBrowserPanel`) shows the `Assets` folder as a tree. Each source opens to list the assets it produced: a model's meshes, materials and textures, or a panorama's environment. A graph file is a source whose one asset is the compiled graph, so it is shown without one: double-clicking it opens it in the graph panel, and it can be dragged onto an Animator. Double-clicking a clip opens it in the clip viewer, and double-clicking a material file opens it in the material editor. A source not yet compiled, or that failed to compile, says so, and hovering a failed one shows why. `.meta` files whose source has gone are listed as orphaned.

**Materials** are made with the *New Material* button above the tree (in the selected file's folder, or the Assets folder if nothing is selected) or *New Material* on a folder's context menu, or copied from a model's material with *New Material From This* on that material's menu, since a model's own materials are compiled from the model and cannot be edited. A new material opens in the material editor.

**The material editor** (`MaterialEditorPanel`) edits one material file, with its properties (OpenPBR's parameters grouped by layer, Base, Specular, Emission and Geometry, as the specification groups them, then the engine's own rendering settings) on the left and a preview of the material on a primitive shape (a sphere unless another is chosen) filling the right, split by a divider that can be dragged; in a panel taller than it is wide, the preview is above the properties. Each change is shown at once, before it is saved, both in the preview and in the scene being edited (see [AssetSystem.md](AssetSystem.md#reloading)); *Apply* saves and compiles it, and *Revert*, opening another material, or closing the panel without applying shows the saved material again. The preview is built as the clip viewer's is: a private scene, here the built-in primitive mesh with the material as its Mesh Instance's override, a sun and a sky, drawn by a `SceneRenderer` of its own into an image the panel shows. Drawing the material through the same renderer and shader as the scene, rather than a special preview path, means the preview cannot disagree with what the scene shows. Like the clip viewer's, the renderer is made only when a material is first opened.

**Ragdolls** (see [Physics.md](Physics.md#ragdolls)) are made with *New Ragdoll* on a skeleton's menu in the asset browser, which fits a ragdoll to every mesh skinned to that skeleton (`FitRagdoll`, through `PikzelEd/RagdollMeshes.h`: the meshes compiled from the skeleton's own source whose skin names it), writes it beside the model and opens it. A skeleton that cannot be fitted still gets a file, with no bones. Double-clicking a `.pkragdoll` opens it too, and ragdolls can be dragged onto a `Ragdoll` component's Asset.

**The ragdoll editor** (`RagdollEditorPanel`, docked beside the console) follows the material editor: it edits a copy, *Apply* saves and compiles it, and *Revert* discards the edits. A ragdoll that `CheckRagdollDefinition` rejects cannot be applied, and the panel says why; one that does not bind to its skeleton (`BindRagdoll`) can, with a warning, since a ragdoll names joints rather than belonging to a skeleton. It shows the ragdoll's own settings (friction, relaxed spring, soft limits, and the powered spring's stiffness and damping), its bones as a tree, and each bone's shape, joint limits, relaxed rotation (as Euler angles, through the properties panel's rotation editor) and powered strength, with axes made unit vectors again as they are dragged. *Add Bone* takes a joint from the skeleton, hangs the new bone from the nearest bone above, and takes over the bones below it that hung from that bone (or makes it the new root); *Remove Bone* moves its children up to its parent. *Fit* lists the skeleton's skinned meshes with a tick box each, all ticked to begin with, so that a cape or a sword can be left out, and replaces the bones while keeping the ragdoll's settings. *Set Relaxed Pose* takes the relaxed rotations from a clip at a time (any clip in the project, chosen or dragged in, matched to the ragdoll's joints by name), from the selected character's pose as it stands, or back to the bind pose; each bone's relaxed rotation is `B⁻¹ P`, its rotation relative to its parent in the pose `P` taken from the bind pose's `B`.

The ragdoll editor has no preview of its own: the viewport is the preview. The edited copy is drawn (with the Physics view's ragdoll lines) on every character whose `Ragdoll` uses the asset and on the selected character, whether or not it has a `Ragdoll`, with the selected bone highlighted. A separate preview scene, like the clip viewer's, would show the ragdoll on a character in its bind pose, but not on the character as it stands in the scene, which is what it is fitted against. The simulation uses the compiled asset, so edits reach a playing ragdoll when applied, as the `RagdollSystem` rebuilds a ragdoll whose asset was recompiled. A `Ragdoll` component's *Simulated* can be flipped in the properties panel while playing, switching the character to its ragdoll and back, and its *Weight* shows the blend.

A material's texture picker lists textures by what they are for rather than by their own names, which modelling tools often leave meaningless ("file3"): each model's compiled materials are read to name a texture after the material and slot that use it ("Body Base Color"), with its own name, size and color space in its tooltip. Textures are grouped under the model they come from, closed except for the current texture's, with a search box. Only textures in the slot's color space are offered (sRGB for color slots, linear for data such as normal maps), since a texture is decoded in the space it was imported in. The picker reads only the start of each texture's file (`ReadTextureDescription`), not its mip chain, and reads them again after anything is compiled. A Mesh Instance's properties have a material slot per submesh, showing the mesh's own material until another is chosen, or dropped from the asset browser; choosing the mesh's own again removes the override.

Selecting a source shows its import settings, if it has any (a model's scale, whether to import its lights, and its clips' sample rate), edited on a copy. A model with clips also has a **Root Motion** section, the joint and the parts of its movement to take out of every clip (the joint is picked from a list of the model's joints, indented to show the hierarchy, read from its compiled skeletons), and a **Clips** list, in which each clip can have root motion settings of its own; clips with settings of their own are marked with a `*`. A clip's events are part of its settings too, but are edited in the clip viewer, where they can be placed while watching the clip; the list only says how many it has. Clips are listed from the last compile, so a model has to have compiled once before its clips can be set up. While the copy differs from the saved settings, the panel offers **Apply & Reimport**, which writes them to the source's `.meta` file and compiles the source with them, and **Revert**, which discards the edits. Otherwise it offers **Reimport**, which compiles the source again with its saved settings, whether or not it changed (also on the source's context menu). Offering only one or the other means there is no reimport that quietly ignores edits not yet applied.

The panel saves settings to the database, but compiling is the editor's, as compiles are queued and what has to follow one, reloading the changed assets, involves the renderer, which the panel knows nothing about. The editor gives the panel callbacks to ask for a compile, so the panel needs only the database.

**Adding models.** A model, or the source that produced it, can be dragged from the asset browser onto the viewport, which adds it as a root, or onto the hierarchy: onto an entity to add it as that entity's last child, or onto empty space for a root. The drag carries the model's asset id. Adding it loads the model asset (waiting for it, since a model is only a small node hierarchy), creates its entities with `InstantiateModel`, selects the new root, and records one undo step holding a snapshot of every entity created, so redoing it needs neither the model nor its file. The meshes stream in over the next few frames.

**The properties panel** shows a `MeshInstance`'s mesh, and any other asset field, by the asset's name, with its type and id in a tooltip, or as missing if the project has no such asset. It cannot be changed there yet.

**Sky lights.** A new scene has an entity with a `SkyLight` component, beside the sun. Its section in the properties panel is hand-written: the panorama is chosen from a list of the project's environment assets, or dragged onto that list from the asset browser (`AcceptAssetDrop`, in `PikzelImGui/AssetDragDrop.h`, takes only assets of the type asked for, or any asset when no type is given, as a graph node's asset property does), and the sky colors are shown only when there is no panorama, since only then do they matter. Rotating the entity turns the sky. A scene with more than one sky light says so in the section, since only one is used.

## Scene files

The File menu creates, opens and saves scenes (`.pkscene`, see [SceneSerialization.md](SceneSerialization.md)): New Scene, Open Scene, Save Scene (Ctrl+S) and Save Scene As. The items say "Scene" because the editor also deals in projects, and "New" alone no longer says which. A scene file can also be given on the command line. The title bar shows the scene's file name.

**Scenes belong to the project.** Only scenes inside the project's `Assets` folder can be opened or saved; Open Scene and Save Scene As report anything else in the console, and a scene outside it on the command line ends the program. A scene refers to the project's assets by id, so a scene from another project would show nothing, or the wrong things, and the project could not refer to it by a path that moves with the project. Keeping scenes with the other sources, rather than anywhere in the project folder, gives one place for everything authored and version-controlled, and keeps them out of `Library`, which is generated and deleted at will. `AssetDatabase::GetAssetsRelativePath` decides; it resolves symbolic links and, on Windows, differences of case first, so `x:\game\assets\a.pkscene` is inside `X:\Game\Assets`.

**The startup scene.** A project names the scene it opens with in its settings file, `Project.json` (see `Asset/ProjectSettings.h`), by its path relative to the `Assets` folder. When the editor opens a project without a scene on the command line, it opens the startup scene, or a new scene if there is none. File > Startup Scene, a check mark, makes the scene being edited the startup scene, or stops it being one; it needs the scene saved first. The first scene saved in a project with no startup scene becomes it, since a project's first scene is nearly always the one it should open with, and the console says so. A startup scene that cannot be opened, because it was moved, renamed or broken, is reported and the editor starts with a new scene, rather than ending: otherwise there would be no way to open the project to fix it.

The startup scene is a path, not an id, because scenes are not assets the database compiles; they are read straight from their files. Moving or renaming it means setting it again. Giving scenes ids, like other sources, would fix that, and is worth doing once scenes refer to each other or are compiled for a shipped game.

Files are chosen in the operating system's own open and save dialogs, through nativefiledialog-extended (NFDe). Each platform's dialog has a different API (COM's `IFileDialog` on Windows, `NSSavePanel` on macOS, the XDG desktop portal over D-Bus on Linux), and NFDe puts one small C interface over them. `FileDialogs` keeps that interface, and its UTF-8 strings, out of the rest of the editor: callers get a `std::optional<std::filesystem::path>`, empty if the user cancelled. The dialog is given the editor's window as its parent, taken from `Window::GetNativeHandle`, so it stays on top of the editor and the editor does not need GLFW to find it. On Linux NFDe is built against the desktop portal rather than GTK, so the editor does not link a second UI toolkit, and the dialog is the one the user's desktop provides.

The dialogs are modal: they block, and the frame loop stops until they close. Two things follow. Menu items only record which dialog they want, and `RunFileAction` shows it after the menu bar is drawn, so a menu is not left half built while the dialog is open. And the editor's window gets no input while the dialog has it, so ImGui never hears about keys and buttons released over the dialog (the Ctrl of Ctrl+S, the button that clicked OK) and would think them still held; `RunFileAction` clears ImGui's input state when the dialog returns.

Failures to open or save are reported in the console, and leave the current scene as it was.

A saved scene refers to its meshes by asset id. After opening one, the editor releases the previous scene's assets and loads everything the new one uses, waiting for it so that the viewport can frame the scene. An asset the project does not have is reported once, and its instances draw nothing; the rest of the scene still opens.

The sky light is saved with the scene, as a component (see [SceneRenderer.md](SceneRenderer.md#sky-light)). The viewport's exposure belongs to the editor, not the scene, so it is not saved.

## Not yet

- **Unsaved changes**: tracking whether the scene has changed since it was saved, and asking before closing it, opening another, or closing the project. Every edit now goes through the undo history, so the scene is unchanged exactly when the history is back at the step it was saved at.
- **Merging steps**: typing in a field and tabbing to the next one is a step per field, and nudging a value with the keyboard is a step per press. Consecutive steps on the same entity could be merged within a short time.
- **More from the asset browser**: opening scenes, moving and renaming sources (with their `.meta` files), thumbnails, and choosing a different asset for a `MeshInstance` in the properties panel.
- **Placing dropped models** under the mouse, on the surface there, rather than where the model's file put them.
- **Picking lights and other entities without meshes**, which the id pass cannot see. Icons drawn in the viewport, and drawn into the id pass too, would give them something to click.
- **Moving and renaming scenes** from the editor, which would keep the startup scene pointing at its file.
- **Multiple viewports**: ImGui windows dragged outside the main window need a swap chain each.
