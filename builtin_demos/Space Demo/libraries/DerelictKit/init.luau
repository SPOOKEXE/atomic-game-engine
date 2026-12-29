--!strict
-- The kit all sets of DERELICT are built from: worn surfaces, bevelled shapes, machinery
-- (greebles) and lettering. One unit is one metre.
--
--	local Kit = require(path.DerelictKit)
--	local batch = Kit.Batch(1, 7) -- detail 1, 0.5 or 0.25, and a seed
--	Kit.Shape.Box(batch, "Yellow", CFrame.new(0, 1, 0), Vector3.new(1, 0.4, 0.2))
--	Kit.Greeble.Cover(batch, Kit.Shape.FlatPatch(CFrame.new(0, 2, -3), 6, 4), { Scale = 0.6 })
--	Kit.Place(batch, parent, origin) -- makes the parts, one for each surface used
--
-- HOW IT WORKS
-- Everything is written into a batch, in the batch's own space, and Place makes one
-- MeshPart for each surface: a wall of a thousand pieces is some ten draws. Use one batch
-- for what is seen together and moves together. A thing that moves is a batch of its own:
-- Place answers its parts by surface name, and all of them share `origin` as their base.
-- Parts have no collision. A texture is painted when the first part wears its surface.
-- Mesh.Piece: call Kit.Piece(batch) before a thing that should have its own tone and dirt;
-- the shapes with several pieces do it themselves.
-- Costs on the dev build: about 0.1 s for 100,000 triangles and 20 ms for each surface that is
-- used for the first time. What stands more than once is cheapest as a Copy. Triangles cost
-- more in the picture, so keep Detail 1 for what the camera passes within some 5 m, 0.5 to
-- 40 m and 0.25 beyond.
--
-- PLACES
-- `at` is a CFrame, `surface` a name from the list below. Cylinder and Tank stand along
-- the Y axis of `at`, Ring turns round its Z axis, panels, plates, doorways and
-- marks face its +Z. A patch is ground with u to the right and v up in metres from its
-- lower left; what is made on a patch stands on its outside and bends with it.
--
-- SURFACES (paint chips at the bevels of kit shapes and dirt lies where they are sheltered)
--	Hull          white ceramic tiles, 16 m a picture, seams, lost tiles, rust streaks
--	Metal         bare dark structural metal, for all machinery
--	Aluminium     brushed                     Copper        dull, with green
--	Yellow        safety paint, chipped       Orange        panel paint
--	Sage          green enamel                White         painted panels of rooms
--	Red, Black    paint                       Hazard        yellow and black stripes
--	Rubber        seals, tyres, cable         Hose          ribs across u, for pipes
--	Foil          crinkled gold for rooms     FoilSun       the same where the sun lights it
--	Solar         blue-black cells            Quilt         white padding
--	Cloth         suit cloth
--	DiamondPlate  floor                       Grating       floor with real holes
--	Frost         ice over metal              Burnt         torn and heat-stained metal
--	Glass         see-through; use thin boxes, never as a last layer in front of other glass
--	LampAmber, LampWhite, LampCold, LampGreen, LampRed, LampOff   glowing; they light
--	                                          nothing, put a light in front of them
--	InkBlack, InkWhite, InkYellow, InkOrange, InkRed              thin worn paint for marks
--
-- FUNCTIONS
--	Batch(detail?, seed?)            Place(batch, parent, origin?, { Shadow, Hide, Name,
--	                                 Dress }). Dress(part, surface) gives the parts a look of your
--	                                 own, and the kit's surface is then not painted for them.
--	PlaceAll({ { Batch, Parent, Origin?, Options? } })   many batches at once. The engine takes
--	                                 a mesh over some two ticks later; Place waits once for a
--	                                 batch, PlaceAll once for all, so end a set's Build with it.
--	Copy(parts, parent, from, to, scale?) -> parts   what Place answered for `from`, again at
--	                                 `to`. Copies share the mesh and are drawn with the first.
--	Together({ job, job, .. }, patience?, points?)   runs functions side by side and returns when all
--	                                 are done; raises the first fault, or after 120 seconds.
--	                                 `points` is what each job costs, for Pace.
--	                                 Place and PlaceAll may be called inside a job.
--	Pace(points)                     how many points of a mesh building may make in a tick while a
--	                                 film plays, 0 for no limit. The kit counts them between two
--	                                 pieces, before a mesh is handed over and before a surface is
--	                                 painted; Breathe(points) does so in long work of a set's own.
--	Ready()                          has the engine compile the kit's shaders ahead of their first use
--	Lamp(parent, at, colour, brightness, range, { Angle, Shadows, Name }) -> light
--	                                 a light with an unseen holder. Angle makes it a cone
--	                                 along the look of `at`. Shadows are off: they cost most.
--	Piece(batch)                     Triangles(batch) -> count
--	Surface(name) -> Material        Surfaces() -> all names
--	Apply(part, name, { Tint, Glow })   a surface on a MeshPart of your own, whose UVs must
--	                                 be metres / Span(name). A plain Part stretches the
--	                                 picture over each face: use Shape.Box instead.
--	Span(name) -> metres one picture covers
--	Label(batch, patch, u, v, text, { Height, Ink, Plate, Band })
--
-- SHAPES, Kit.Shape.* (triangles at Detail 1 / 0.5)
--	Box(batch, surface, at, size, bevel?)                                          140 / 44
--	Cylinder(.., at, radius, height, { Bevel, Sides, Open, Top })                  450 / 220
--	Tank(.., at, radius, length)                                                   900 / 220
--	Pipe(.., points, radius, { Bend, Sides, Caps, Flanges, FlangeSurface })        350 / 130
--	Cable(.., points, radius, sag?, down?)                                         180 / 50 a span
--	Collar(.., middle, way, radius, long)          a clamp on a pipe
--	Ring(.., at, radius, width, depth, { From, Degrees, Corner, Relief, ReliefSurface, Caps })
--	                                                                             8,600 / 4,300 whole
--	Panel(.., at, width, height, { Depth, Bevel, Screws, ScrewSize, Rim, RimSurface })  380 / 42
--	Doorway(batch, at, width, height, { Corner, Frame, Depth, Surface, SealSurface, Bolts })
--	                                                                             7,400 / 1,900
--	Corridor(batch, at, length, width, height, { Corner, WallSurface, FloorSurface,
--	    CeilingSurface, Bay, Without = { Left = true } })                        3,100 / 220 a metre
--	Truss(.., from, to, width, { Radius, Bays, Sides, Joints })                  1,000 / 77 a bay
--	Rail(.., points, height, { Radius, Apart, Middle, PostSurface, Up })           220 / 130 a metre
--	Torn(.., patch, { Curl, Reach, Thickness, BackSurface })                       280 / 90 a metre
--	Screw(.., at, radius)                                                          72 / 0
--	FlatPatch(at, width, height)     ArcPatch(at, radius, from, degrees, height, inside?)
--	Plate(.., patch, u0, v0, u1, v1, height, bevel?)                               90 / 42
--	Ground(.., patch, shelter?)      a patch's bare ground
--	Sweep, Lathe, RoundedOutline, BevelledOutline, Inward, Frames   for shapes of your own
--
-- MACHINERY, Kit.Greeble.*
--	Cover(batch, patch, { Scale, Density, Height, Panels, Blocks, Pipes, Lamps, LampChance, Ground })
--	    Clusters with calm between. Scale is the size of the big panels: 3 on a hull, 0.6 on a
--	    wall beside the camera. For a square metre at Scale 1: 2,000 / 900 / 260 at 0.25.
--	Vent(.., patch, height)          Lamp(batch, light, patch, u0, v0, u1, v1, height)
--	Pipes(.., patch, u0, u1, v, radius, count)       Part(patch, u0, v0, u1, v1, h?) a piece of it
--
-- MARKS, Kit.Mark.* (all on a patch, all thin paint)
--	Text(batch, patch, u, v, text, { Height, Ink, Weight, From = "Left", Lift }) -> width
--	Warning(batch, ink, patch, u, v, size)           Arrow(batch, ink, patch, u, v, size, degrees?)
--	Stripes(batch, ink, patch, u0, v0, u1, v1)       Band(batch, ink, patch, u0, v0, u1, v1)
--	Barcode(batch, ink, patch, u, v, width, height)
--	SerialPlate(batch, patch, u, v, width, title, number)
--	Strokes(text, height)            the font itself, as lines

local Greebles = require(script.Greebles)
local Marks = require(script.Marks)
local Mesh = require(script.Mesh)
local Parts = require(script.Parts)
local Shapes = require(script.Shapes)
local Surfaces = require(script.Surfaces)

export type Batch = Mesh.Batch
export type Patch = Shapes.Patch

return {
	Batch = Mesh.Batch,
	Place = Mesh.Place,
	PlaceAll = Mesh.PlaceAll,
	Copy = Parts.Copy,
	Together = Parts.Together,
	Ready = Surfaces.Ready,
	Pace = Parts.Pace,
	Breathe = Parts.Breathe,
	Lamp = Parts.Lamp,
	Piece = Mesh.Piece,
	Triangles = Mesh.Triangles,
	Shape = Shapes,
	Greeble = Greebles,
	Mark = Marks,
	Label = Marks.Label,
	Surface = Surfaces.Material,
	Span = Surfaces.Span,
	Surfaces = Surfaces.Names,
	Apply = Surfaces.Wear,
}
