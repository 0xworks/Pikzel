# Runtime UI

Status: design. Nothing here is built yet. This document sets out how Pikzel's in-game user interface will work: the timers, scores, prompts and menus a game shows its player. It is separate from the editor's interface, which is Dear ImGui and stays that way (see [Editor.md](Editor.md)).

## What it is for

Both of the games being built on Pikzel need UI before they are playable:

- **Courier:** a delivery timer, medals, a restart prompt, a pause menu, and later a settings menu.
- **Sheepdog:** a timer, a count of sheep penned, a score.

These are typical of what most games need first: text and images placed on the screen, updated every frame from gameplay, and a few menus that work with a mouse, a keyboard and a gamepad. The design starts there and leaves room for more without building it now.

Requirements, in order of importance:

1. **Runtime only.** No dependency on the editor or on Dear ImGui. A standalone player must be able to show it (see AGENTS.md, "Runtime").
2. **Headless.** Building UI and laying out text must work without a graphics device, so that a headless game runs the same scripts, and tests can click buttons with made-up input.
3. **Driven from C# scripts.** All game code is C# (see [Scripting.md](Scripting.md)). The C++ API is the foundation, and scripts are its main user.
4. **Gamepad and keyboard as well as mouse.** A menu that can only be clicked is not usable on a sofa.
5. **Crisp text at any size and resolution.** The same HUD runs in a small editor viewport and full screen at 4K.
6. **Readable code.** It should be possible to study each part (fonts, text layout, the draw list, immediate-mode widgets, focus navigation) on its own.

Not required yet, and left out: authoring screens visually in the editor, rich text, right-to-left and complex scripts (Arabic, Devanagari, Thai), localisation tables, and 3D UI drawn into the scene with depth.

## The shape of it

```
 C# script ── Ui.Text / Ui.Button ──┐
 C++ gameplay ──────────────────────┤
                                    ▼
            UiContext (Pikzel/UI)          per World; CPU only
            ├─ layout and widget state
            ├─ focus and navigation
            └─ UiDrawList ── vertices, indices, commands
                                    │  read by the host after World::Update
                                    ▼
            UiRenderer (Pikzel/Renderer)   GPU; one pipeline
            draws the list over the view, after tone mapping
```

Four parts, each in the subsystem it belongs to:

| Part | Where | Needs a GPU |
|---|---|---|
| Font import: TrueType/OpenType to a signed distance field atlas and glyph metrics | `Asset/FontImport` | No |
| Fonts, text layout, `UiDrawList`, `UiContext` (widgets, layout, navigation) | `UI/` (new) | No |
| `UiRenderer`: uploads a draw list and draws it | `Renderer/` | Yes |
| C# API | `Scripting/ScriptUiApi.cpp`, `Pikzel.Managed/Ui.cs` | No |

The boundary between the CPU and GPU halves is the draw list: plain vectors of vertices, indices and draw commands. This is the same split Dear ImGui makes, and for the same reason. Everything that decides what the UI looks like runs anywhere, and the renderer only has to know how to draw textured, coloured triangles.

## Immediate mode or retained mode

There are two ways to structure a UI library.

**Retained mode** keeps a tree of widget objects alive between frames. Gameplay creates a label once and changes its text when the score changes. Unity's uGUI and UI Toolkit, Unreal's UMG and HTML all work this way. It suits UI that is authored visually and lives as an asset, because the tree *is* the asset. Its cost is synchronisation: every piece of game state that the UI shows has to be pushed into the tree when it changes, and every widget's lifetime has to be managed alongside the game objects it belongs to.

**Immediate mode** keeps no widget objects. Each frame, gameplay calls `Ui.Text(...)` for whatever should be on screen now. A button is a function that draws itself and returns whether it was clicked. Whatever is not called this frame is not shown. Dear ImGui is the best-known example; Casey Muratori's 2005 talk named the idea.

Pikzel's runtime UI is **immediate mode**, for these reasons:

