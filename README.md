# VCMI — Keepverse fork

> **Keepverse fork notice.** This repository is the Keepverse fork of
> [VCMI](https://github.com/vcmi/vcmi), the open-source engine for Heroes of
> Might and Magic III. Upstream's own documentation and project history
> remain the authoritative description of VCMI itself; this fork adds a
> StoryTeller layer on top and changes nothing about how the base game
> works or how upstream development is organized. Fork-specific changes
> are listed below; everything else follows upstream.

VCMI is a complete open-source recreation of the Heroes of Might and Magic
III engine. It lets you play the original campaigns and maps with modern
conveniences, and it is also a full modding platform: custom creatures,
heroes, interface tweaks, and entirely new content can be built as mods.

- **Play the classics, faithfully.** Original campaigns, maps, and
  scenarios run with the same rules as the 1999 original, plus quality-of-life
  improvements the community has added over two decades.
- **Mod everything.** JSON-driven content (creatures, heroes, spells,
  artifacts, interfaces) makes deep mods possible without touching the
  engine source.
- **Cross-platform.** Native builds for Windows, Linux, macOS, Android,
  and the web.

This fork's license is the same as upstream's (GPL-2.0-or-later). Data files
from Heroes of Might and Magic III are **not** included; you supply your own
legal game data to play.

## What this fork adds

Beyond upstream VCMI, this fork adds a **StoryTeller** layer that exposes the
running game as a live, loopback-only surface for external tools:

- **Asset streaming.** Decoded sprites and animation frames are streamed
  over a local loopback endpoint, so external surfaces can render battlefield
  assets without copying game files. Battlefield BMP export resolves
  bare/DATA/SPRITES paths the same way the game itself does.
- **Console dispatch.** `agent` and `ui` console commands let an external
  driver read game/screen state and issue inputs.
- **Packet tap.** Live game packets can be observed by a local tool for
  narration and automation.
- **Input/screen hooks.** Thin hooks for driving the client programmatically
  from outside the process.

Fork logic lives in fork-owned files (`client/StoryTeller*`); upstream files
receive only thin, marked hooks. This keeps the fork mergeable against
upstream `develop` instead of diverging from it.

## Getting started

Build and run instructions follow upstream: see
[`docs/developers/Building_Windows.md`](docs/developers/Building_Windows.md)
for Windows, and the [VCMI wiki](https://wiki.vcmi.eu) for modding. In
short: clone, build with CMake and a C++17 compiler, point the client at
your own Heroes III data directory, and play.

## Upstream documentation

- Project site and downloads: <https://vcmi.eu>
- Modding wiki: <https://wiki.vcmi.eu>
- Developer docs in this repository: [`docs/`](docs/)
- Contribution rules: [`CONTRIBUTING.md`](CONTRIBUTING.md), [`AGENTS.md`](AGENTS.md)
