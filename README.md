# Imposter-Engine

A game engine for rendering large amounts of 3D models at once.

Imposter-Engine is a C++ and raylib renderer built around view-dependent impostors. It bakes multiple views of a model into a texture atlas, then blends between those views when drawing distant instances. Nearby plants use their original 3D meshes.

## Features

- Procedural terrain with dense grass and tree groves
- Multi-view impostor baking and distance-based rendering
- Close-up 3D meshes with self-shadowing
- Rotated grass top views for terrain detail
- Animated foliage and drifting volumetric clouds
- Distance fog, bloom, lens flare, and always-on camera motion blur
- Walking, sprinting, jumping, and free flight

## Requirements

- Windows
- A GPU with OpenGL 3.3 support
- MSYS2 UCRT64 with `g++` and raylib for building

The atlas and shadow maps use substantial GPU memory. The first launch may take a while while models are baked.

## Build and run

1. Install raylib and the C++ compiler in the MSYS2 UCRT64 environment.
2. Make sure `C:\msys64\ucrt64\bin` exists. If your installation is elsewhere, update `BIN` in `compile.bat`.
3. Run `compile.bat`.
4. Launch `imposter.exe` from the project folder.

Keep `tree.glb`, `grass.glb`, and the runtime DLLs next to the executable. The program loads its assets from the executable's directory.

## Controls

| Control | Action |
| --- | --- |
| WASD | Move |
| Mouse | Look |
| Shift | Sprint or fly faster |
| Space | Jump or fly up |
| Double Space | Toggle flight |
| Ctrl | Fly down |
| Mouse wheel | Adjust flight speed |
| Middle mouse | Pan while flying |
| Esc | Release the mouse |
| Left click | Capture the mouse again |

Walking collides with tree trunks. Branches and leaves are pass-through, and flight has no tree collisions.

## Project files

- `main.cpp` — Renderer, shaders, terrain, and movement
- `compile.bat` — Windows build script
- `tree.glb` and `grass.glb` — Source models used for meshes and impostor baking
