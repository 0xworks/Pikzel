# Engine fonts

The fonts the engine itself needs at run time. The build copies the font and its licence (not this file) into a `Fonts` folder in the shared runtime output directory, next to every program that links the engine, and lists both as files a packaged game needs (see `cmake/PlayerFiles.cmake`).

| File | Used for | Source |
|---|---|---|
| `NotoSans-Regular.ttf` | The UI's default font, for text drawn without one of a game's own (see `src/Pikzel/UI/DefaultFont.h`), and the editor's interface text | Noto Sans 2.015, hinted TrueType, from [notofonts.github.io](https://github.com/notofonts/notofonts.github.io/tree/28b15b4b43b7bed62b5cf6e6b0b5ff5846270535/fonts/NotoSans/hinted/ttf) |

Noto Sans is under the SIL Open Font License 1.1, whose text is in `NotoSans-OFL.txt` and must be distributed with it.
