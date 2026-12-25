# Developing

> _Prerequisites_: You have successfully built, flashed, and configured your robot, and installed the tools in [Software](3_software.md).

## Setting up SvelteKit

### Proxy Configuration for Development

The app opens its WebSocket at `ws://<address>/api/ws`.
With an address set on the start page or on `/connection`, the browser talks to the robot directly.
With no address, the app uses the host that serves it, so in development the Vite proxy in `app/vite.config.ts` forwards `/api` to the robot:

```ts
server: {
    proxy: {
        '/api': {
            target: 'http://spot-micro.local/', // Here
            changeOrigin: true,
            ws: true
        }
    }
},
```

The factory hostname is `spot-micro-<id>.local`, so change the target to your robot's hostname or IP, or set the address in the app instead.

> Changes require a restart of the development server.

### Development server

```sh
cd app
pnpm install
pnpm proto
pnpm dev
```

`pnpm proto` writes the generated protobuf bindings to `app/src/lib/platform_shared`, which git ignores, so run it again after a change in `platform_shared/*.proto`.
`pnpm dev` runs `pnpm model` first, which copies the simulation models from `simulation/src/resources` into `app/static`.

## Before a pull request

CI runs the checks below for the paths they cover, on every push and pull request to `master`.
Run the ones for the code you changed.

### Web app (`app/`)

```sh
cd app
pnpm install
pnpm proto
pnpm lint        # prettier --check . && eslint .
pnpm check       # svelte-kit sync && svelte-check
pnpm test        # Vitest unit tests, once
pnpm build       # the hosted app, as the Deploy GitHub Pages workflow builds it
```

- `pnpm format` rewrites the files with Prettier (`app/.prettierrc`).
- `pnpm test:unit` runs Vitest in watch mode. Use `pnpm exec vitest run tests/unit/<file>.spec.ts` for one file.
- The simulation runs the firmware's own motion code, which `pnpm motion` compiles to WebAssembly (`app/scripts/build_motion.js`); `pnpm dev`, `pnpm build` and the unit tests run it too, and it rebuilds only when that code changes.
  It needs the nanopb submodule, Python, and Emscripten: `em++` on `PATH` or `$EMSDK`, or the Docker image pulled once with `docker pull emscripten/emsdk:7.0.5`.
  Without them the rest of the app works, but the simulation does not load and its tests fail.
- Tests are in `app/tests/unit`. They mount pages and components in jsdom, and the socket tests talk to a real WebSocket server.

This is the `Frontend Tests` workflow, triggered by changes in `app/**` and `simulation/src/resources/**`, and in the firmware code the app's simulation runs (`esp32/src/motion.cpp`, `esp32/include/**`, `esp32/test/host/**`, `platform_shared/**`).

### Firmware (`esp32/`, `platform_shared/`, `boards/`, `platformio.ini`)

The `PlatformIO CI` workflow builds all six environments with PlatformIO Core 6.1.19:

```sh
pio run -e esp32-camera
pio run -e esp32dev
pio run -e esp32-wroom-camera
pio run -e esp32-s3-n8r2
pio run -e seeed-xiao-esp32s3
pio run -e esp32-p4
```

Build at least the environment you changed, and the others when you touched shared code.
Format C++ with ClangFormat 18.1.8 (`esp32/.clang-format`), as `uvx --from clang-format==18.1.8 clang-format -i <files>`: other releases format differently, and CI checks every tracked firmware source but the generated headers in `esp32/.clang-format-ignore`.

### Firmware host tests (`esp32/`, `platform_shared/`, `app/src/lib/simulation/firmware/`)

The `Firmware Host Tests` workflow compiles the firmware headers with a C++20 host compiler (`$CXX`, or `g++`) and runs them.
It needs the nanopb submodule.
From the repository root:

```sh
uv run --with protobuf --with grpcio-tools python esp32/scripts/compile_protos.py
uv run --with protobuf --with grpcio-tools python esp32/scripts/pack_animations.py
uv run --with pytest pytest -q esp32/test/scripts esp32/test/host
uv run python esp32/test/host/export_firmware_traces.py
uv run python esp32/test/host/export_animation_traces.py
cd app
pnpm proto
pnpm exec vitest run tests/unit/firmware-motion.spec.ts tests/unit/animation-player.spec.ts
```

- `esp32/test/scripts` tests the secrets check, and `esp32/test/host` builds and runs each C++ test program.
- `export_firmware_traces.py` regenerates `app/tests/fixtures/firmware-trace-*.json` from the firmware code. The app's kinematics, its WebAssembly build of the motion code and the simulation's NumPy port are tested against them, so commit the regenerated files when the motion code changes.
- `export_animation_traces.py` does the same for the animation player: it regenerates `app/tests/fixtures/animation-trace-*.json` from the built-in clips, which pin `app/src/lib/animation/player.ts`. Run `esp32/scripts/pack_animations.py` first when a clip in `animations/` changed.

### Simulation (`simulation/`, `platform_shared/`)

The `Simulation Tests` workflow needs Python 3.13 or newer and uv:

```sh
cd simulation
uv sync --locked
uv run python gen_protos.py
uv run pytest -q
```

It also runs when `app/static/spot_micro.urdf.xacro`, `app/static/yertle.URDF` or `app/static/URDF/**` change.
The workflow skips torch and its CUDA wheels, which no test imports, and runs every later `uv run` with `--no-sync` so they stay out.
It regenerates `app/tests/fixtures/firmware-trace-*.json` from the firmware before the tests, so it also runs when `esp32/include/**` or `esp32/test/host/**` change.
It also runs for changes in the firmware code the virtual robot is built from (`esp32/src/**`, `esp32/include/**`, `esp32/test/host/**`).
The virtual robot's tests need the nanopb submodule and its headers: run `uv run python ../esp32/scripts/compile_protos.py` in `simulation/` first.
The workflow builds the virtual robot, a robot on this computer from the firmware's own C++, and runs `release_smoke.py` against it; `uv run python virtual_robot.py --port 8765` serves it for `pnpm dev` at the address `localhost:8765`, without WiFi, the web server, I2C timing or FreeRTOS scheduling (see `simulation/README.md`).
`uv run python export_gait_trace.py` regenerates `app/tests/fixtures/pico-gait-trace.json`, which the app's `pico-gait.spec.ts` checks.

### Protobuf schemas (`platform_shared/`)

The `Proto Build` workflow compiles the schemas for the firmware (`python esp32/scripts/compile_protos.py`) and for the app (`pnpm proto`).
A schema change must build for both, and for the simulation (`gen_protos.py`).

It also checks the wire numbers against `platform_shared/wire_golden.json`, which lists every enum value and every message field with its number.
A renumbered or removed field or enum value fails the check, because peers built from the older schemas decode by those numbers.
Remove a field or value only by reserving its number.
After adding to a schema, update the golden and commit it with the change:

```sh
uv run --with protobuf --with grpcio-tools python platform_shared/wire_golden.py           # update
uv run --with protobuf --with grpcio-tools python platform_shared/wire_golden.py --check   # what CI runs
uv run --with protobuf --with grpcio-tools --with pytest pytest -q platform_shared
```

## Releases

Pushing a tag `v*` runs the `Release` workflow: it builds all environments and publishes each `firmware.factory.bin` as `<environment>.factory.bin` on a GitHub release, then redeploys the web flasher.
It publishes only once the firmware host tests, the simulation tests (with the release smoke check) and the frontend tests pass on the tagged commit, since their pushes run only for the paths they cover.
The `Deploy GitHub Pages` workflow publishes the hosted app and the flasher on every push to `master`.
