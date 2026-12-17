# Mod compatibility

Mods tested with GLBridge on Geometry Dash 2.2091 and Geode v6.1.0, running
in a Windows 10 bottle on CrossOver 26.3 (Wine 11.0) on an Apple M4 Pro Mac,
where the game gets an OpenGL 2.1 context.

Tested with GLBridge **v0.1.1** (released as GL Compat; v0.2.0 is the same
code under the new name).

| Mod          | Version        | Before fix         | With GLBridge        | Status  | Notes                                      |
|--------------|----------------|--------------------|----------------------|---------|--------------------------------------------|
| Mega Hack    | v9.3.1             | Crashes opening UI | UI and features work | Works   | Everything works.                          |
| Silicate     | 1.1.5          | Crashes on startup | UI and levels work   | Works   | Render not tested yet                    |
| ծBot (tcBot) | 12/13/26 patch | Crashes on startup | UI opens             | Partial | Crashes on level start (known tcBot issue). Versions prior to the UI overhaul likely work. |

Tested a mod that isn't listed here? Open an issue with the mod, its version,
what happened, and the newest file from `geode/logs` (plus
`geode/logs/glbridge-crash.txt` if it exists).
