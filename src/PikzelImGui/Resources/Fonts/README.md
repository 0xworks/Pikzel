# Editor fonts

The fonts the editor draws its interface with. Cascadia Mono is under the SIL Open Font License 1.1, and the Phosphor icon fonts under the MIT License. Each licence's text is next to its fonts and must be distributed with them. The build copies this folder into the shared runtime output directory, next to every program that links `PikzelImGui`.

The interface text's font, Noto Sans, is the engine's, as the runtime UI draws with it too: it lives in `src/Pikzel/Resources/Fonts`, which the engine's build copies into the same `Fonts` folder.

| File | Used for | Source |
|---|---|---|
| `CascadiaMono-Regular.ttf` | Console messages | Cascadia Mono 2407.24, static TrueType (`ttf/static`), from the [Cascadia Code release](https://github.com/microsoft/cascadia-code/releases/tag/v2407.24) |
| `Phosphor.ttf` | Icons in text: menus, buttons, lists | Phosphor 2.1.2, regular weight, from the [`@phosphor-icons/web`](https://www.npmjs.com/package/@phosphor-icons/web/v/2.1.2) npm package |
| `Phosphor-Duotone.ttf` | Larger icons drawn on their own: toolbars | Phosphor 2.1.2, duotone, from the same package |

They are kept in the repository rather than downloaded at build time because neither Cascadia nor Noto publishes the fonts on their own: Cascadia's release is a 150 MB archive of every weight and format.

The Phosphor fonts, and the headers naming their icons (`src/PikzelImGui/Icons.h` and `DuotoneIcons.h`), are imported by `tools/import_phosphor.py`. To move to another version of Phosphor, download and extract its npm package and run the script again.
