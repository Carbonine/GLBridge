<h1 align="center"><img src="assets/banner.png" alt="GLBridge" width="520"></h1>

<p align="center">
  <a href="https://github.com/Carbonine/GLBridge/actions/workflows/build.yml"><img alt="Build" src="https://img.shields.io/github/actions/workflow/status/Carbonine/GLBridge/build.yml?branch=main&label=build"></a>
  <img alt="Version" src="https://img.shields.io/badge/dynamic/json?url=https%3A%2F%2Fraw.githubusercontent.com%2FCarbonine%2FGLBridge%2Fmain%2Fmod.json&query=%24.version&label=version&color=7ed321">
  <img alt="Geode" src="https://img.shields.io/badge/Geode-v6.1.0-f2b33d">
  <img alt="Geometry Dash" src="https://img.shields.io/badge/Geometry%20Dash-2.2091-3fa9f5">
  <img alt="Platform" src="https://img.shields.io/badge/platform-CrossOver%20%2F%20Wine-8e44ad">
  <a href="LICENSE"><img alt="License" src="https://img.shields.io/github/license/Carbonine/GLBridge"></a>
</p>

OpenGL 3 support for Geode mods on CrossOver/Wine.

Runs OpenGL 3 / GLSL 1.30+ mods on an OpenGL 2.1 context, such as Geometry
Dash under CrossOver or Wine on macOS (which reports `OpenGL 2.1 Metal`).

See [about.md](about.md) for what it does, and
[COMPATIBILITY.md](COMPATIBILITY.md) for which mods have been tested.

## Layout

- `src/glsl_translate.*`: GLSL 1.30+ to 1.20 translator. No GL or Windows
  dependencies.
- `src/gl_shim.*`: GLEW table patching, GL 3 emulations, shader and uniform
  wrappers.
- `src/crash_trace.*`: writes `geode/logs/glbridge-crash.txt` when something
  calls a NULL function (usually a missing GL function).
- `src/main.cpp`: Geode hooks (`wglGetProcAddress`, `glewInit`,
  `CCEGLView::swapBuffers`).
- `test/translate_test.cpp`: translates shader files so they can be checked
  with `glslangValidator`.

## Building

Builds run on GitHub Actions (`.github/workflows/build.yml`); the `.geode`
file is in the "Build Output" artifact. Locally, use the Geode CLI:
`geode build`.

To test the translator on Linux:

```sh
g++ -std=c++20 -o translate_test test/translate_test.cpp src/glsl_translate.cpp
./translate_test shader.vert shader.frag
glslangValidator shader.frag.120.frag
```

## Installing

Download `carbonine.glbridge.geode` from the
[latest release](https://github.com/Carbonine/GLBridge/releases/latest) and
put it in `geode/mods`. If you used an earlier test build, delete the old
`carbonine.gl-compat.geode` first.

Development builds are on the Actions tab, in each run's **Build Output**
artifact.

## Releasing

Add a `## vX.Y.Z` section to [changelog.md](changelog.md), set the same
version in `mod.json`, then push a tag with that name (`git tag vX.Y.Z && git
push origin vX.Y.Z`). CI builds the mod and publishes a GitHub release with
the `.geode` file and that changelog section.

## License

GPL-3.0-or-later. See [LICENSE](LICENSE).
