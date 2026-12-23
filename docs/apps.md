# XIE apps and shortcuts

Open apps from the **Start menu** (the green dinosaur button, bottom left) or by double-clicking a desktop icon. Drag windows by the title bar; minimize or close with the buttons at the top right. Open windows show on the taskbar.

Keys below come from the app sources and the in-OS Help.

| App | What it does | Keys |
|---|---|---|
| **Files** | Browse the data drive; Places list jumps to Music, Videos, Pictures, Documents. Opens files in the right app | Enter/double-click open, Backspace up, Up/Down/PgUp/PgDn/Home/End move, `N` new folder, `R` rename, `C` copy, `X` cut, `V` paste, Del delete (asks). Drag a file onto a folder to move it |
| **Notepad** | Text editor (files up to 64 KB). Buttons New / Open / Save / Save As; a name without a folder goes to Documents; `*` = unsaved | Type, arrows, Home, End, PgUp, PgDn, Backspace, Del |
| **Pictures** | BMP and baseline JPEG viewer (up to 2048x1536); **Wallpaper** button sets the desktop picture | Left/Right (or `P`/`N`/Space) previous/next |
| **Media Player** | Music (.wav) and video (.xvd) with playlists, search, sorting and a visualizer | Space play/pause, `N`/`P` next/previous, `S` stop, `H` shuffle, `R` repeat, `/` search, Esc leave video, Left/Right volume (10 s jump in video), Enter play. Details in [media-player.md](media-player.md) |
| **Calculator** | Basic calculator | digits, `+ - * /`, `=` or Enter, `C` or Esc clear, Backspace |
| **Clock** | Analog/digital clock and calendar | Left/Right (or the arrows) change month, `T` back to today |
| **Terminal** | Command line: `help clear about uptime mem ls cat touch write edit rm cp mv find wc save load disk programs run tasks spawn kill beep tune reboot` ... | Type commands, Tab completes |
| **Paint** | Canvas with tools Pencil, Brush, Eraser, Fill, Line, Rectangle, Filled rect, Pick colour, a 28-colour palette and Clear | Mouse |
| **Snake** | Classic Snake in a text window with a menu for speed/colour | Arrows, Enter, Esc |
| **Minesweeper** | Beginner board, 9x9 with 10 mines | Mouse; `F` toggles flag mode, `R`/`N` new game |
| **Settings** | Tabs: Personalize (wallpaper), Date and Time, Sound and Mouse, About XIE. Saved to `/System/settings.txt` | Mouse |
| **Task Manager** | Lists open windows ("tasks") | Up/Down, Del ends the selected task |
| **Help** | Built-in topics: Getting started, Files, Notepad, Media Player, Pictures, Settings, The data drive, Keyboard shortcuts, Troubleshooting, About | Up/Down to pick, scroll |
| **System Info** | System Properties window (memory, disk, etc.) | — |

General: Esc closes menus and dialogs, arrows move in lists, Enter opens/confirms.

Without a mouse (works with the built-in keyboard and a USB keyboard):

| Keys | What it does |
|---|---|
| Alt + arrow keys | move the pointer (add Ctrl for bigger steps) |
| Alt + Enter | click at the pointer |
| Ctrl + Alt + T | open the Terminal |
| Ctrl + Alt + M | open or close the XIE menu (then arrows and Enter) |
| Alt + Tab | bring the next window to the front |
| Alt + F4 | close the front window |

Notes: Terminal, Snake and the older Notes/Files/Settings are the original text-mode apps running in windows (`gapp_textwin.cpp`); the newer Files, Notepad and Settings apps replace them in daily use. I did not run every app to confirm each key; check the source `gapp_*.cpp` if one differs.
