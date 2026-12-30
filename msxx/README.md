# Metal Slug XX

This is the Xbox 360 download version. Its program is translated ahead of time and runs on the ReXGlue runtime.

- `game/` our part of the game's program: wide picture, 60fps, options, training
- `engine/` our part of the runtime: shaders and HDR, for Direct3D 12 and Vulkan
- `menu/`, `shade/`, `attack/`, `capture/` the menu, shaders, Score attack and recorder of the other games, with the few
  differences XX needs
- `linux/`, `compat/` building for Linux, and small headers for the compiler
- `rexglue.patch` every line of the runtime that we changed
- `UPSTREAM.md` repairs taken over from newer versions of the runtime

## Where it belongs

Get [rexglue-MetalSlugXX](https://github.com/FluffyQuack/rexglue-MetalSlugXX) at the commit named in the first lines of
`rexglue.patch`, with its submodules. Put this folder into it as `xx/`, and apply the patch there. The head of `build.sh`
explains the rest.

Not in here: our changes to the port's own folder, `metalslugxx/`. It has no licence of its own, and we want to ask first.
They are the places in the game that call the code in `game/`, so XX can't be built from this repository yet.

Also not in here: the translated program, which is made from your own copy, the finished recorder library, and the tables that
say how the scenery at the sides is put together. Without the tables the sides stay empty beyond the end of a level's map.

## Soft edges (screen)

Display → Shader list → Soft edges (screen) is an opt-in, source-resolution
corner-coverage shader for the final rendered game image. Unlike the native
Neo Geo Soft edges option, it does not have object identities or layer
transparency; it may also affect in-game HUD pixels. It runs after the
game renderer, with either picture width and with 60fps interpolation,
without changing gameplay state, timing or the renderer’s object ordering.
It uses the same optional librashader pipeline as the other display shaders.

The preset is in `shared/shaders/presets/slug/` in GunRun's source tree.
The standard export and Mac app packaging copy it under
`engine/shaders/slug/`. For a standalone build, copy the three
`soft-edges-screen*` files into `shaders/slug/` alongside the game program.

The Xbox 360 playfield is already composed into a render target when the
published shader hooks receive it. The game-side translated code and port
hooks needed to isolate all contributing objects are not included here,
so native layer-aware processing cannot be implemented or verified in this
checkout.

## Licence

`rexglue.patch` changes files of ReXGlue, which are under the BSD 3-Clause licence
(`LICENSE-rexglue.txt`). `capture/encoders/faac` is FAAC, under the LGPL 2.1 or later. The menu, shader, Score attack and
recorder code comes from the other games and is under the GPL version 3, and so is the rest of our code here.
