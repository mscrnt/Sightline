# Sightline roadmap

This page is a short guide to what has shipped and what is planned next. The [public player roadmap](https://github.com/users/mscrnt/projects/9) has the current status. Plans can change until a release is published.

## Available now

| Release | Player-facing changes |
| --- | --- |
| [v0.6.1 — Maintenance](https://github.com/mscrnt/Sightline/releases/tag/v0.6.1) | Improved host audio playback, shared volume controls, sprint and crouch behavior, and tank sound and stability fixes. |
| [v0.6.0 — 64-bit Windows](https://github.com/mscrnt/Sightline/releases/tag/v0.6.0) | Native 64-bit game and launcher; weapon wheel and weapon-class controls; launcher presets; installer, portable, and artwork improvements. |
| [v0.5.0 — Easier Setup and Updates](https://github.com/mscrnt/Sightline/releases/tag/v0.5.0) | A guided Windows installer, Sightline Launcher, portable ZIP, optional artwork setup, and signed update checks. |
| [v0.4.1 — Save Persistence](https://github.com/mscrnt/Sightline/releases/tag/v0.4.1) | Progress survives closing and reopening the game; unavailable visual styles are skipped; save-file labels are centered. |
| [v0.4.0 — Optimized Rendering](https://github.com/mscrnt/Sightline/releases/tag/v0.4.0) | An optional rendering setting, with a choice to use the original path. |
| [v0.3.0 — Visual Fidelity](https://github.com/mscrnt/Sightline/releases/tag/v0.3.0) | Original, Community HD, and XBLA visual styles; world detail and frame-rate choices. |
| [v0.2.0 — Controls and Display](https://github.com/mscrnt/Sightline/releases/tag/v0.2.0) | First downloadable Windows version, with remappable controls and display settings. |
| [v0.1.0 — Source Checkpoint](https://github.com/mscrnt/Sightline/releases/tag/v0.1.0) | Historical source-only release; no Windows download. |

## Planned next: v0.7.0 Vulkan renderer

The next player milestone is to migrate the renderer from OpenGL to Vulkan while preserving the existing presentation options and gameplay. No release date has been set. Players still supply their own compatible game file.

## Later milestones

| Planned release | Aim |
| --- | --- |
| v0.8.0 | Classic online multiplayer with friends or on community-run servers, without requiring Steam. |
| v0.9.0 | Optional smarter guard AI, with the original behavior still available. |
| v0.10.0 | Optional modern lighting, including ray-traced shadows on supported hardware. |
| v0.11.0 | Two-player campaign co-op and multiplayer matches for up to eight players; campaign PvP remains an idea to test. |

## Further ahead

**Prepare once, play from a personal package.** We plan an optional setup flow that reads a player's compatible game file once and prepares the data Sightline needs for future launches. The player could then create a private, self-contained Windows installer or portable copy to keep and use on their own PCs without locating the original file again. Sightline's public downloads would continue to contain no game data. This is a separate release candidate with no assigned version; its import and package format still need to be proven.

**Linux and macOS.** Native builds for these platforms belong after the 64-bit runtime and game-data boundary are stable. The prepared data should use a platform-neutral format so it does not need to be reinvented for each operating system. Each platform still needs its own window, input, audio, packaging, and update work, followed by full gameplay and save validation. No version or release date is assigned yet.

The [public player roadmap](https://github.com/users/mscrnt/projects/9) has the current plan. A milestone is not a release date or a promise that every idea will ship together.

For current download and setup instructions, see the [README](../README.md).
