# Imposter-Engine

A game engine for rendering large amounts of 3D models at once.

Imposter-Engine is a C++ and raylib renderer built around view-dependent impostors. It bakes multiple views of a model into a texture atlas, then blends between those views when drawing distant instances. Nearby plants use their original 3D meshes.

## Features

- Procedural terrain with dense grass, flowers, and tree groves
- Multi-view impostor baking and distance-based rendering
- Close-up 3D meshes with self-shadowing
- Rotated grass top views for terrain detail
- Animated foliage and drifting volumetric clouds
- Distance fog, bloom, lens flare, and always-on camera motion blur
- Walking, sprinting, jumping, and free flight
- GPU shadow filtering uses texture gather when supported, with a fallback path
- Optional per-pass GPU timing overlay; press **F3** to show or hide it

## Requirements

- Windows x64
- A GPU with OpenGL 3.3 support
- Internet access for automatic dependency installation

The atlas and shadow maps use substantial GPU memory. The program bakes its models when it starts, which may take a while.

## Build and run

1. Run `compile.bat` from the project folder.
2. Launch `imposter.exe` when the build finishes.

The script checks for MSYS2 UCRT64, the C++ compiler, and raylib. If MSYS2 is missing, it tries WinGet first and falls back to downloading the official MSYS2 installer. If the compiler or raylib is missing, it updates MSYS2 and installs the required packages. It also copies the runtime DLLs beside the executable.

To use an existing MSYS2 installation in a custom folder, set the `MSYS2_ROOT` environment variable to that folder before running the script. The default location is `C:\msys64`.

Keep `tree.glb`, `grass.glb`, and `flower.glb` next to the executable. The program loads its assets from the executable's directory.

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
| F3 | Show or hide GPU pass timings |

Walking collides with tree trunks. Branches and leaves are pass-through, and flight has no tree collisions.

## Project files

- `main.cpp` — Renderer, shaders, terrain, movement, and GPU pass timing
- `compile.bat` — Windows build script
- `tree.glb`, `grass.glb`, and `flower.glb` — Source models used for meshes and impostor baking
