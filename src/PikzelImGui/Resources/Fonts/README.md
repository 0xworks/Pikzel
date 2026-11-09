# Editor fonts

The fonts the editor draws its interface with. Both are under the SIL Open Font License 1.1, whose text is next to each font and must be distributed with it. The build copies this folder into the shared runtime output directory, next to every program that links `PikzelImGui`.

| File | Used for | Source |
|---|---|---|
| `NotoSans-Regular.ttf` | Interface text | Noto Sans 2.015, hinted TrueType, from [notofonts.github.io](https://github.com/notofonts/notofonts.github.io/tree/28b15b4b43b7bed62b5cf6e6b0b5ff5846270535/fonts/NotoSans/hinted/ttf) |
| `CascadiaMono-Regular.ttf` | Console messages | Cascadia Mono 2407.24, static TrueType (`ttf/static`), from the [Cascadia Code release](https://github.com/microsoft/cascadia-code/releases/tag/v2407.24) |

They are kept in the repository rather than downloaded at build time because neither project publishes the fonts on their own: Cascadia's release is a 150 MB archive of every weight and format.
