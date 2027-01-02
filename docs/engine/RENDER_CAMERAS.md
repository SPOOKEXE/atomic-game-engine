# Render cameras

A `RenderCamera` is a `Camera` whose picture is a texture. A script makes one,
places it in the world and shows its `ContentId` on anything that takes an image.

```luau
local camera = Instance.new("RenderCamera")
camera.CFrame = CFrame.lookAt(Vector3.new(0, 20, 20), Vector3.zero)
camera.ImageWidth = 512
camera.ImageHeight = 512
camera.FPS = 15
camera.Parent = workspace

imageLabel.Image = camera.ContentId
decal.Texture = camera.ContentId
material.EmissiveMap = camera.ContentId
```

## When it draws

| Setting | What happens |
|---|---|
| `AutoRender = true`, `FPS = 15` | It draws itself 15 times a second. These are the defaults, with 30 for `FPS`. |
| `AutoRender = true`, `FPS = 0` | It draws every frame. |
| `AutoRender = false` | It draws only when a script calls `camera:Render()`. |

`Render()` asks for one picture. The picture is drawn before the next frame, and
several calls in one frame draw it once. It also works while `AutoRender` is on.
The picture stays until the next one replaces it.

### When nothing changes

A camera that draws itself keeps its picture while a new one would be the same, and then
costs next to nothing. After a change it draws a few more pictures, until shadows and the
upscaler have settled, and rests again. `Render()` always draws.

These wake it when they show in its picture, and leave it asleep when they do not:

- a part that moves, changes, comes or goes, such as a player who walks or a shot that is fired.
  It counts where it was, where it is, and where its shadow falls, that of the sun and that of a
  lamp in the picture
- a part whose shader reads `Time`, particles, trails and beams
- a `SurfaceGui`, and a `BillboardGui` such as a name over somebody's head
- a new picture on another camera's screen

These wake it from anywhere:

- a part at the edge of the world that moves, comes or goes, for the shadow maps are fitted to the
  world's size
- thousands of parts that change in one frame, or more than a quarter of a world of many parts
- a mesh, a texture or a shader that is loaded
- a change to the light, the sky, the ground or the plants, and to the camera or its passes
- simulated bodies, ropes and cloth, moving water, rain, swaying plants, twinkling stars and a
  drifting aurora, all the time they are there
- a pass whose shader reads `Time`, a `ShaderLens`, and a frame with a program of your own in it,
  all the time as well

A camera that sees a mirror or a wormhole, or whose frame traces rays, wakes for a change
anywhere, for those show what stands elsewhere.

So leave `Time` out of the look of a camera that watches a quiet room.

A server script's call reaches every client. A client script can make its own
cameras and call `Render()` on those; like any other instance, it cannot change
one the server made.

## Shaders

Put `RenderPass` instances under the camera. Each names a `ShaderScript` that
defines `vec4 Pass(PassInput i)`, and runs over this camera's picture alone.

```luau
local look = Instance.new("ShaderScript")
look.Name = "NightVision"
look.Source = [[
vec4 Pass(PassInput i) {
	float light = dot(Colour(i.UV).rgb, vec3(0.3, 0.6, 0.1));
	return vec4(vec3(0.1, 1.0, 0.2) * light, 1.0);
}
]]
look.Parent = camera

local pass = Instance.new("RenderPass")
pass.Shader = "NightVision"
pass.Stage = Enum.PassStage.Transparent
pass.Parent = camera
```

A pass knows the camera of the picture it is drawn over, in every drawn frame.
`CameraPosition()` is where it stands and `CameraRay(uv)` is which way a pixel
looks, one metre long. For a projection without a vanishing point the rays are
parallel, and `CameraPosition(uv)` is where the ray of a pixel starts. Under
`Lighting` that camera is the screen's in the screen's picture and the
`RenderCamera`'s in its own, so a sky or a planet drawn in a pass needs no
rotation from a script. A mirror does not run passes.

A `Lighting` stage pass is left out of a frame in which nothing is drawn. A
pass that paints the background itself belongs in the `Transparent` stage.

The passes under `Lighting` run first. `WorldPasses = false` leaves them out.
Both sets together are at most eight.

### What stays with the screen

Drops on a windscreen, frost on a visor and the marks of a scope stand still on the
screen while the world behind them moves. Say so:

```luau
pass.ScreenFixed = true
```

The same line works in TypeScript. A frame that draws its scene small and builds it back
up over several pictures would drag such a thing along with the world and tear it. A pass
with `ScreenFixed` waits for that and then draws over the finished picture at full size.
Without such a frame it changes nothing.

