# Input

The input system turns what the player does with a keyboard, mouse and gamepad into something game code can ask about: "is W held?", or better, "how far is *Move* pushed?". It lives in `src/Pikzel/Input/`, part of the runtime, and has no dependency on GLFW, the renderer or the editor. It works headlessly: tests build input frames by hand.

## Pieces

| Type | Header | Role |
|---|---|---|
| `Key`, `MouseButton`, `MouseAxis`, `GamepadButton`, `GamepadAxis` | `Input/InputCodes.h` | The engine's own codes for physical controls, with names for saving. |
| `InputFrame` | `Input/InputState.h` | A snapshot of every device at the end of one frame. |
| `InputState` | `Input/InputState.h` | The current frame and the previous one: down, pressed and released. |
| `InputAction`, `InputBinding` | `Input/InputMap.h` | A named action, and the controls bound to it. |
| `InputMap` | `Input/InputMap.h` | Evaluates a set of actions against an `InputState` each frame. |
| `ReadInputActions`, `WriteInputActions` | `Input/InputSerialization.h` | Actions as JSON, in the project's settings. Internal to the engine. |
| `Window::ConsumeInputFrame`, `Window::SetCursorMode` | `Platform/Window.h` | Where frames come from in a program with a window; capturing the cursor. |

The flow each frame:

```
GLFW events ──► Window (collects InputFrame) ──ConsumeInputFrame──► InputState::Update ──► InputMap::Update
                 gamepads polled here                               down / pressed /       "Jump" pressed?
                                                                    released, cursor delta  "Move" = (0.7, 0.7)
```

## Devices: frames and state

Keys and mouse buttons arrive from the operating system as events; gamepads have no events and are polled. Rather than hand game code a stream of events to interpret, the input system turns both into **snapshots**. An `InputFrame` holds what every device was doing at the end of one frame. `InputState` keeps the current frame and the previous one, so "pressed this frame" is a comparison between two snapshots (`down now && !down before`) instead of a flag each caller has to manage. Snapshots also make input easy to copy, record, replay or fake: an `InputFrame` is a plain value.

Snapshots taken only at the end of each frame have one weakness: a key that goes down and up again between two frames is never seen down. At 30 frames per second a quick tap can easily do that. So the frame also carries `keysPressed` and `mouseButtonsPressed`, sets of everything that went down *at any point* during the frame. `IsKeyPressed` checks both, and such a tap reads as pressed and released on the same frame, but never down. Gamepads are polled, so a press shorter than a frame is lost there; that is a limit of the platform API, not something the engine can recover.

A few details matter in practice:

- **Keys are positions, not characters.** `Key::W` is the key to the right of Q on any layout, so WASD stays under the same fingers on an AZERTY keyboard. Text input (for a chat box, say) is separate: `InputFrame::text` holds the characters typed, after the keyboard layout and any input method have done their work.
- **Losing the focus releases everything.** When the window loses the focus, the release of a key held at the time goes to whichever window has the focus by then. Without help, that key would stay down for ever. `Window` clears every key and button when it loses the focus.
- **Gamepad conventions are the engine's.** GLFW maps every gamepad it recognises (using the SDL game controller database built into it) to an Xbox layout. Face buttons are named by position (`South`, `East`, `West`, `North`), because labels differ between makers. Stick +Y is up (GLFW reports it down) and triggers range from 0 to 1 (GLFW reports -1 to 1), so a stick pushed forward and W on a "forward" axis both read positive.
- **Cursor movement needs two frames.** `GetCursorDelta` is zero on the first frame after construction or `Reset`, rather than the distance from (0, 0).
- **Capturing the cursor.** `Window::SetCursorMode(CursorMode::Captured)` hides the cursor and holds it in the window. Its position is then no longer limited to the window, so the delta keeps working however far the mouse moves: a camera can turn all the way round. Where the platform supports it, motion is read raw, without the operating system's pointer acceleration, which makes aiming consistent.