- **It fits how game code already runs.** Scripts already redraw debug lines every frame (`DebugDraw`; see [Scripting.md](Scripting.md#debug-drawing)). A HUD written the same way needs no new lifecycle: a timer is `Ui.Text($"{time:0.00}")` in `OnUpdate`, and there is nothing to create, keep in step or destroy.
- **No synchronisation bugs.** The UI shows the game's state as it is this frame because it is built from it this frame. A label cannot go stale.
- **No ownership questions across the C#/C++ boundary.** There are no widget handles to keep alive or leak. This matters more here than in a pure C++ engine, because every object shared with managed code needs a lifetime story (see [Scripting.md](Scripting.md#entity-handles)).
- **It is small enough to study.** The core of an immediate-mode widget, which is hit-testing a rectangle, remembering which widget is hot or active by an ID, and returning the result, fits on one screen.

What immediate mode gives up, and how this design deals with it:

- **Per-widget state** (is this button held, how far has this panel faded in) still has to live somewhere. It lives in the `UiContext`, keyed by a widget ID that is hashed from the widget's label and an ID stack, as in Dear ImGui. State for an ID that is not used in a frame is dropped at the end of that frame.
- **Visual authoring.** An immediate-mode UI is code, not an asset. That is acceptable for the HUDs and menus the current games need. If a later game needs designer-authored screens, they can be added as an asset that is *played back* through the same immediate-mode calls, so the renderer and widgets don't change (see [Later](#later)).
- **Layout that depends on content measured later in the frame.** Immediate-mode layout places each widget as it is called, so a widget cannot know the size of things called after it. The layout model below is chosen to need only what is known at the time of the call.

### Why not use Dear ImGui in the game

Dear ImGui is already in the build and is immediate mode, so it is worth saying why the game does not use it:

- It is a debugging and tools library. Its look, which is dense rectangles in a single font, can be themed but not made into a game's art direction. Game UI needs images, 9-slice panels, outlined text over a busy 3D scene, and animated transitions.
- Its gamepad navigation is built for moving through tool windows, not for a game menu where up and down move between a few large buttons and Cancel goes back.
- It has one global context, which the editor uses. A game running inside the editor's viewport would have to share it or switch contexts every frame.
- It lives in `PikzelImGui`, on the editor side of the runtime/editor boundary. Pulling it into the runtime would blur that boundary for the sake of a few widgets.

The runtime UI borrows Dear ImGui's best ideas (the ID stack, hot and active widgets, a draw list as the renderer boundary) and none of its code.

## Coordinates and scaling

UI is laid out in **UI units** against a **reference height**, 1080 by default (`UiContext::SetReferenceHeight`; a project setting later). At draw time, one unit is `viewHeight / referenceHeight` pixels. A HUD laid out for 1920 × 1080 therefore fills a 4K screen the same way, and still fits a 960 × 540 editor viewport.

Height is used rather than width so that a wider screen (ultrawide, or an editor viewport stretched sideways) gets more room at the sides rather than everything shrinking. Text is drawn from a distance field (see [Fonts and text](#fonts-and-text)), so scaling it is free and it stays sharp.

Positions are given relative to an **anchor**: one of the nine points of the screen (corners, edge midpoints, centre). The anchor sets which corner of the widget the offset measures from:

```csharp
Ui.Text("12.34", anchor: Anchor.TopRight, offset: new Vector2(-40, 40), size: 48);
```

Anchors are how a HUD stays in place across aspect ratios without a layout engine. They are also enough for the first milestone.

### Layout stacks

Menus need widgets placed one after another. A layout stack provides that without a constraint solver:

```csharp
using (Ui.Column(anchor: Anchor.Center, width: 480, spacing: 16)) {
   if (Ui.Button("Resume")) { ... }
   if (Ui.Button("Restart")) { ... }
   if (Ui.Button("Quit")) { ... }
}
```

`Column` and `Row` push a cursor that each widget advances. A widget's size is known when it is called: either it is given, or it is measured from its text. That is everything immediate-mode layout needs.

One thing this cannot do directly is centre a column whose height isn't known until all its children have been called. The context handles this by remembering each column's size from the last frame, keyed by its ID, and using it to place the column this frame. A menu whose contents change size settles one frame later. Dear ImGui handles auto-sizing windows the same way, and at 60 frames a second the delay doesn't show.

## Fonts and text

### Signed distance fields

A glyph can be rasterised into an atlas as coverage, the usual anti-aliased bitmap. This is sharp only at the size it was rasterised at. A HUD that scales with the screen would need one atlas per size, or would blur when scaled.

Instead, each texel of the atlas stores the **signed distance** to the glyph's outline: 0.5 on the edge, more inside, less outside. Bilinear filtering of a distance is still close to a distance, so when the atlas is magnified, the shader finds the edge again with a threshold and draws it sharp. Valve's 2007 paper on distance-field text in Team Fortress 2 popularised the technique for games.

The fragment shader anti-aliases the edge by working out how many atlas texels one screen pixel covers:

```slang
float d = atlas.Sample(sampler, uv).r;
float w = fwidth(d) * 0.5;
float alpha = smoothstep(0.5 - w, 0.5 + w, d);
```

The same field gives outlines and drop shadows for almost nothing, which a HUD over a busy 3D scene needs for readability. An outline is a second threshold further out (`0.5 - outlineWidth`), drawn in the outline colour beneath the fill. A shadow is the same sample taken at an offset UV.

Single-channel distance fields round off sharp corners when text is magnified a long way past the size the field was made at. Multi-channel signed distance fields (MSDF) keep corners sharp, but generating them needs msdfgen, a new dependency. For UI text up to a few times the source size, the rounding isn't visible. So the design uses single-channel fields now, and MSDF could be added later if large display text needs it.

### Font assets

Font files (`.ttf`, `.otf`) are compiled by the asset compiler into a **Font** asset:

- an R8 atlas of distance-field glyphs, 48 texels to the em with 6 texels of padding for outlines (an eighth of an em), with mip levels for text drawn smaller than that;
- each glyph's atlas rectangle, bearing and advance, in ems;
- the font's line height, ascender and descender;
- kerning pairs.

The glyphs included are printable ASCII and the Latin-1 Supplement (import settings to choose others can come later), which covers English and most Western European languages. A codepoint missing from the font, or a malformed UTF-8 sequence, is drawn as the font's `.notdef` glyph (usually an empty box), so missing characters are visible.

Rasterising uses **stb_truetype**, which is a header in the stb repository already pinned for stb_image, so this adds no new dependency. It parses TrueType and OpenType (CFF) outlines, generates distance fields (`stbtt_GetGlyphSDF`) and reads kerning from both the old `kern` table and OpenType `GPOS` pair adjustments. The compiler asks it for every pair of included glyphs and keeps the pairs that are adjusted.

The engine's own font, Noto Sans, ships next to the executable (`Fonts/`) and is compiled when a program starts (`AddDefaultFont`), under a fixed asset ID, as the primitive meshes are. Text with no font of its own uses it. Compiling it takes a fraction of a second. The technology table in AGENTS.md gains a line for it.

Packing glyphs into the atlas is a simple shelf packer: glyphs sorted by height, placed left to right in rows. For a few hundred glyphs of similar size it wastes little space, and it is easier to follow than skyline or MaxRects packing.

Compiling fonts in the asset compiler, rather than rasterising at load, keeps stb_truetype out of the runtime and makes loading a font as cheap as loading a texture.

### Text layout

`TextLayout` turns a UTF-8 string, a font and a size into positioned glyph quads, on the CPU. It handles:

- decoding UTF-8 into codepoints;
- advance and kerning between each pair of glyphs;
- explicit line breaks, and word wrapping at a given width, breaking at spaces;
- alignment of each line (left, centre, right);
- measuring without producing quads, which the layout stacks use to size widgets.

It does not do shaping. Shaping means substituting glyphs by context (ligatures, Arabic joining forms, Indic reordering) and is HarfBuzz's job. Latin, Greek and Cyrillic text reads correctly without it. Right-to-left and complex scripts are left out until a game needs them, and if one does, HarfBuzz would go in front of `TextLayout` without changing anything after it.

Laying out the same string every frame is cheap for HUD-sized text: a few hundred glyphs, all lookups. Profile before caching.

## The draw list

```cpp
struct UiVertex {
   float x, y;       // target pixels, +Y down
   float u, v;
   uint32_t color;   // RGBA8: sRGB colour, linear alpha
};

struct UiDrawCommand {
   UiTexture texture;      // an image's texture, or a font's atlas
   UiDrawMode mode;        // Image, or DistanceField with its edge, outline and shadow settings
   ScissorRect clip;
   uint32_t indexOffset;
   uint32_t indexCount;
};

class UiDrawList {
   std::vector<UiVertex> m_Vertices;
   std::vector<uint32_t> m_Indices;
   std::vector<UiDrawCommand> m_Commands;
};
```

Widgets append quads, and a new command starts only when the texture, mode or clip rectangle changes. Text in one font, and images from one sprite sheet, share a command. A typical HUD is then a handful of draw calls.

Plain rectangles use a 1 × 1 white texture (the renderer has one already) so that they batch with images.

Vertices are in target pixels, not UI units. The context applies the scale once when it emits them, so the renderer doesn't need to know about UI units.

`UiTexture` refers to a texture by asset ID. The draw list is built on the CPU, possibly headless, so it can't hold GPU handles. The renderer resolves IDs to its GPU textures when it draws, the same way the scene renderer resolves a material's textures.

## Rendering

`UiRenderer` lives in `Renderer/` and has one pipeline and one shader (`Ui.slang`). Each frame in flight has a host-writable vertex and index buffer that grows when a list doesn't fit. Drawing a list means writing its vertices and indices and issuing one indexed draw per command, with the command's texture, mode and scissor.

**Where it draws.** The UI is drawn over the final image, after tone mapping and after debug lines, into the same sRGB target. It must not go into the HDR target: it would be exposed, bloomed and tone mapped with the scene, so a white label would glow in a dark scene and dim in a bright one.

**Colours.** Colours in the API are the engine's linear `Color`, like every other colour a script sets. The draw list packs them into 8-bit sRGB, which spends its precision where the eye sees differences, and as in `ImGui.slang` the vertex shader decodes them to linear, because the target is sRGB and the GPU encodes on write. Blending therefore happens in linear space, which makes anti-aliased edges a little lighter than an image editor shows them. The editor's UI already accepts this trade-off. The alternative, a second non-sRGB view of every target, is not worth it now.

**Depth.** None. UI is drawn in call order (painter's algorithm), with no depth buffer and no sorting. Whatever is called later is on top.

**Text as well as images.** In `Image` mode the shader multiplies the texture by the vertex colour. In `DistanceField` mode it applies the threshold, outline and shadow described above. One pipeline with a mode push constant keeps it to one shader to read, and switching mode between commands costs only a push constant.

## Input

### Who gets the cursor

`InputFrame::cursorPosition` is in window coordinates. In the player, the window is the game's screen. In the editor, the game is drawn into a viewport panel somewhere inside the editor's window. So the host tells the UI where the game's view is each frame:

```cpp
struct UiViewport {
   float x, y, width, height;  // the game's view, in window pixels
};
```

The context converts the cursor into view pixels, and then into UI units, before hit-testing. In the player, the viewport is the whole framebuffer. In the editor, it is the viewport panel's image rectangle. Setting the viewport is the host's job because only the host knows where it put the game, so the editor does it in the same place it already decides whether the game has the input (`RouteGameInput`).

### Interaction model

Each widget that can be interacted with has an ID. The context tracks three of them:

- **hot:** the widget under the cursor this frame;
- **active:** the widget the mouse button went down on, held until it is released;
- **focused:** the widget that keyboard and gamepad input acts on.

A button is clicked when the mouse is released over the widget it went down on, so dragging off a button cancels it. It is also clicked when Submit is pressed while it is focused. That rule is the whole of button behaviour, and it is the core of every immediate-mode library.

The UI reads input through **input actions** like the rest of gameplay (see [Input.md](Input.md)), using four actions that new projects get by default: `UI Navigate` (a 2D axis: arrow keys, D-pad, left stick), `UI Submit` (Enter, Space, gamepad South), `UI Cancel` (Escape, gamepad East) and `UI Point` (the mouse). Players can rebind them like any other action. The mouse is read directly for position and buttons.

### Focus navigation

When a navigation direction is pressed, focus moves to the nearest focusable widget in that direction. It is scored by distance along the direction, with distance across it weighted more, so pressing right in a grid moves to the same row before another row.

Navigation needs the rectangles of every focusable widget, but in immediate mode a widget only exists while it is being called. So the context records each focusable widget's rectangle as it is called and resolves navigation at the end of the frame against all of them. Focus therefore moves at the start of the next frame, one frame after the press. Dear ImGui handles this the same way, and the delay isn't noticeable.

Mouse movement doesn't move focus. Mouse input and keyboard or gamepad input can be mixed without fighting each other: the most recent device shows its highlight (hover for the mouse, a focus ring for the others).

A menu calls `Ui.SetFocusIfNone(id)` (or passes `isDefaultFocus: true` to a button) so that a gamepad player has something focused when it opens.

### Gameplay and the UI sharing input

When the UI is using the input (the cursor is over a widget that can be interacted with, a widget is active, or a menu has focus), gameplay should usually ignore it, so that clicking Resume doesn't also fire a weapon. `Ui.WantsInput` reports this for gameplay to check. It is a query and not a filter: gameplay decides what to ignore, because only gameplay knows whether, for example, a camera should still turn while a HUD is shown.

A game that captures the mouse for camera look needs it released while a menu is open. The game asks with `Ui.SetCursorVisible(bool)`, and the host does it. In the player that means the window's cursor mode. In the editor it means releasing input capture, as Escape does now. The host has the final say: Escape still returns the editor's input to the editor.

## Where it runs in the frame

The `World` owns one `UiContext`, as it owns the camera stack. It is runtime state and is cleared when play stops.

In milestone 1 there is no input and no `EndFrame`: the world calls `BeginFrame` before gameplay, which takes up the view size the host set (`SetViewSize`) and clears the draw list, and the editor draws the list over its viewport when the viewport shows the game's camera. The full sequence, once widgets take input, is:

1. **Input** (step 2): `UiContext::BeginFrame` takes the frame's input and the host's `UiViewport`, finishes the navigation resolved last frame, and clears the draw list.
2. **Gameplay and late gameplay** (steps 3 and 7): scripts and C++ systems call widgets through `GameplayContext::ui`. HUDs that follow characters belong in late gameplay, after the characters have moved.
3. **After late gameplay:** `UiContext::EndFrame` resolves navigation, drops the state of widgets that were not called, and closes the draw list.
4. **The host** reads `world.GetUi().GetDrawList()` after `World::Update` and passes it to `UiRenderer` with the view's target.

**Paused and previewing.** No gameplay runs while the world is paused or previewing, so nothing would rebuild the UI. To avoid that, `BeginFrame` and `EndFrame` are skipped in those cases and the last frame's draw list stays, just as debug lines stay on screen while paused. An editor paused mid-game still shows its HUD.

**Time scale 0** is how a game pauses itself for a menu (see [Scene.md](Scene.md#the-world-running-a-scene)). Gameplay still runs at a scale of 0, so the menu still works. UI animation, such as a button easing into its highlight, uses the unscaled clock so that it keeps moving while the game is frozen.

**Threading.** The UI is built on the world's thread during gameplay, like everything else scripts call. Nothing in it is shared with jobs.

## The C# API

What milestone 1 provides is `Ui.Text` (with a `TextStyle` value: font, size, colour, alignment, wrapping width and outline), `Ui.MeasureText`, `Ui.Rect`, `Ui.Image` and `Ui.ScreenSize`, with `Font` and `Texture` fields that a script can set in the editor. The full API planned for the later milestones is:

```csharp
public static class Ui {
   // Drawing
   public static void Text(string text, Anchor anchor = Anchor.TopLeft, Vector2 offset = default,
                           float size = 32, Color? color = null, TextStyle? style = null);
   public static void Image(AssetRef<Texture> texture, Anchor anchor, Vector2 offset, Vector2 size,
                            Color? tint = null);
   public static void Rect(Anchor anchor, Vector2 offset, Vector2 size, Color color);
   public static void Panel(AssetRef<Texture> texture, Anchor anchor, Vector2 offset, Vector2 size,
                            Thickness slice);   // 9-slice

   // Interaction
   public static bool Button(string label, ButtonStyle? style = null, bool isDefaultFocus = false);
   public static bool Toggle(string label, ref bool value);
   public static bool Slider(string label, ref float value, float min, float max);

   // Layout
   public static LayoutScope Column(Anchor anchor = Anchor.Center, Vector2 offset = default,
                                    float width = 0, float spacing = 0);
   public static LayoutScope Row(float height = 0, float spacing = 0);
   public static IdScope PushId(string id);

   // World to screen, for markers over entities
   public static bool WorldToUi(Vector3 worldPoint, out Vector2 uiPoint);

   // Input
   public static bool WantsInput { get; }
   public static void SetCursorVisible(bool isVisible);
   public static void SetFocusIfNone(string id);

   public static AssetRef<Font> DefaultFont { get; set; }
}
```

`LayoutScope` and `IdScope` are `ref struct`s whose `Dispose` pops the stack, so `using` keeps pushes and pops paired even when a script returns early.

**One call per widget across the boundary.** Each `Ui` call is a single native call that passes the string as a UTF-8 span on the stack, with no allocation and no marshalling copy. A HUD of a few dozen widgets costs a few dozen calls a frame, which is well within budget (see [Scripting.md](Scripting.md#batching)). If a game's UI ever showed up in a profile, the fix would be to batch calls on the managed side, without changing the API.

`WorldToUi` projects through the active camera, which is what a delivery marker or a sheep's "!" needs. It returns false for points behind the camera.

A pause menu, end to end:

```csharp
protected override void OnLateUpdate(float deltaTime) {
   Ui.Text($"{m_Elapsed:0.00}", Anchor.TopRight, new Vector2(-40, 40), size: 56,
           style: TextStyle.Outlined);

   if (Input.IsPressed("Pause")) {
      m_IsPaused = !m_IsPaused;
      Time.Scale = m_IsPaused ? 0.0f : 1.0f;
      Ui.SetCursorVisible(m_IsPaused);
   }
   if (!m_IsPaused) {
      return;
   }
   Ui.Rect(Anchor.TopLeft, Vector2.Zero, Ui.ScreenSize, new Color(0, 0, 0, 0.5f));
   using (Ui.Column(Anchor.Center, width: 480, spacing: 16)) {
      if (Ui.Button("Resume", isDefaultFocus: true)) { ... }
      if (Ui.Button("Restart")) { ... }
      if (Ui.Button("Quit")) { ... }
   }
}
```

## Styles

`TextStyle` and `ButtonStyle` are plain value types: font, size, colours for each state, outline, shadow, padding, and panel texture. A game defines its own as static fields. Arguments override the style, and the style overrides the context's defaults. A style sheet language would be a framework, and the problem doesn't need one yet.

## Testing

Everything above the renderer runs without a GPU, so it can be tested with Catch2 using `InputFrame`s built in the test:

- `TextLayout`: advances, kerning, wrapping, alignment and measurement against a small font in the test data;
- buttons: press and release over the widget clicks it, press over it and release off it doesn't, and Submit on the focused button clicks it;
- navigation: pressing right in a 3 × 3 grid of buttons moves to the expected neighbour, and pressing past the edge stays put;
- layout: a column places its children at the expected rectangles, and a centred column settles after one frame;
- the draw list: one font and one sprite sheet produce the expected number of commands.

## Editor support

None is needed for the first milestone. The game's UI appears in the viewport when the game is played, because the viewport is the game's view. Two small additions are useful early:

- a **UI** toggle in the viewport's view menu that outlines every widget's rectangle and shows its ID and hot, active and focused state, so layout and navigation bugs can be seen;
- a preview of Font assets in the asset viewer, showing the atlas and a sample line.

## Milestones

1. **HUD** (done; the player is still headless, so it is drawn in the editor's viewport only). Font import, `TextLayout`, `UiDrawList`, `UiRenderer`, anchors, `Text`, `Image`, `Rect` and outlined text, in C++ and C#, drawn in the player and in the editor's viewport. This is enough for both games' timers and scores.
2. **Menus.** IDs, buttons, layout stacks, focus navigation, the four UI actions, `UiViewport` cursor mapping, `WantsInput` and cursor visibility. This is enough for a pause menu and a main menu.
3. **Polish.** 9-slice panels, toggles and sliders (for a settings menu), eased highlight transitions, `WorldToUi` markers, and the editor's UI debug view.

Each milestone is usable without the next.

## Later

These are left out on purpose, until a game needs them:

- **Authored screens.** A UI asset, edited in the editor, played back through the same immediate-mode calls. A retained tree that exists only as data, with the immediate mode underneath, keeps one renderer and one set of widgets.
- **Rich text** (inline colour, icons for gamepad buttons in prompts such as "Press [A]").
- **Localisation:** string tables keyed by ID, and fonts with the glyphs each language needs.
- **Shaping and bidirectional text** with HarfBuzz, for right-to-left and complex scripts.
- **MSDF fonts**, if large display text shows rounded corners.
- **UI in the world:** panels drawn into the scene with depth, such as a screen on a wall.
- **Safe areas** for televisions that crop the edge of the picture.
