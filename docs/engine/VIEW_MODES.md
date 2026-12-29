# View modes

A game can be 3D, orthographic, pseudo 3D or 2D. Two things make a view mode:

- the **projection**, a property of the camera, which says how the world is flattened;
- the **frame**, chosen by the world, which says which passes draw it.

Any projection draws correctly in any frame. The frames made for a mode only leave out
work that mode does not need.

| Mode | What we take it to mean | `Projection` | Built-in frame |
|---|---|---|---|
| 3D | Far things are smaller. | `Perspective` | `Default PBR` |
| Orthographic | Everything keeps its size. Isometric and top-down views are this, seen from the matching angle. | `Orthographic` | `Default Orthographic` |
| Pseudo 3D | Fronts keep their true shape and depth is drawn as a slant, as in a cabinet drawing. | `Oblique` | `Default Pseudo 3D` |
| 2D | A flat world seen straight on. | `Orthographic` | `Default 2D` |

```luau
local camera = workspace.CurrentCamera
camera.Projection = Enum.CameraProjection.Orthographic
camera.OrthographicSize = 20 -- metres from the bottom of the picture to the top
-- The isometric angle: as far right as up as back.
camera.CFrame = CFrame.lookAt(target + Vector3.new(30, 30, 30), target)
```

## Camera properties

| Property | Used by | Meaning |
|---|---|---|
| `Projection` | all | `Perspective` by default, so old worlds do not change. |
| `FieldOfView` | `Perspective` | Vertical angle in degrees. |
| `OrthographicSize` | `Orthographic`, `Oblique` | Height of the picture in metres. Zoom by changing this. |
| `ObliqueAngle` | `Oblique` | Which way depth leans, in degrees from the right edge of the picture. |
| `ObliqueDepth` | `Oblique` | How long one metre of depth is drawn. 0.5 is a cabinet drawing, 1 a cavalier one. |
| `ObliqueDistance` | `Oblique` | How far ahead of the camera nothing leans. Put the main row of a game there. |

`NearPlaneZ` and `FarPlaneZ` work for all of them. The camera still has a position, and
things behind its near plane are not drawn. Place it far enough back.

Every kind of camera has these: the viewer's, a `RenderCamera`, and the camera of a
`ViewportFrame`. They are saved with a world, sent to clients and used by culling,
shadow cascades, level of detail, mirrors, doorways, picking and the pointer.

## Distances

A distance somebody sets, such as `MaxDistance` of a sign, `FadeDistance` of a decal,
the start of a coarser mesh or where a part hides, is metres from a `Perspective`
camera. The other two show a thing at one size from anywhere, so where they stand does
not count. For them every thing is as far away as a lens of 70 degrees would stand to
show the same height: 0.71 times `OrthographicSize`. `BillboardGui.CurrentDistance`
reads that number too.

Water is as fine as the size of the picture asks for, wherever the camera stands. A
picture that starts in the water is tinted where it does. Smooth ground reaches its
`Horizon` from where the middle of the picture meets it.

What hides what, fog and the near and far planes use the place of the camera.

## Frames

A world names its frame in its `RenderingProfile` setting (in Studio, the **Rendering
Profile** list or the **Profile** menu of the render pipeline panel). The client takes
one for demo worlds with `--render-pipeline "Default 2D"`. Opening a built-in frame in
Studio and saving it makes a copy in the project, which then replaces the built-in one
of that name.

| Frame | Compared with `Default PBR` |
|---|---|
| `Default Orthographic` | No cloud volumes, depth of field or god rays. |
| `Default Pseudo 3D` | The same, and holds still on whole pixels. |
| `Default 2D` | Also no shadows, ambient occlusion, reflections, portals or weather. A mirror is a plain pane. |

The frame belongs to the world and the lens to the camera. A script that switches the
projection keeps the frame, and no frame gets a projection wrong.

### Whole pixels

With `snap` set to `yes` on the visibility node, a camera without a vanishing point
moves in steps of whole pixels. Edges then do not shimmer while the view scrolls. The
picture is at most half a pixel from where the camera is. A perspective camera ignores
it.

### What hides what

Solid things hide each other by depth in every mode. See-through things are sorted, by
the `sort` setting of the visibility node:

- `depth`, the default: how far a thing lies along the direction the camera looks. In a
  2D game that is its layer.
- `y`: how high its centre stands in the picture. What stands lower is in front. Use it
  for a game seen from above at an angle, where a character walks behind a table and in
  front of it.

`y` is the order Unity gives with a custom transparency axis of (0, 1, 0), where the
sort point is also the centre
([2D Sorting, Unity 2021.3 manual](https://docs.unity3d.com/2021.3/Documentation/Manual/2DSorting.html)).

## Studio

**View > Viewport Camera** has perspective and orthographic, and the views from the
front, back, left, right, top, bottom and the isometric corner. The **Orthographic**
button on the viewport toggles the projection without changing what the middle of the
view shows. The wheel zooms by size there, and the grid, handles, box selection and
picking follow. The camera of such a view stands as far off as the view distance, so its
fog starts that much later.

The buttons on a viewport work in every kind of view. In a client's view the game turns
the camera, so what would turn it there is greyed and its tooltip says so.

## Limits

- The sky and the clouds of a picture without a vanishing point are drawn with the
  field of view of the camera, because parallel rays would show one colour. Clouds are
  a backdrop there, behind everything.
- A mirror in such a picture shows one direction of the sky, as a real mirror seen from
  very far away would.
- Rain and snow fall around the position of the camera, not around what it shows.
- Portal pictures drawn by another machine are not asked for by these cameras.
- glTF has a perspective and an orthographic camera and no oblique one
  ([glTF 2.0, 3.10 Cameras](https://registry.khronos.org/glTF/specs/2.0/glTF-2.0.html#cameras)).
  An oblique camera is left out of an export with a message.
- Particle batches are not sorted among each other in any mode.
- In a pass a script wrote, `Eye` is a point far behind the picture and the pixels per
  metre in `View.y` hold at any depth.

The `ViewModes` demo switches one camera through the four.
