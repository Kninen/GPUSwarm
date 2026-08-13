# GPU Swarm

Vampire Survivors-style action, with the swarm simulated on the GPU. One C++ codebase builds a native Windows/Linux executable (WebGPU via [wgpu-native](https://github.com/gfx-rs/wgpu-native)) and a browser build (Emscripten + [emdawnwebgpu](https://github.com/google/dawn)).

The stress target is **500,000 enemies** in GPU storage buffers. The CPU only sends a small uniform each frame (player, camera, weapons). Positions never round-trip through the CPU.

![GPU Swarm gameplay](docs/screenshot.png)

## What it does

You walk an open, infinite hash-world. Most of the ground is outdoor tiles; rooms and ruin walls appear only sometimes. Enemies spawn off-camera and slowly ramp toward the cap. Garlic aura, orbiting knives, and bolts kill automatically. XP gems drop under the swarm. WASD to move, mouse-wheel to zoom.

| Key | Action |
|---|---|
| WASD / arrows | Move |
| Shift | Sprint |
| Space | Pause |
| R | Restart |
| G | Overlay: off / tile grid / flow field |
| V | Cycle present mode (native) |
| 1 / 2 / 3 | Target 50k / 200k / **500k** enemies |
| Mouse wheel | Zoom |
| Esc | Quit (native) |

## How the hard parts are solved

**Half a million agents.** Compute shaders dispatch `(count + 255) / 256` workgroups of 256 threads. Enemies, projectiles, gems, and a 128×128 flow field live in storage buffers. The CPU never iterates the swarm.

**No O(n²) pile-up.** A spatial hash (128×128 chunks around the player) lets each enemy sample a capped handful of neighbors. Separation is a short steer, not rigid collision — same idea as Vampire Survivors, so the mass reads as a swarm instead of a physics soup.

**Pathing without a CPU navmesh.** Each frame the GPU seeds distance 0 at the player cell, runs Jacobi relaxation, and stores a downhill vector per cell. Enemies follow that field and slide off walls.

**Infinite map, sparse dungeon.** Walkability is a hash of tile coordinates. Origin is always open. About one in four sectors gets a walled room with a door; some get short ruin walls. No chunk files on disk.

**Browser WebGPU.** Adapter/device requests cannot block inside Asyncify (`emscripten_sleep` / `WaitAny` deadlocks when the JS promise tries to re-enter wasm). The web build returns to the browser each animation frame and polls until GPU init finishes, then starts the game loop. Atlas pixels are preloaded at `/assets/atlas.png` in the wasm filesystem — not a host disk path.

**WGSL rules.** `textureSample` must sit in uniform control flow. Overlay tiles are sampled unconditionally, then mixed, so Dawn in Chrome accepts the shader.

CMake **FetchContent** pulls GLFW and the WebGPU distribution on first configure. You do not vendor those libraries in this repo.

## Build

Needs CMake 3.22+, a C++20 compiler, Git, and network on the first configure.

### Native

```bat
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
```

Or `build-native.bat`. Run `build\Release\swarm.exe` (MSVC) or `build\swarm.exe` (Ninja). CMake copies `wgpu_native` next to the exe.

### Web

Needs [Emscripten](https://emscripten.org/) (`emsdk activate` + `emsdk_env`) and a WebGPU browser (Chrome or Edge).

```bat
emcmake cmake -B build-web -DCMAKE_BUILD_TYPE=Release
cmake --build build-web --config Release
npx --yes serve build-web
```

Or `build-web.bat`, then open `swarm.html` from the printed URL. WebGPU is blocked on `file://`.

### Tests

```bat
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

`test_sim` covers the map, spawn rim, and combat numbers. `swarm --self-test` runs a short GPU combat check (skipped in the Emscripten build).

## Layout

```
src/           game, GPU, shaders, simulation
web/shell.html browser chrome around the wasm module
assets/        packed sprite atlas used at runtime
tests/         CPU simulation tests
third_party/   stb_image.h (public domain, single header)
```

GLFW and WebGPU headers/libs are downloaded into the build directory, not this tree.

## Credits

**Art:** [Kenney Tiny Dungeon](https://kenney.nl/assets/tiny-dungeon) by [Kenney](https://kenney.nl) (CC0 1.0). Support Kenney if you can: [kenney.nl](https://kenney.nl), [support](https://kenney.nl/donate).

**Runtime:** [wgpu-native](https://github.com/gfx-rs/wgpu-native) / [Dawn](https://github.com/google/dawn) via [WebGPU-distribution](https://github.com/eliemichel/WebGPU-distribution), [GLFW](https://github.com/glfw/glfw), [stb_image](https://github.com/nothings/stb).

## License

Code in this repository is MIT (see `LICENSE`). Kenney art remains CC0. stb_image is public domain.
