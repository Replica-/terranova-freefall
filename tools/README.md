# tools/ : build, packaging and art scripts

| Script | What it does |
|---|---|
| `gen_port.py` | Generates the port's data layout and function map from `symbols/` (run by CMake) |
| `embed.py`, `embed_previews.py` | Build fonts, the logo and the options screen's preview pictures into `tnfree` (run by CMake) |
| `package.sh` | Puts the release folder together |
| `fetch-generaluser.sh`, `fetch-freefall-files.sh` | Download the files the release ships but git does not keep (the SoundFont, the Freefall Music pack, the Freefall Mod Pack), each checked against its SHA-256 |
| `md2txt.py` | Turns `docs/BUGS.md` into the plain text file of the release |
| `build-shaders.sh` | Compiles the screen filter shaders |
| `baseline.py`, `baseline_compare.py` | The visual and speed baseline: every campaign mission played the same way in lockstep, its window saved at frames 100, 250 and 400; then two such runs compared shot by shot (the same, tiny, changed) |
| `menu-wide.py` | Makes the wide main menu's own art parts |
| `cockpit-kit.py` | For mod makers: makes a 16:9 cockpit starter kit from your own game files |
| `hdground.py`, `hdeffects.py` | For mod makers: redraw the game's ground textures and effect animations in high definition with Fooocus (`docs/modding/GROUND-PACKS.md`, `docs/modding/EFFECT-PACKS.md`) |
| `mkimage.py`, `le_image.py` | Read `__FF.EXE` and write the program images the tests use (`le_image.py` is from TN_SFC_improved, MIT) |
| `tn.py`, `funcs.py` | Helpers for studying the original code: disassembly with labels, function starts in a range |
