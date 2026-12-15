# Changelog

## v0.2.0

First release.

GLBridge lets Geode mods built for OpenGL 3 run on the OpenGL 2.1 context that
Geometry Dash gets under CrossOver/Wine on macOS.

- Fills in missing OpenGL 3 functions (framebuffer blits, vertex array
  objects, fence syncs, `glMapBufferRange`, `glGetStringi` and more) from
  OpenGL 2.1 extensions or small emulations.
- Translates GLSL 1.30+ shaders to GLSL 1.20, including explicit attribute
  and uniform locations and sampler bindings.
- Hooks `wglGetProcAddress`, so mods with their own GL loader (such as Dear
  ImGui's) are covered too.
- Writes `geode/logs/glbridge-crash.txt` when something calls a missing
  function, to make reports easier.

See [COMPATIBILITY.md](https://github.com/Carbonine/GLBridge/blob/main/COMPATIBILITY.md)
for tested mods.

**Install:** put `carbonine.glbridge.geode` in your `geode/mods` folder. If
you used an earlier test build, delete `carbonine.gl-compat.geode` first.