## Actions

Game code should rarely ask about keys. Asking about `"Jump"` instead of `Key::Space` means one piece of code supports keyboard and gamepad, and players can rebind controls without it changing. An `InputAction` has a name, a type and a list of bindings, each a physical control (`InputSource`, a `std::variant` of the five code types) with a scale:

| Type | Value | Combining bindings |
|---|---|---|
| `Button` | 0 or 1 | The largest. Down once any binding is pushed at least halfway, so a trigger works as a button. |
| `Axis` | -1 to 1 | The sum, clamped. W at +1 and S at -1 cancel out. |
| `Axis2D` | a vector no longer than 1 | Each binding drives X or Y; the sum is limited to length 1. |
| `Delta`, `Delta2D` | an amount for this frame, unlimited | Mouse movement and wheel are added as amounts; everything else is a rate, multiplied by the frame's length. See below. |

A typical "Move" binds W, S, A and D (S and A with scale -1) and the left stick's two axes. Limiting the summed vector to length 1 keeps diagonal movement on the keyboard from being about 1.41 times as fast as straight movement.

Every query works for every type: a Button reads as an axis of 0 or 1, and an axis is "down" while pushed at least halfway, so `IsPressed("Move")` is a reasonable "started moving" check.

### Taps

A key or mouse button tapped within one frame is never down at the end of one, but its action must not miss it. The action reads the control as pushed for the whole of that frame: it is pressed and down, with the value a held key would give, and is released in the next frame. This differs from `InputState`, which reports the control itself, and has a tap pressed and released in the same frame and never down.

The tap counts in the value, for every type of action, rather than only in `IsPressed`:

- **It works however the game reads the action.** A menu moved by an `Axis2D` moves, a check of `IsDown("Fire")` fires, and code that starts something on the press and stops it on the release sees them in that order, in two frames.
- **It costs a little precision.** A tap of W moves the character for a whole frame, though the key was down for part of one. The frame does not record for how long, and a tap that happens to span the end of a frame has always counted for a whole one too.

Opposite keys tapped in the same frame cancel out, as they do when held.

A control let go of and pressed again within one frame, having been held before it, presses its action again without releasing it, as in `InputState`. It does not if another of the action's bindings held it down throughout, since the action never came up. Nor is it a press when one control takes over from another in the same frame. Taps are found only for keys and mouse buttons: gamepads are polled, so there are none to find.

### Fixed steps

Actions are updated once a frame, and scripts' `OnFixedUpdate` (see [Scripting.md](Scripting.md#fixed-steps)) runs none, one or several times a frame, reading the same values each time. So `IsPressed` and `IsReleased` are not reliable there: a press in a frame with no step due is never seen, and one in a frame with two steps is seen twice. The same goes for a tap read with `IsDown`, and for the amount a delta action gives, which is one frame's. A held `IsDown` or `GetAxis` is fine. Read presses in `OnUpdate`, and leave them in a field for the next step to act on (the same section has an example).

### Dead zones

Sticks never rest exactly at zero. Without a dead zone a character creeps. Each axis action has a `deadZone` (0.2 by default), and two choices in how it is applied are worth explaining:

- **It is applied to the combined value, and for `Axis2D` to the vector's length** (a radial dead zone), not to each axis separately. Per-axis dead zones snap a stick pushed nearly straight up to exactly straight up, because the small sideways component falls inside the X dead zone. That is fine for menus and wrong for steering.
- **What is left is stretched back to fill 0 to 1.** A stick at the edge of the dead zone reads 0, not 0.2, so output grows smoothly from zero instead of jumping. A length of *m* becomes `(m - deadZone) / (1 - deadZone)`, and the vector is scaled to that length without turning.

Keyboard bindings read exactly 0 or 1, so the dead zone never affects them.

### Delta actions: mouse look

Turning a camera with the mouse and with a stick are different kinds of input:

