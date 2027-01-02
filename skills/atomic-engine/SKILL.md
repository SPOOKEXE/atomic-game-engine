---
name: atomic-engine
description: Map of everything the Atomic game engine can do, and which skill explains it. Use before building a game, scene, tool or engine feature here, when asked what the engine supports, or when you look for the right class, service or system.
---

# Atomic engine: what it can do

Games are Luau or JavaScript scripts over a tree of instances, as on Roblox. The same scripts run in the
client, the headless server and Studio. Underneath is a C++ engine with an entity store.

## Find a feature

Each row is a skill at `skills/<name>/SKILL.md` from the repository root. Read the one or two that
cover your task, before you write code. For one word, search them all: `grep -rniw "wetness" skills`.

### Make a game

| Skill | Covers |
|---|---|
| `atomic-scripting` | Luau and JavaScript, containers, require, tasks, frame phases, attributes, tags, ECS access, breakpoints, type checks, **how to look up any class or enum** |
| `atomic-math` | Vectors, CFrames, splines, random, tweens, and native `math` groups for rays, triangles, meshes, noise and buffers |
| `atomic-parts-meshes-materials` | Parts, models, meshes and images made in code, PBR materials, material graphs, shaders, decals, painted masks |
| `atomic-physics` | Bodies, constraints, collision modes, contact rules, queries, destruction, debris on the GPU, vehicles |
| `atomic-characters-animation` | Characters, NPC helpers, tools, rigs, clips, motion matching, IK, faces, ragdolls, crowds |
| `atomic-input-devices` | Keyboard, mouse, touch, gamepad, action maps and rebinding, VR, virtual devices |
| `atomic-ui` | Screen and world interfaces, layouts, themes, bindings, virtual lists, text, localization |
| `atomic-audio-video` | Sound in space, groups, the listener, video on screens |

### Make it look alive

| Skill | Covers |
|---|---|
| `atomic-rendering` | Cameras, lights, ray tracing, presets, fog, light scattering, post effects, lenses, mirrors, screens, custom pipelines, LOD |
| `atomic-weather-sky` | Atmosphere, clouds, rain, snow, storms, tornadoes, stars, aurora, wind |
| `atomic-terrain-water` | Smooth terrain, planets, seas, rivers, shores, floods, buoyancy |
| `atomic-vegetation-scatter` | Grass, trees, forests, biome stacks, fur and moss shells |
| `atomic-effects` | Particles, beams, trails, effect timelines, GPU and physical particle fields |
| `atomic-cloth-soft-bodies` | Cloth, garments, ropes and strands, soft bodies, flesh, mesh deformers |

### Make it large, shared or generated

| Skill | Covers |
|---|---|
| `atomic-multiplayer` | Replication, remotes, players, teams, chat, teleports, data stores, HTTP, WebSockets, bad networks |
| `atomic-worlds-streaming` | Many worlds, wormholes and portals, streaming, one world split over servers |
| `atomic-compute-procedural` | GPU compute, procedural generation, node graphs, image graphs, labelled datasets |

### Make tools, content and the engine

| Skill | Covers |
|---|---|
| `atomic-studio-plugins` | Studio's editors, plugins, MCP tools that drive Studio, script-made input, headless captures |
| `atomic-assets-pipeline` | Import, cook, publish and deliver content, the CDN, launcher and installer |
| `atomic-build-test-profile` | Build, run, test, benchmark, profile and check |
| `atomic-cpp-engine` | Modules and layers, the entity store, jobs, how C++ becomes a script class |

## First steps

- Play a script: `just run --script FILE.luau`. With no window: add `--headless --frames 120 --max-fps 60`.
- Check its types: `just scriptcheck FILE.luau`.
- Start from the nearest demo: [the list](../../docs/DEMOS.md) says what each one shows. `Space Demo`,
  `Tuft`, `Reef` and `Concert` are whole films made by scripts, and `Rally` and `DrivingRange` are played.

## Rules for every task

- A client that plays a script alone has a player and no character until the script calls
  `Players.LocalPlayer:LoadCharacter()`. A server gives each player one.
- The class table is the truth about names. Roblox knowledge gets many right and some wrong, and a
  name that is missing there does not exist here.
- `docs/system-plans/` and `docs/future-work/` describe work that may not be built.
- Read the `AGENTS.md` of a folder before you change it.

## Examples

- [FirstGame.luau](examples/FirstGame.luau): a whole game in one file: a character, coins to touch and a score on the screen.

## Keep it true

`python3 scripts/checks/skills-check.py --run` (`just skills-check`) fails when the engine offers a class, service,
global, module, guide or demo that no skill names, when a link is dead, or when an example breaks. A change
that adds a feature adds its row to the skill that owns the area.
