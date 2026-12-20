# XLTer

A compact Windows terminal for PowerShell and Command Prompt. XLTer uses the Windows pseudoconsole (ConPTY) to run interactive programs in tabs. Plain text is white on black. Applications can set their own foreground and background colors.

## Download and run

| Download | Choose this if you want to… |
| --- | --- |
| [XLTer for Windows x64](dist/XLTer-windows-x64.zip) | Run the app without installing a compiler |
| [Source code](dist/XLTer-source.zip) | Build the app or run the tests |

1. Download the Windows x64 ZIP. If your browser opens a file preview, select **Download**.
2. Right-click the ZIP in File Explorer and choose **Extract All**.
3. Open the extracted folder and double-click **XLTer.exe**. The first tab opens PowerShell. Click **+** for another PowerShell tab or **CMD** for Command Prompt.

XLTer targets 64-bit Windows 10 version 1809 or later and Windows 11. It uses Windows system libraries and needs no separate Node.js or Electron installation. PowerShell 7 is optional. XLTer looks for `pwsh.exe` and falls back to Windows PowerShell.

To start in a particular directory, open PowerShell there and run the executable by its full path. For example, if you extracted the app to `C:\Tools\XLTer`, run:

```powershell
& "C:\Tools\XLTer\XLTer.exe"
```

The included `XLTer.cmd` launcher starts the terminal in the folder containing the executable.

## Keyboard and mouse

| Action | Shortcut |
| --- | --- |
| Open a PowerShell tab | Ctrl + Shift + T |
| Close the current tab and its session | Ctrl + Shift + W |
| Next / previous tab | Ctrl + Tab / Ctrl + Shift + Tab |
| Find text in the current session | Ctrl + Shift + F |
| Copy selected text | Ctrl + Shift + C |
| Paste | Ctrl + Shift + V |
| Increase / decrease font size | Ctrl + Plus / Ctrl + Minus |
| Reset font size | Ctrl + 0 |
| Scroll one page through history | Shift + Page Up / Shift + Page Down |

Drag to select text. Hold Shift while dragging if an application captures the mouse. Each tab keeps up to 30,000 lines of history. Full-screen programs can use their own scrolling controls.

## Build from source

Use the **source ZIP** above. Extract it to a writable directory, such as `C:\Projects\XLTer`. The directory containing `build.cmd` is the project root. The source package includes libvterm, so there are no submodules to fetch.

### 1. Install the compiler

Install [MSYS2](https://www.msys2.org/) using the default location, then open **MSYS2 UCRT64** from the Start menu. Install the [UCRT64 GCC package](https://packages.msys2.org/package/mingw-w64-ucrt-x86_64-gcc):

```bash
pacman -S --needed mingw-w64-ucrt-x86_64-gcc
```

### 2. Compile and launch

Open **PowerShell**. Adjust the paths if you used different installation directories. The PATH change below applies only to this shell and its child processes.

```powershell
Set-Location 'C:\Projects\XLTer'
$env:Path = "C:\msys64\ucrt64\bin;$env:Path"
gcc --version
g++ --version
.\build.cmd
if ($LASTEXITCODE -eq 0) { .\XLTer.exe }
```

The build compiles libvterm as C and XLTer as C++20. It places object files in `build\` and the executable in the project root. Close running copies of that executable before rebuilding.

## Run the integration tests

The test suite launches real applications. Install PowerShell 7, Node.js and [Git for Windows](https://gitforwindows.org/) for this step. Make sure `pwsh.exe` and `node.exe` are on PATH. The tests expect Vim and less in `C:\Program Files\Git\usr\bin\`.

From the same PowerShell session, run:

```powershell
.\build.cmd test
Get-Content .\result.txt -Tail 1
```

Leave the test window alone while it resizes and switches tabs. A successful run ends with **Failures 0**. The report includes terminal output and local paths. Review it before sharing. The suite checks shell input, Vim and less redraws, cursor bounds, wrapping, scaling, and color output.

To check Unicode rendering in any PowerShell tab, run:

```powershell
Write-Host '❯ ⏵⏵  ✓ ✗  ⠋⠙⠹  ▐▛██▜▌  →  Привет'
```

XLTer draws block elements directly and uses DirectWrite to find fallback fonts for missing glyphs. Rare characters may still require an additional Windows font.

## Troubleshooting

| Symptom | What to check |
| --- | --- |
| PowerShell cannot find gcc or g++ | Run `Get-Command gcc, g++`. Both paths should point to MSYS2's UCRT64 bin directory. |
| The linker reports permission denied | Close XLTer or the test window, then build again from a writable folder. |
| A program prints plain text | Check its color settings. XLTer advertises `xterm-256color` and `truecolor` and clears `NO_COLOR` for child processes. |
| A test fails | Check the first `FAIL` entry in `result.txt`. Shell profiles, custom prompts, missing tools and unexpected keyboard input can affect the checks. |

## Source layout

| Path | Purpose |
| --- | --- |
| `xl.cpp` | Win32 window, tabs, ConPTY sessions, input and terminal rendering |
| `fallback.hpp` | DirectWrite and Direct2D font fallback |
| `vt/` | Bundled libvterm sources with local palette and resize changes |
| `test.hpp` | Integration tests and rendering checks |
| `build.cmd` | Windows build and test entry point |

The bundled libvterm library is distributed under its [MIT license](vt/LICENSE).