- The **mouse reports a distance**: it moved 40 units this frame. The camera should turn by an amount proportional to that, however long the frame took. Scale it by the frame's length, and mouse look changes with the frame rate.
- A **stick reports a rate**: held halfway, the camera should keep turning at half speed. How far it turns this frame depends on how long the frame was.

An `Axis2D` cannot hold both. Its value is limited to length 1, which would clamp a fast flick of the mouse, and it is the same whatever the frame's length, which is right for a stick's position but leaves the game to multiply by time for the stick and not for the mouse, without knowing which was used.

`Delta` and `Delta2D` actions combine them. Their value is the amount to apply this frame, such as how many radians to turn:

```
value = Σ (mouse bindings: value × scale)                        // amounts: scale is a sensitivity
      + Σ (other bindings: value × scale) × deadZoneFactor × Δt   // rates: scale is a speed
```

`MouseAxis::MoveX` and `MoveY` read the cursor's movement this frame, with +Y up like a stick, and `ScrollX` and `ScrollY` read the wheel. A mouse binding's scale is a sensitivity (radians per unit, say), and any other binding's scale is a speed (radians per second). So `InputMap::Update` takes the frame's length.

The dead zone applies only to the rate bindings: a mouse has no rest position to drift from. It cannot be judged on the scaled sum, because a stick resting at 0.1 with a speed of 3 sums to 0.3, outside a dead zone of 0.2. It is judged on the controls' own values instead (added with each scale's sign but not its size), and the scaled rate is shortened by the same factor. Limiting those values to length 1 also stops two keys held together, such as arrow keys bound to turning, from turning faster than one.

The game then applies the value as it is: `yaw -= look.x; pitch += look.y;`, with no multiplication by time.

Mouse axes can be bound in other action types too. `ScrollY` bound to a `Button` action reads one notch as a press, which suits "next weapon".

### Players and gamepads

One `InputMap` serves one player. `Update(state, gamepad)` reads gamepad bindings from the gamepad numbered `gamepad`, and keyboard and mouse bindings from the keyboard and mouse, which every map shares. Local multiplayer gives each player a map built from the same actions, each reading its own gamepad.

### Missing actions

Asking about an action the map does not have reads as nothing and logs a warning, once per name. Bindings are data, so a missing action usually means the project has not defined it yet. Failing hard would stop the game over a settings file; failing silently would hide a typo.

## Where actions are defined

Actions belong to the project, not to a scene: every scene in a game is played with the same controls. They are kept under `"inputActions"` in `Project.json` (see `Asset/ProjectSettings.h`):

```json
{
   "format": "Pikzel Project",
   "version": 2,
   "startupScene": "9d41c7a0e2b34f6a8c15d3e07b92a6f1",
   "inputActions": [
      {
         "name": "Move",
         "type": "Axis2D",
         "deadZone": 0.2,
         "bindings": [
            {"key": "W", "component": "Y"},
            {"key": "S", "component": "Y", "scale": -1},
            {"key": "D", "component": "X"},
            {"key": "A", "component": "X", "scale": -1},
            {"gamepadAxis": "LeftX", "component": "X"},
            {"gamepadAxis": "LeftY", "component": "Y"}
         ]
      },
      {
         "name": "Look",
         "type": "Delta2D",
         "deadZone": 0.2,
         "bindings": [
            {"mouseAxis": "MoveX", "component": "X", "scale": 0.0025},
            {"mouseAxis": "MoveY", "component": "Y", "scale": 0.0025},
            {"gamepadAxis": "RightX", "component": "X", "scale": 3},
            {"gamepadAxis": "RightY", "component": "Y", "scale": 3}
         ]
      },
      {
         "name": "Jump",
         "type": "Button",
         "bindings": [{"key": "Space"}, {"mouseButton": "Right"}, {"gamepadButton": "South"}]
      }
   ]
}
```

