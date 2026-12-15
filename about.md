# GLBridge

OpenGL 3 support for Geode mods on CrossOver/Wine.

Some mods (for example Silicate) are written for OpenGL 3 and GLSL 1.30+.
When Geometry Dash runs through CrossOver or Wine on macOS, the game only gets
an **OpenGL 2.1** context, so those mods crash or render nothing.

This mod fills the gap at runtime. It does nothing on a normal OpenGL 3+ PC.

## What it does

- Fills in missing OpenGL 3 functions in the game's GLEW table with their
  OpenGL 2.1 extension equivalents (framebuffer blits, vertex array objects,
  and so on), or with small emulations (fence syncs, `glMapBufferRange`,
  `glGetStringi`).
- Translates GLSL 1.30+ shaders to GLSL 1.20 when they are compiled:
  `in`/`out` become `attribute`/`varying`, fragment outputs become
  `gl_FragColor`/`gl_FragData`, `texture()` becomes `texture2D()` and so on.
- Emulates explicit attribute and uniform locations (`layout(location = N)`)
  and sampler bindings.
- Hooks `wglGetProcAddress` so mods with their own GL loader (such as Dear
  ImGui's) get the same treatment.

If a translated shader still fails to compile, the error and the translated
source are written to the Geode log. If the game calls a missing function, a
short report is written to `geode/logs/glbridge-crash.txt`.
