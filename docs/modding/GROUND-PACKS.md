# Ground packs

A ground pack replaces the textures of the ground with high-definition pictures. It needs **GPU rendering** (Display page), because the graphics card draws them. The game's own low-resolution picture, and everything the game takes from it, stays the original's.

## Using a pack

Pick it under **Ground mod** on the Mods page, or pick a **Mod set** that has one. Off draws the game's own 64 × 64 textures. The setting is `screen_groundpack=<mod>` in `tnfree.ini`.

## How it works

- A ground pack is the `Ground` folder of a mod: `Mods/<mod>.zip/Ground/` or, while it is being made, `Mods/<mod>/Ground/`.
- It holds one picture for each game texture it replaces, `<key>.png`, in full colour. Any size works; it is made 256 × 256 when loaded. A texture the pack doesn't have stays the game's.
- The key is the texture as the planet loads it: its 64 × 64 colour numbers through the planet's palette, hashed (FNV-1a, 64 bits) and written as 16 hex digits. The same texture has the same key on every map, and the same texture under another planet's colours has another key. The key never depends on what happens during the mission: rain marking wet specks on the ground, the palette fading in, lightning.
- The pictures are drawn as the game draws the ground: lit by the same light tables, fogged and hazed the same way, and blackened or lit by Special FX. Draw them as the texture looks in full daylight.
- Textures that use the palette's cycling colours (they change every few frames) can't be replaced, and nor can the copies the game makes of a texture to paint a blast mark on it.
- In the rain the game's ground gets wet specks; a pack's texture is drawn without them.
- Only the textures in view are on the graphics card, up to 128 at a time. Up to 4 new ones are loaded per frame, so a new area can show the game's textures for a frame or two first.

## Relief (normal maps)

A pack can also have a `Normals` folder beside `Ground`, with a normal map for each picture under the same `<key>.png` (OpenGL's convention: red to the right, green up the picture, any size). With "Ground variety" on and the sun out, the ground's fine relief is lit by the map's sun: stones and ridges catch the light on the side facing it. A picture without one is drawn flat as before. `tools/hdground_normals.py <Ground> <Normals>` makes them with DeepBump (each picture tiled 3 x 3 so they tile seamlessly; about 1.5 s a picture on the processor).

## Making a pack

1. Get the game's textures. Run the game with `FREEFALL_GROUND_DUMP=<folder>`, and each time a planet loads, all of its ground textures are written to that folder as `<key>.png` (64 × 64). Starting each mission once collects every planet's.
2. Make each one in high definition, keeping its name. Keep the layout: roads, shorelines and the edges between grass, rock and snow are painted into the textures, and neighbouring squares must still meet. Make them tile seamlessly.
3. Put them in `Mods/<mod>/Ground/` (or the zip) and pick the mod.

`tools/hdground.py` does step 2 with [Fooocus](https://github.com/lllyasviel/Fooocus) (Stable Diffusion XL), the way its own **Upscale** works:

```
<Fooocus>/python_embeded/python.exe -s tools/hdground.py --fooocus <Fooocus>/Fooocus
    --in <dump folder> --out Mods/HDGround/Ground [--denoise 0.5] [--lock 3]
```

For each texture it:

1. lays it out 3 × 3, so the redraw sees how it repeats;
2. upscales it 4× with Fooocus's ESRGAN;
3. redraws it with the base model (`--denoise`: how much it may change), prompted by what it looks like (grass, dirt, rock, snow, judged by its colours);
4. takes the middle and blends it into what follows on the right and below, so it tiles;
5. puts back the original's colours at large scale (`--lock`: the radius, in the original's texels), so the layout stays and only the detail is new.

Textures already made are skipped unless you pass `--force`. On an RTX 3080 each one takes about 17 s.