A binding names its control with one of `key`, `mouseButton`, `mouseAxis`, `gamepadButton` or `gamepadAxis`, using the names in `InputCodes.h` (`GetName` and the `Parse*` functions). `scale` defaults to 1, `component` is needed only by two-dimensional actions, and `deadZone` is not read for buttons. Mistakes (an unknown key name, a binding naming two controls, an action with no name, two actions with one name) are reported when the file is loaded, with the action's name, or its place in the list if it has none. As with any mistake in `Project.json`, the editor still opens the project, with the default settings, and leaves the file as it is until it is corrected: it saves no settings over a file it could not read. The player does not start.

There is no editor for actions yet; for now the file is edited by hand. The editor reads it again whenever its window regains the focus, so a change shows up as soon as you switch back.

## In the editor

A game built on the engine owns its window, and every frame of input is the game's. In the editor the game shares the window with the editor's own interface: the viewport's mouse orbits and flies the camera and picks entities, W, E and R switch the gizmo, and Delete deletes the selection. None of that should happen while someone is playing, and typing an entity's name should not make the character jump. The editor solves this as other engines' editors do, by having the game **capture** the input:

- While the scene plays, the viewport says *Click to control the game*. A click (one that does not turn into a drag, so the camera can still be orbited) gives the game the mouse and keyboard. The click is taken when the button comes up, so it does not reach the game as a press.
- While captured, the cursor is hidden and held (`CursorMode::Captured`), ImGui ignores the mouse and its keyboard navigation is off, and the editor's own shortcuts are disabled except Ctrl+P, Ctrl+Shift+P, Alt+C (switch to the editor camera, which also releases the input) and Alt+M. While Alt is held, C and M are removed from what the game sees.
- **Alt+M** gives the input back, as do pausing, stopping, minimising and switching to another window. The editor's keys are Alt combinations rather than single keys such as Escape or F8, which a game may well want for itself: Escape reaches the game, as it does in the player.

The game's input state and actions belong to the runtime's `World` (see [Scene.md](Scene.md#the-world-running-a-scene)), which reads a frame of input at the start of each update. The editor decides which frame that is (`Editor::RouteGameInput`). Each frame it takes the window's frame (`ConsumeInputFrame`) whoever will get it, so presses made while the editor has the input never reach the game later. After the UI is built, which may capture or release the input, it gives the world the window's frame if the input is captured, and an idle frame with nothing down otherwise. Going idle releases whatever the game saw held, so keys do not stick. Capturing calls `World::ResumeInput`, so the game starts from what is held at that moment, with nothing pressed and the cursor not moving (`InputState::Resume`). The input map resumes too (`InputMap::Resume`): it remembers whether each action was down last frame, and would otherwise report an action held through the capture as pressed. So does the UI's own map, which holds the `UI Navigate`, `UI Submit` and `UI Cancel` actions that every project has (see "Interaction model" in [RuntimeUI.md](RuntimeUI.md#interaction-model)). While the game has the input, its UI can ask for the cursor to be shown rather than captured, for a menu (see "Gameplay and the UI sharing input" in [RuntimeUI.md](RuntimeUI.md#gameplay-and-the-ui-sharing-input)).

The **Input** panel (View > Input, closed by default) shows whether the game has the input, every action with its live value and its bindings (highlighting the ones being pushed), and what the game can see of each device.

Gameplay reads the world's input map while the scene plays: gameplay systems are handed it each frame (see [Gameplay.md](Gameplay.md)). The engine's player character reads `Move`, `Sprint` and `Jump`, and its third person camera `Look`, so a project that defines those actions has a playable character without writing code.

## Not yet

- **Game-controlled capture.** The editor captures and releases the input itself. A game running on its own will want to decide when the cursor is captured (in play, not in menus); that belongs with the standalone player.
- **Editing and rebinding.** A panel to edit actions, rebinding by pressing the control, and saving players' own bindings separately from the project's defaults.
- **Recording and replay.** Frames are plain values, so recording them is straightforward once something needs it.
- **Touch** and other devices.
