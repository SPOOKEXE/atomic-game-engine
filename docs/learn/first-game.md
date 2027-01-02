# Your first game

This page takes you from a fresh clone to a small game: coins on a floor and a score on the screen.

## Before you start

You need CMake, Ninja, a C++20 compiler, Python 3 and `just`. On Linux the compiler must be GCC,
and you need the SDL development packages for your window system.
[CONTRIBUTING.md](../../CONTRIBUTING.md) has the details.

## Build

```sh
git clone --recurse-submodules <url>
cd atomic-game-engine
just setup
just build
just run --stats
```

`just setup` fetches the pinned vendor code and installs the repository hooks. All build output is
under `.cache/`. The default preset is `dev`, which is slow. To judge speed, use
`just preset=release build`.

## Run the finished game

The whole game is one file,
[FirstGame.luau](../../skills/atomic-engine/examples/FirstGame.luau).

```sh
just run --script skills/atomic-engine/examples/FirstGame.luau
just scriptcheck skills/atomic-engine/examples/FirstGame.luau
just run --script skills/atomic-engine/examples/FirstGame.luau --headless --frames 120 --max-fps 60
```

The first command plays it. The second checks its types. The third runs it with no window.
To write your own, copy the file and pass your path to `--script`.

## A floor and a spawn point

```luau
--!strict
local floor = Instance.new("Part")
floor.Name = "Floor"
floor.Anchored = true
floor.Size = Vector3.new(60, 1, 60)
floor.Position = Vector3.new(0, -0.5, 0)
floor.Parent = workspace

local spawnPad = Instance.new("SpawnLocation")
spawnPad.Anchored = true
spawnPad.Size = Vector3.new(6, 0.2, 6)
spawnPad.Position = Vector3.new(0, 0.1, 6)
spawnPad.Parent = workspace
```

Lengths are in metres. `Anchored` stops a part from falling. Characters appear on a
`SpawnLocation`.

## A score on the screen

```luau
--!strict
local StarterGui = game:GetService("StarterGui")

local screen = Instance.new("ScreenGui")
screen.Name = "Score"
screen.Parent = StarterGui

local label = Instance.new("TextLabel")
label.Name = "Coins"
label.Size = UDim2.fromOffset(200, 32)
label.Text = "Coins: 0 of 5"
label.Parent = screen
```

`StarterGui` holds the pattern. Each player gets a copy in their `PlayerGui`. To change what a
player sees, change the copy:

```luau
--!strict
local function showScore(player: Player, collected: number)
	local gui = player:FindFirstChild("PlayerGui")
	local mine = gui and gui:FindFirstChild("Coins", true) :: TextLabel?
	if mine then
		mine.Text = `Coins: {collected} of 5`
	end
end
```

## A coin you can collect

```luau
--!strict
local Players = game:GetService("Players")

local coin = Instance.new("Part")
coin.Shape = Enum.PartType.Cylinder
coin.Anchored = true
coin.CanCollide = false
coin.Size = Vector3.new(0.3, 2, 2)
coin.Position = Vector3.new(0, 2, -12)
coin.Color = Color3.fromRGB(255, 196, 40)
coin.Parent = workspace

coin.Touched:Connect(function(other: Instance)
	local player = other.Parent and Players:GetPlayerFromCharacter(other.Parent) :: Player?
	if not player or coin.Parent == nil then
		return
	end
	coin:Destroy()
	local collected = ((player:GetAttribute("Coins") :: number?) or 0) + 1
	player:SetAttribute("Coins", collected)
end)
```

- `CanCollide = false` lets the player walk through the coin.
- `Touched` gives the part that touched. Its parent can be a character.
- The `coin.Parent == nil` test stops a second count.
- The score is an attribute on the `Player`.

The full file makes five coins in a loop and calls `showScore` after each one.

## Motion

```luau
--!strict
local RunService = game:GetService("RunService")

local coin = Instance.new("Part")
coin.Anchored = true
coin.Parent = workspace

RunService.Heartbeat:Connect(function(delta: number)
	if coin.Parent ~= nil then
		coin.CFrame *= CFrame.Angles(delta * 2, 0, 0)
	end
end)
```

`Heartbeat` runs once each tick. `delta` is the tick length in seconds.

## A character when you play alone

```luau
--!strict
local Players = game:GetService("Players")
local RunService = game:GetService("RunService")

local alone = Players.LocalPlayer :: Player?
if RunService:IsServer() and alone and not alone.Character then
	alone:LoadCharacter()
end
```

A server gives each player a character. A client that plays a script alone has a player and no
character until the script asks for one. WASD walks, Space jumps.

## Play it with more than one player

```sh
scripts/demos/run-local-server.sh 2
```

This starts a server and two clients with the `Playground` demo. `SCENE=NAME.luau` picks another
built-in demo. For your own game, move the logic into server code and see
[Servers, clients and replication](networking.md).

## Next

- [Coming from Roblox](from-roblox.md)
- [atomic-scripting](../../skills/atomic-scripting/SKILL.md): where scripts run, `require`, tasks.
- [atomic-ui](../../skills/atomic-ui/SKILL.md): layouts and themes.
- [Demo list](../DEMOS.md): start a new game from the nearest demo.
