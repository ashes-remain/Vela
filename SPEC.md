# Vela — Specification

Vela brings a complete, consistent dark look (and later, real Aero-style glass) to the parts of Windows that Microsoft left white.

- **License:** GPL-3.0, open source, always.
- **Platform:** Windows 11 24H2 and newer (build 26100+). Windows 10 may work but is not a target yet.
- **Architecture:** one native C++ DLL that Windows loads into Explorer by itself. No background process, no service, no tray icon.

---

## Guiding rules

1. **Consumes nothing.** No resident process. Code only runs when Windows draws something Vela cares about.
2. **Selective, never global.** Vela only touches Windows' own windows. Third-party apps (WinRAR, installers, games) are never modified.
3. **Never a flashbang.** If something can't be darkened properly, it stays as Windows drew it rather than being half-broken.
4. **Fail safe.** A Vela bug must never leave anyone with a broken desktop.

---

## v0.1 — Dark mode (this build)

### What gets darkened
Classic Win32 dialogs shown by Explorer, while Windows is in dark mode:

| Area | Examples |
|---|---|
| Properties dialogs | File, folder and drive Properties, every tab (General, Security, Details, Customize, Sharing...) |
| Run dialog | Win+R |
| Folder Options | View tab tree, checkboxes, buttons |
| Other Explorer dialogs | Format, rename/confirm prompts, Advanced Security Settings |
| Controls inside them | Buttons, checkboxes, radio buttons, group boxes, text fields, combo boxes and their drop-downs, list views and headers, tree views, scroll bars, tab strips, title bars |
| Menus | Classic context menus opened inside Explorer |

### How it works
- **Loading:** `regsvr32` registers Vela as a shell extension (Browser Helper Object + Drive folder extension). Explorer loads it by itself. In any other process Vela refuses to load.
- **Detection:** one hook on `win32u!NtUserCreateWindowEx` sees every window Explorer creates. Classic dialogs (`#32770`) are marked dark; controls created inside a marked dialog are themed as they appear.
- **Painting:** native dark themes where Windows has them (`DarkMode_Explorer`, `DarkMode_CFD`, `ItemsView`), plus Vela's own painting where Windows has none:
  - dialog backgrounds and control colors (`WM_CTLCOLOR*`),
  - the tab strip of property sheets (fully drawn by Vela),
  - checkbox / radio / group box captions (hooked `DrawThemeText` / `DrawThemeTextEx`, active only while a Vela-themed button is painting),
  - list view headers (custom draw),
  - custom controls that paint straight from the system palette (for example the Security tab's permission list): while they paint, `GetSysColor` / `GetSysColorBrush` answer with Vela's dark colors.
- **Respecting apps:** if a dialog paints a control with its own custom brush or text color, Vela keeps it.
- **Follows Windows:** only applies while *Settings → Personalization → Colors → Choose your mode* is Dark (and High Contrast is off). Switching modes applies to dialogs opened afterwards.

### Colors (Windows 11 dark palette, configurable)

| Key | Default | Used for |
|---|---|---|
| `Background` | `202020` | Dialog background |
| `Surface` | `2B2B2B` | Tab pane and property pages |
| `Control` | `1C1C1C` | Text fields, lists, trees |
| `Text` | `FFFFFF` | Text |
| `DisabledText` | `787878` | Disabled text |
| `Border` | `3D3D3D` | Tab borders |

### Configuration
`config.ini` next to `Vela.dll`. Changes apply after restarting Explorer.

```ini
[Vela]
Enabled=1        ; 0 = load but do nothing
DarkDialogs=1
DarkMenus=1
Log=1            ; writes %LOCALAPPDATA%\Vela\vela.log
ExperimentalDirectUI=1  ; try the dark palette on DirectUI areas

[Colors]
Background=202020
Surface=2B2B2B
Control=1C1C1C
Text=FFFFFF
DisabledText=787878
Border=3D3D3D
```

### Safety
- **Crash guard:** if Explorer dies within 30 seconds of loading Vela two times in a row, Vela switches itself to safe mode and stays off. Running `install.cmd` again clears it.
- **Fault isolation:** any crash inside Vela's own code is caught; Vela switches itself off for the rest of the session instead of taking Explorer down.
- **Escape hatch:** hold **Esc** while Explorer starts to skip Vela for that session.
- **Clean uninstall:** `uninstall.cmd` unregisters, restarts Explorer and removes the files.

### Install
- Manual: run `install.cmd` (copies to `C:\Program Files\Vela`, registers, restarts Explorer).
- Custom ISO / RunMeFirst: `regsvr32 /s "C:\X\Prog\Vela\Vela.dll"` before Explorer is restarted.

### Known limits of v0.1
- Only dialogs shown by Explorer itself. Tools that run in their own process (Device Manager and Disk Management in `mmc.exe`, Control Panel applets in `rundll32.exe`, System Properties) come with the per-program loader in v0.2.
- DirectUI surfaces stay as Windows draws them: the Control Panel home pages and the file copy/move progress window. The *Previous Versions* list gets an experimental dark palette (`ExperimentalDirectUI=1`).
- Tabs don't show a hover highlight yet.

---

## Roadmap

| Version | Goal |
|---|---|
| **v0.1** | Dark Explorer dialogs and menus (this build) |
| v0.2 | Per-program loader: darken `mmc.exe`, `rundll32.exe`, System Properties and other Windows tools; DirectUI surfaces (Control Panel, file operations) |
| v0.3 | Transparent Explorer windows ("open the curtains") |
| v0.4 | Vela Glass: real Aero glass inside DWM, with configurable blur |
| later | Taskbar, Start menu, notification center; settings app (runs only when opened) |
