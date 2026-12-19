# Radio Iran FM

Radio Iran FM is a standalone ViceHook plugin for GTA VI offline Story Mode on VODKA. It targets the Xbox Series game build 1.0.2.1. Local MP3s go in `mods\RadioIranFM\music`. See [the Persian guide](README.fa.md) for install and usage.

Download the Windows x64 setup from [Releases](https://github.com/Manixpcshot/radio-iran-fm/releases). The setup uses your existing ViceHook installation, can remove the version it installs, and leaves the music folder available for a reinstall.

The setup's Tracks dialog imports an MP3 under a custom title, renames existing tracks, and can replace a selection's audio while preserving its name. The filename stem is the display title, including Persian characters. The current title is logged and shown briefly through ViceHook when you tune in or the track changes.

The plugin has loaded alongside Vice City Trainer 0.10.14 on VODKA, and Windows MP3 playback and pause passed a standalone test. The test game did not enter Story Mode, including with native mods disabled. The in-game wheel and playback still need a live Story Mode check.

## Build

On Windows, install Rust for `x86_64-pc-windows-msvc` and the Visual Studio C++ Build Tools, then run:

    cargo build --locked --release

Copy `target\release\radio_iran_fm.dll` to the mods folder as `RadioIranFM.asi`. The DLL can also be built with the `x86_64-pc-windows-gnu` Rust toolchain.

To build the C installer, use PowerShell 7 with LLVM-MinGW or w64devkit installed. Pass its `bin` folder to the build script. The installer embeds the plugin and an original generated Vice City-inspired background. Pass `-Test` to test install, uninstall and protection of music and foreign files in a disposable Windows folder.

    pwsh -File installer/build.ps1 -CompilerBin C:\path\to\llvm-mingw\bin -Test

The installer is written to `dist\Radio-Iran-FM-Setup-<version>.exe`.

Run `cargo test --locked` to test recursive discovery and Persian filenames. For the playback test, set `RADIO_IRAN_TEST_MUSIC` to an absolute path of a directory containing a valid MP3, then run `cargo test --locked -- --include-ignored`.

The plugin registers a script through ViceHook and uses Windows MediaPlayer for the playlist. It only plays while tuned to its station in a vehicle. This first version uses the game's donor station icon. Its in-memory station registration is kept for the life of the game process.

## Credits and license

The station and wheel integration derive from [Cosatal/Own-Radio](https://github.com/Cosatal/Own-Radio/tree/9c85581cd4df63e6d3734b4fb4342b800669c4d1), which credits TrustNo1 and Darner's contributors for the call hook. Radio Iran FM 0.1.0 adapts that integration for ViceHook, adds the Radio Iran FM label, and uses a dedicated MP3 directory and local playlist.

Distributed under GPL-3.0-or-later. See [LICENSE](LICENSE).
