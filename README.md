
# Atomic Game Engine

<p align="center">
  <img src="assets/icon.png" width="200px">
</p>

<p align="center">
  <b>A 3D game engine for developers looking for more advanced and friendly capabilities.</b>
</p>

<p align="center">
  <img src="assets/demos/readme-tunnels-demo.gif" width="800px">
</p>

## Version

Current Version: **v0.27.0**

Project Start Date: **1st August 2026**

## Features

- **C++ Engine:** Lightning fast performance and availability.
- **ECS-driven:** Entity Component System in the underlying engine.
- **Embedded Scripting:** Luau and TypeScript/JavaScript for high-level scripting and programming.
- **C++ Bindings:** Many C++ libraries with scripting bindings for all of your needs.
- **Node Systems:** Integrated node systems for graph-based operational work. Works like Blueprints.
- **Multi-Deployment:** Play singleplayer, LAN, Peer2Peer and online. The architecture supports them all.
- **Sandboxed:** You download the engine then play any game.
- **Multi-Platform:** Windows, Linux and macOS, with an early browser client. Android, iOS and VR are planned.
- **Permissive License:** You can do a lot of things with this engine, with attribution of course.

## Demos

For demos, refer to [`DEMOS.md`](docs/DEMOS.md) file.

## Documentation

| Read | For |
|---|---|
| **[RUNNING.md](RUNNING.md)** | **every way to build and run the client, the server, a single test and the tools** |
| [AGENTS.md](AGENTS.md) | the six rules, and how AI is used here |
| [CONTRIBUTING.md](CONTRIBUTING.md) | building from a fresh clone, and what is expected of a pull request |
| [ROADMAP.md](ROADMAP.md) | what is built, what is next |
| [SECURITY.md](SECURITY.md) | the threat model, and reporting |
| [docs/CODE_DOCUMENTING.md](docs/CODE_DOCUMENTING.md) | where a comment ends up in the generated reference, and the tags |
| [docs/CODE_FORMAT.md](docs/CODE_FORMAT.md) | naming, includes, and what a comment is for |
| [docs/CODE_QUALITY.md](docs/CODE_QUALITY.md) | the completion checklist - run it before opening one |
| [docs/CODE_BAD_PRACTICES.md](docs/CODE_BAD_PRACTICES.md) | bad code practices to avoid. |
| [docs/DEFERRED.md](docs/DEFERRED.md) | deferred items from ROADMAP.md that need to be revisited |
| [docs/RELEASING.md](docs/RELEASING.md) | the version scheme, and how a tag becomes a download |

Each `mono.X` folder also carries its own `AGENTS.md` with the invariants
specific to it. Those are the ones that catch real mistakes, so read the one for
whatever you are about to change.

## Development Cycle

Led by [`@SPOOKEXE`](https://github.com/SPOOKEXE)

Maintained by open-source contributing developers, especially those coming from the Roblox community.

Heavy usage of AI models for fast development iteration. Refer to `AGENTS.md` and `CONTRIBUTING.md` for more information.

Refer to `ROADMAP.md` for what was done and we plan to do. Older completed items are in git: `git show v0.26.1:docs/retired/ROADMAP.md`.

## Links

![https://discord.gg/vdfCp27uxB](https://img.shields.io/badge/JOIN-DISCORD-blue?style=for-the-badge)
![https://www.patreon.com/cw/rblxspookexe/membership](https://img.shields.io/badge/SUPPORT-PATREON-red?style=for-the-badge)

## License

[`Atomic Game Engine License, Version 1.0`](LICENSE)

## Platform Distributor Fee

### Single-users and game companies

Project releases are free for all users and companies, including monetized
single projects.

Only atomic-engine-specific game distribution platforms need to pay a fee
(i.e. what Roblox is to their Roblox game engine). A `platform distributor`
license is required before operating a platform that hosts 50 or more
distinct third-party `atomic-game-engine` games and monetizes them,
directly or indirectly (for example by selling games, or by charging
creators a platform fee). A studio publishing only its own games, and a
free non-monetized showcase, do not need one.

For a platform license, please contact @SPOOKEXE. The fee is 10% of the
platform operator's gross revenue from those games, as defined in
[`LICENSE`](LICENSE).

We play no part in how your platform operates but monetization changes
that affect the fee require contact first.

This applies to previous and future code versions.
