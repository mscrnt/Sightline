<p align="center">
  <img src="docs/brand/readme-banner.png" alt="Sightline" width="800">
</p>

# Sightline

[![Listed on Decomp Buddy](https://decompbuddy.com/badge.svg)](https://decompbuddy.com/games/goldeneye-007-sightline-nintendo-64)

Play the GoldenEye 007 single-player campaign on Windows with your own compatible copy of the game. Sightline runs as a Windows game, without an emulator.

**[Download the latest release](https://github.com/mscrnt/Sightline/releases/latest)** · [Getting help](https://github.com/mscrnt/Sightline/wiki) · [What's next](https://github.com/users/mscrnt/projects/9)

Sightline does **not** include the GoldenEye 007 ROM or optional artwork packs. You need your own compatible GoldenEye 007 (USA) `.z64` game file.

## Start playing

The latest release is **v0.6.1** for 64-bit Windows 10 and 11.

1. Download **Sightline-v0.6.1-setup.exe** from the [v0.6.1 release page](https://github.com/mscrnt/Sightline/releases/tag/v0.6.1) and run it. Setup can upgrade an earlier installation.
2. Choose your compatible game file. Keep it where it is, or let setup copy or move it into Sightline. You can also choose optional artwork during setup.
3. Start **Sightline** from its shortcut. The launcher lets you choose your display and play options before you start the game.

If you prefer not to install anything, download the **portable ZIP** from the same release page, extract it, and double-click **Sightline.exe**. Its saves and settings stay inside the extracted folder. The ZIP includes a README.txt with the details.

If the launcher cannot use your ROM, check the [setup guide](https://github.com/mscrnt/Sightline/wiki) for the supported game version and file format.

## What you can do today

- Play the full single-player campaign with keyboard and mouse or a controller.
- Remap controls and choose widescreen, resolution, window mode, and other display settings.
- Save progress and continue after closing and reopening the game. This was fixed in v0.4.1.
- Choose a visual style and adjust world detail, frame rate, and the optional Optimized Rendering setting.
- Use the Sightline Launcher to choose a starting presentation, window size or fullscreen mode, and whether sprint and Optimized Rendering start on. Update checks are optional.

### Visual styles

| Style | What you need |
| --- | --- |
| **Original** | Only your compatible ROM. |
| **Community HD** | An optional texture pack. Setup can download and prepare it from its creators. The portable ZIP includes **Get-Textures.cmd** for this. |
| **XBLA** | Your own copy of the Xbox 360 remaster archive. Point setup to your archive to prepare its artwork. Neither Sightline nor setup supplies the archive. |

The game skips visual styles whose required artwork is not installed. The installer guides you through optional artwork setup without command-line work.

<p align="center">
  <img src="docs/images/dam-presentations-cycle.png" alt="Original, Community HD, and XBLA visual styles shown in the Dam level" width="800">
</p>

### Weapon wheel and launcher

<p align="center">
  <img src="docs/images/weapon-wheel.png" alt="Weapon wheel open during a mission, showing sidearm, longarm, explosive, equipment and melee choices" width="720">
</p>

<p align="center">
  <img src="docs/images/launcher.png" alt="Sightline Launcher with presentation, window, aspect ratio and Sightline Settings presets" width="720">
</p>

## Releases

| Version | What changed |
| --- | --- |
| [v0.6.1](https://github.com/mscrnt/Sightline/releases/tag/v0.6.1) | Audio playback and startup fixes, shared volume controls, improved sprint and crouch controls, and tank sound and stability fixes. |
| [v0.6.0](https://github.com/mscrnt/Sightline/releases/tag/v0.6.0) | Native 64-bit Windows game and launcher, weapon wheel and weapon-class keys, launcher presets, and installation and artwork improvements. |
| [v0.5.0](https://github.com/mscrnt/Sightline/releases/tag/v0.5.0) | Added a guided installer, Sightline Launcher, portable ZIP, optional artwork setup, and signed update checks. |
| [v0.4.1](https://github.com/mscrnt/Sightline/releases/tag/v0.4.1) | Saves persist across restarts; unavailable visual styles are skipped; save-file labels are centered. |
| [v0.4.0](https://github.com/mscrnt/Sightline/releases/tag/v0.4.0) | Added an optional Optimized Rendering setting. |

[Browse older releases](https://github.com/mscrnt/Sightline/releases).

An intermittent NVIDIA OpenGL startup crash was reported on earlier 32-bit builds. Its status on the current 64-bit release has not been confirmed. See the [v0.4.0 notes](https://github.com/mscrnt/Sightline/releases/tag/v0.4.0) for the original report.

## What's next

Next, we're exploring a Vulkan renderer for v0.7.0. See the [player roadmap](https://github.com/users/mscrnt/projects/9) for current plans and progress. No date has been announced for the next release.

## Help, credits, and source

- For setup and controls, see the [wiki](https://github.com/mscrnt/Sightline/wiki). To report a problem, open a [GitHub issue](https://github.com/mscrnt/Sightline/issues).
- Sightline is based on the [GoldenEye 007 decompilation project](https://gitlab.com/kholdfuzion/goldeneye_src). The original game is by Rare.
- The optional Community HD artwork is by **intermissionfb**, with font textures by **GhostlyDark**. It is fetched from [its maintainers](https://github.com/GhostlyDark/GoldenEye-007-HD), not included in Sightline.
- Third-party controller models, artwork, and code keep their own licenses. See [licenses and credits](LICENSES/README.md) and [screenshot rights](docs/images/README.md).
- Developers can start with the [source build guide](docs/SetupGuide.md) and [Windows tooling guide](tools/windows/README.md). The player download needs neither.

Sightline is unaffiliated with Rare, Nintendo, MGM, or Danjaq. The project distributes no GoldenEye ROM, XBLA source archive, or game assets derived from either.
