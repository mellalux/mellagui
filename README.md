# MellaGUI

**A whole Linux desktop you can try in about ten minutes, in a window, without installing anything.**

Terminal, files, editor, TV, music, photos, a dozen games and a cat. One `make`, no toolkits to pull in, no X11: the compositor and
every program are written from scratch in C and need only libc and `libdrm`.

[**Try it now**](#try-it-now) · [Take a look around](#a-look-around) · [What is in the box](#what-is-in-the-box) · [Put it on your machine](#make-it-your-desktop)

![The desktop: the file manager and the editor tiled side by side, the panel on top and the dock below](docs/screenshots/desktop.jpg)

*(MellaGUI = **Mella's Graphical User Interface**)*

## Try it now

On Ubuntu or Debian, inside the desktop you already use (GNOME, KDE Plasma, Sway or WSL on Windows):

    sudo apt install git build-essential pkg-config libdrm-dev
    git clone https://github.com/mellalux/mellagui.git mellagui && cd mellagui && make
    build/mellagui

MellaGUI opens as one ordinary window. Press the **launcher** in the dock and click around; F11 makes it full screen, and closing
the window ends it. Nothing is installed on your system.

## Why you might keep it

* **It is all there on the first start.** No shopping for a bar, a launcher, a lock screen, a file manager and a screenshot tool,
  and no afternoon of gluing them together. They are built in and look like they belong together.
* **It is yours to change.** Themes, fonts, wallpapers, every shortcut, the panel, the dock and the menu: from the settings panel
  or one plain text file.
* **It does more than a desktop usually does.** Watch TV, scan a page, equalize the whole computer's sound, switch the lamps at
  home, unlock the screen with your face.
* **It gives old hardware something to do.** It is developed on Intel HD 4000 graphics and works without a GPU renderer too.
* **You can read all of it.** The Wayland server, the H.264 encoder, the font rasteriser, the mail client and the chess engine are
  in this one repository, with about 1900 end-to-end tests.
* **It has a pet.** Tom walks on the desktop, hunts mice and sleeps in a room with a window that shows the real weather.
  Filip the turtle swims there too.

## A look around

| | |
|---|---|
| ![The launcher](docs/screenshots/launcher.jpg) **Launcher**: every program, search, a calculator | ![The overview](docs/screenshots/overview.jpg) **Overview**: all windows at once |
| ![The screensaver's room](docs/screenshots/matrix.jpg) **The Matrix room**, where Tom and Filip live | ![Settings](docs/screenshots/settings.jpg) **Settings**: themes, keyboard, display, sound |
| ![File viewer](docs/screenshots/viewer.jpg) **Viewer**: pictures and video | ![Disk usage](docs/screenshots/du.jpg) **Disk usage**: what eats the disk |
| ![Terminal](docs/screenshots/terminal.jpg) **Terminal**: tabs, true colour, zoom | ![PDF viewer](docs/screenshots/pdf.jpg) **PDF viewer**: pages, search, print |
| ![Music](docs/screenshots/music.jpg) **Music**: albums, playlists, network folders | ![Smart home](docs/screenshots/smart.jpg) **Smart home**: lamps, blinds, sockets (demo devices) |
| ![Cameras](docs/screenshots/cctv.jpg) **Network cameras** (here with test pictures) | |

### Make something

| | |
|---|---|
| ![Paint](docs/screenshots/paint.jpg) **Paint**: layers, effects, text | ![Draw](docs/screenshots/draw.jpg) **Draw**: vector graphics, SVG |
| ![Synth](docs/screenshots/synth.jpg) **Synth**: a keyboard that teaches songs | ![Equalizer](docs/screenshots/equalizer.jpg) **Equalizer**: of the whole computer |

### Play

| | | |
|---|---|---|
| ![Blocks](docs/screenshots/blocks.jpg) **Blocks**: build, mine, fight goblins | ![Tom's Cellar](docs/screenshots/cellar.jpg) **Tom's Cellar**: first person, with a level editor | ![Chess](docs/screenshots/chess.jpg) **Chess** |
| ![Solitaire](docs/screenshots/solitaire.jpg) **Solitaire** | ![Mahjong](docs/screenshots/mahjong.jpg) **Mahjong** | ![Tetris](docs/screenshots/tetris.jpg) **Tetris** |
| ![Nine Lives](docs/screenshots/hop.jpg) **Nine Lives** | ![Rooftop Tom](docs/screenshots/rooftop.jpg) **Rooftop Tom** | ![Sokoban](docs/screenshots/sokoban.jpg) **Sokoban** |
| ![Draughts](docs/screenshots/draughts.jpg) **Draughts** (kabe) | ![Gomoku](docs/screenshots/gomoku.jpg) **Gomoku** | ![Reversi](docs/screenshots/reversi.jpg) **Reversi** |

## What is in the box

| | programs |
|---|---|
| **Desktop** | compositor and window manager (tiling, overview, workspaces, HiDPI), panel, dock, launcher, gadgets, notifications, screen lock with face unlock, login screen, screensaver, on-screen keyboard |
| **Everyday** | terminal, two-pane file manager (SMB and SFTP too), text editor, viewer, archiver, calculator, calendar, PDF viewer, scanner, mail |
| **Media** | TV and radio from the internet, music player, photo album with faces and a map, camera, network cameras, screen recorder, screenshots with marks |
| **System** | settings, processes and services, server settings, disk usage, Bluetooth, monitor controls (DDC/CI) |
| **Home and world** | smart home (Smart Life / Tuya), weather (Estonia), stocks |

Every program is a `build/mellagui-*` binary. The longer descriptions are in [docs/USAGE.md](docs/USAGE.md).

## Make it your desktop

Liked what you saw in the window? Give it the whole screen. Build first as above; on Fedora the packages are
`gcc make pkgconf-pkg-config libdrm-devel`, on Arch `base-devel libdrm`.

### On a real console

    sudo usermod -aG video,input $USER        # only if logind cannot hand out the devices; log in again

Switch to a free text console (**Ctrl+Alt+F3**), log in, and start it with a safety timeout so a mistake cannot trap you:

    build/mellagui --timeout 60 --log-file ~/mellagui.log

**Super+Shift+E** quits, **Ctrl+Alt+F1..F12** switches consoles. If the screen stays stuck, run `pkill mellagui` from another
console or over ssh. [docs/HARDWARE.md](docs/HARDWARE.md) is the checklist for a new machine.

### Install it

    make install              # build, then sudo: programs in /usr/local, the login screen, the docs
    sudo make enable-greeter  # optional: MellaGUI's own login screen (docs/GREETER.md)

## Keys to remember

| key | action |
|---|---|
| Super+Enter | terminal |
| Super+R | run a command |
| Super+Q | close the window |
| Alt+Tab / Super+Tab | switch windows |
| Super+1..8 (+Shift) | go to a workspace (take the window there) |
| Super+arrows | tile left / right, maximize, restore |
| Super+Space | next keyboard layout (US, Estonian, German, Finnish) |
| Super+L | lock the screen |
| Super+I | settings |
| Print | screenshot |
| Super+Shift+E | quit |

All of them can be changed in Settings or in `~/.config/mellagui/mellagui.conf`.

## Packages for the extras

MellaGUI starts on a bare system, but some parts are a front end for a program of your distribution and stay empty, dimmed or
silent without it. Package names are Ubuntu 24.04's.

| For | Packages |
|---|---|
| Sound: volume, outputs, chimes, the equalizer | `pipewire-pulse` `wireplumber` `pipewire-bin` `pulseaudio-utils` `alsa-utils` |
| **The synth's real instruments** (all the General MIDI sounds, drum kits, chords and bass) | `fluid-soundfont-gm` (or any `.sf2` in `~/.local/share/soundfonts`) |
| TV, radio, videos, recording sound | `ffmpeg` |
| Bluetooth | `bluez` `libspa-0.2-bluetooth` |
| Network and Wi-Fi | `network-manager` |
| Graphics acceleration | `libegl1` `libgles2` `libgbm1` `libgl1-mesa-dri` |
| Network drives and SSH servers in the file manager | `smbclient` `openssh-client` |
| PDF viewer | `poppler-utils` |
| Printing | `cups-client` and a running CUPS |
| Scanning | `sane-utils`, for network scanners `sane-airscan` too |
| USB sticks and external disks | `udisks2` |
| Mail | `openssl` |
| Smart home, weather, stocks, TV lists | `curl` |
| "Show in folder" from browsers | `xdg-utils` `zenity` |
| Smooth text | `fonts-dejavu-core` (or any `.ttf`) |

Everything at once:

    sudo apt install pipewire-pulse wireplumber pipewire-bin pulseaudio-utils alsa-utils fluid-soundfont-gm \
                     ffmpeg bluez libspa-0.2-bluetooth network-manager \
                     libegl1 libgles2 libgbm1 libgl1-mesa-dri \
                     smbclient openssh-client poppler-utils cups-client sane-utils sane-airscan udisks2 \
                     openssl curl xdg-utils zenity fonts-dejavu-core

The sound server runs in your own session (`systemctl --user enable --now pipewire pipewire-pulse wireplumber`), Bluetooth and
the network as system services (`sudo systemctl enable --now bluetooth NetworkManager`). For folders to open in MellaGUI Files
from other programs, run `build/mellagui-files --register-desktop` once.

## Honest status

* A personal project, developed on old Intel graphics. Expect to debug on other hardware: start with `--timeout`.
* Only MellaGUI's own programs are tested thoroughly. Other Wayland programs (a browser, an editor) can run, but not every toolkit
  has been tried. There is **no XWayland**, so X11-only programs do not start.
* Also missing: layer-shell, viewporter, xdg-output and input methods (IME).
* The screen lock protects against someone at the keyboard, not against someone who can log in as you.

## When something is wrong

* `no permission to open /dev/dri/card*`: join the groups `video` and `input`, or log in on a console that logind knows.
* `cannot become DRM master`: another display server owns this console.
* `/dev/tty is not a Linux virtual console`: start from Ctrl+Alt+F3, not from ssh or a terminal window.
* Black screen: read the log (`--log-file`), try `--drm-device /dev/dri/card0`.
* Circles look like ovals: the video mode has another shape than the panel. MellaGUI corrects it by itself; `--mode WxH` forces one.
* "Show in folder" does nothing: install `xdg-utils` and `zenity`.

## Join in

Tried it? [Open an issue](https://github.com/mellalux/mellagui/issues) and say what worked, what broke and on which hardware: reports from other machines are what
MellaGUI needs most.

## For developers

    make asan                                       # the compositor with ASan + UBSan
    make test                                       # end-to-end tests, headless (Python 3)
    MELLAGUI_BIN=build/mellagui-asan tests/run.sh   # the same under the sanitizers
    make fuzz-run                                   # coverage-guided fuzzer of the whole compositor
    build/mellagui --backend headless --size 1280x720 --control /tmp/mellagui.ctl --socket demo

Read [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md), [CLAUDE.md](CLAUDE.md) and [docs/claude/](docs/claude/).
`tools/demo/make.sh` films a demo video from the real compositor.

## Licence

[MIT](LICENSE). `client/facedet_data.h` (the face detector's cascade from OpenCV) keeps its own Intel licence, as its header says.
