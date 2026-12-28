# Built-in demos

One folder is one demo, and everything of that demo is in it:

```
Rally/
  Rally.luau           the demo, or Rally.aworld for a saved world
  Rally.client.luau    the player's half: camera, keys, screen
  Rally.pipeline       a render pipeline made for it
  libraries/           its Luau modules, children of its script
  assets/              what it shows, by kind
    image/  mesh/  audio/  video/
  source/              what the assets are made from. Never shipped
```

Only the script or the world has to be there. `shared/` is no demo: it holds the
`assets/` and `libraries/` more than one demo uses, and the `tools/` that make assets.

A demo is found by its folder: Studio, `just run` and the tests need no list. A
file `Rally/assets/mesh/car.glb` is `demoassets/Rally/mesh/car.amesh` in a script.

This repository is public: add only what we made or may give away, and keep it
small. [docs/engine/DEMO_ASSETS.md](../docs/engine/DEMO_ASSETS.md) has the rules,
[docs/DEMOS.md](../docs/DEMOS.md) says what each demo shows.
