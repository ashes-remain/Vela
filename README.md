# Vela ⛵

**Dark mode for the parts of Windows that stayed white.**

Windows 11's dark mode stops at the old dialogs: open a file's Properties at 3 AM and you get a flashbang. Vela fixes that — Properties dialogs, Run, Folder Options and other classic Explorer dialogs go properly dark, controls and all.

- **Lean:** one small DLL that Explorer loads by itself. No background app, no service, no tray icon.
- **Selective:** only Windows' own dialogs. Third-party apps are never touched.
- **Safe:** a crash guard, fault isolation and an Esc-key escape hatch. A Vela bug never leaves you with a broken desktop.
- **Open source:** GPL-3.0, always.

> **Status: v0.1 beta.** Dark mode only. Real Aero glass is on the roadmap.

## Install
1. Download `Vela-x64.zip` from the [Releases](https://github.com/ashes-remain/Vela/releases) page (or the latest build artifact from [Actions](https://github.com/ashes-remain/Vela/actions)).
2. Extract it anywhere and run **`install.cmd`** (it asks for administrator rights, copies Vela to `C:\Program Files\Vela` and restarts Explorer).
3. Make sure Windows is in dark mode: *Settings → Personalization → Colors → Choose your mode → Dark*.
4. Right-click any file → **Properties**.

**Custom ISO / unattended setup:** copy the files anywhere and run `regsvr32 /s "<folder>\Vela.dll"` before Explorer starts (or restarts).

## Uninstall
Run `uninstall.cmd` from `C:\Program Files\Vela`.

## If something goes wrong
- **Hold Esc** while Explorer starts (or restarts) to skip Vela for that session.
- If Explorer stops twice in a row right after loading Vela, Vela turns itself off (safe mode). Run `install.cmd` again to re-enable it.
- The log is at `%LOCALAPPDATA%\Vela\vela.log`. Please attach it to bug reports.

## Settings
Edit `C:\Program Files\Vela\config.ini`, then restart Explorer. You can switch features off and change every color. See [SPEC.md](SPEC.md) for details.

## Requirements
Windows 11 24H2 or newer (build 26100+), x64. Windows 10 may work but isn't tested yet.

## Building
Visual Studio 2022 or newer with the C++ workload, then:
```
cmake -S . -B build -A x64
cmake --build build --config Release
```
GitHub Actions builds every push; tags starting with `v` publish a pre-release.

## Credits
- [MinHook](https://github.com/TsudaKageyu/minhook) by Tsuda Kageyu (BSD-2-Clause), vendored in `third_party/minhook`.
- Techniques learned from [ExplorerBlurMica](https://github.com/Maplespe/ExplorerBlurMica), [Win32 UI Modernizer](https://windhawk.net/mods/win32-ui-modernizer) and [win32-darkmode](https://github.com/ysc3839/win32-darkmode). Vela's code is its own.

## License
[GPL-3.0](LICENSE)