- `Colour` reads the finished picture, so a pass that covers the whole screen and changes
  a part of it leaves the rest as sharp as it was.
- It reads and writes light before exposure and the tone map, as any other pass does. The
  same colour looks the same with and without `ScreenFixed`.
- The upscaler's sharpening comes before it and leaves it alone. `ShaderLens`, depth of
  field, light shafts, bloom and the tone map come after it and take it in. Depth of field
  blurs it as much as the world behind it, whose depth that pixel has. The engine has no
  motion blur or film grain of its own.
- `Depth`, `Normal`, `Albedo` and `User` still read the small scene. Where a drop ends at
  something near, the edge is as rough as that scene's pixels.
- It draws after every pass without `ScreenFixed`, whatever their `Order`. A pass whose
  image it reads through `Previous` needs `ScreenFixed` too. One it reads by name does not.
- It runs for every pixel of the view and not of the small scene, so at half the size it
  costs about four times as much as without. The copies it reads take 8 bytes a pixel of
  the view and about 20 a pixel of the small scene.

## Other settings

- `ImageWidth` and `ImageHeight` set the size. With either at zero the camera
  draws at the size of the window or panel, inside `MaxImageWidth` and
  `MaxImageHeight`.
- `TransparentBackground` leaves pixels nothing covers empty instead of drawing
  the sky.
- `FieldOfView`, `NearPlaneZ`, `FarPlaneZ`, the [projection](VIEW_MODES.md),
  `ShowTags`, `HideTags` and the render features are those of any `Camera`.

## Drawing only some things

Any camera can draw a part of the world, by tag:

```luau
CollectionService:AddTag(ghost, "Ghost")
workspace.CurrentCamera.HideTags = "Ghost"
minimap.ShowTags = "Map, Players"
```

`ShowTags` empty means everything. A tag in `HideTags` wins. What a camera leaves out
still casts its shadow and still shows in mirrors, which have a `TagFilter` of their
own. Foliage fields and particles do not read these and are always drawn.

## Ground that is not there yet

[Smooth ground](SMOOTH_TERRAIN.md) far off is made while a camera looks at it, and that may take seconds
on a planet. Every camera says how its last picture stands, the one of the screen too:

| Property | What it says |
|---|---|
| `GroundReady` | Whether all of the ground was there, as fine as the camera asks for. False before the first picture. |
| `GroundFineWithin` | Metres round the camera within which the ground was as fine as it gets. Zero while it is coarse, 200 or more on a planet before the rest is ready, and a very large number with all of it. |
| `GroundChunks` | How many chunks the picture showed. |
| `GroundChunksWaiting` | How many were still on their way. |

What one camera brings is there for all cameras of the world. So put a small one where a player will
stand, and move the player when the ground near by is ready. The eye that comes shows what the small camera
showed from its first frame on, and what is far off gets finer after that:

```lua
--!strict
local planet = workspace.Terrain:WaitForChild("Aurelia") :: TerrainPlanet
local camera = workspace.CurrentCamera :: Camera
local place = planet:PointAt(18, -45, 3000)
local up = workspace:GetUpAt(place)
local frame = CFrame.lookAlong(place, up:Cross(Vector3.xAxis), up)

local scout = Instance.new("RenderCamera")
scout.ImageWidth, scout.ImageHeight = 320, 180
scout.CFrame = frame
scout.Parent = workspace
local waited = 0
while scout.GroundFineWithin < 200 and waited < 5 do
	waited += task.wait()
end
camera:CutTo(frame)
task.wait(1)
scout:Destroy()
```

Destroy it a moment after the move, for what it holds goes with it. `PlanetTravel` of the `Planet` demo
does all of this. On a server these read false and zero, since nothing is drawn there.

## What the frame allows

The render pipeline can hold all cameras of a view back. On the `engine.geometry`
composite, `camera-scale` draws every picture smaller, `camera-budget` limits the
megapixels of one frame, and `camera-graph` draws them with another, cheaper frame of
the same set. Pictures over the budget wait, the longest waiting first, and one is
always drawn. See [RENDER_GRAPH.md](RENDER_GRAPH.md#frames-within-a-frame).

## Limits

- A camera draws while it is under `workspace`, in the world on screen.
- A world draws at most 16 cameras, and at most four pictures a frame. The ones
  that waited longest go first.
- Each picture is a whole render of the world. Lower `FPS` and size first.
- `ScreenGui`, highlights and adornments are not in the picture. `SurfaceGui` and
  `BillboardGui` are.
- A camera that looks at its own screen sees the picture before.

The `SecurityCameras` demo shows all three ways to draw.
