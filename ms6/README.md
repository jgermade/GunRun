# Metal Slug 6

Metal Slug 6 ran on the Atomiswave, not the Neo Geo. Its program is translated ahead of time. Graphics and sound come from
a fork of Flycast.

- `core/` what we added to the emulator core: wide picture, 60fps, the sides of still pictures
- `player/` the program with the window, the menu and the sound
- `flycast.patch` every line of the fork that we changed
- `build.sh`, `linux.sh`, `linux.cmake` building

## Where it belongs

Get [Dolphin Blue - Recomp](https://github.com/PocketLucho/Dolphin-Blue---Recomp) at the commit named in the first line
of `flycast.patch`, with its submodules. Put this folder into it as `ms6/`, and apply the patch there. The head of
`build.sh` lists what else it needs. The folders it expects can be set by environment variables.

The translated program is made from your own `mslug6.zip` with the translator in that project. It is not in here, and the
script we used to run it isn't yet either.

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

Flycast receives textured GPU polygons from the recompiled game. A single
sprite or scenery object can be assembled from multiple textured quads.
The existing 60fps hook captures polygon positions and object IDs, not
complete, independently composited object images. This screen-space
alternative does not try to smooth isolated atlas tiles and risk introducing
seams or changing blend/priority behaviour.

## Licence

`flycast.patch` changes files of Flycast and of the fork, so it is under their licence, the GNU GPL version 2
(`LICENSE-Flycast.txt`). Most of those files say "or any later version". `core/` and `player/` are ours. The player uses
the menu shared with the other games and is under the GPL version 3.
