# Reference weather

The shared module evaluates small headless queries and verification fixtures.
It does not retain a CPU copy of GPU volume pages. Authored settings live in
`scene::WeatherCompute`; `Compile` validates and quantizes them once, producing
canonical integer inputs and a separately named physical encoding profile.
Persisted `LayerName` text supplies the default layer key through uint32 FNV-1a
(offset 2166136261, multiplier 16777619) followed by the reference avalanche
hash. Process-local name handles never enter field identity. Explicit key
overrides exist for reference fixtures and adapters carrying canonical keys.
Runtime queries and rendering use the same default compilation path.

## Script sampling

`WeatherCompute:Sample(position[, groundHeight])` returns an owned record of
physical atmosphere and weather-consumer values in both Luau and JavaScript.
Positions and the optional ground height use metres; the omitted ground height
is zero. The query uses accepted authoritative controls and the canonical
clock, never a client's interpolated rendering time or GPU volume readback.
Stateful replicas sample their validated copied checkpoint without retaining a
CPU solver grid. Disabled, unavailable or incompatible weather returns nil in
Luau and null in JavaScript. Malformed arguments are refused.

`Layer` and `Mode` are strings. `Tick` and `Epoch` are decimal strings so values
above 2^53 survive both VMs. `DefinitionRevision` is numeric. The record includes
condensate kg/m^3, vapour kg/kg, temperature Celsius, pressure hPa, wind m/s,
ice fraction, liquid/snow/hail mm/h, melting fraction and spawn seed, hail
diameter in metres, evaporated fraction, fog extinction per metre, charge
separation, hail growth, and the debris and damage potential of the layer's
tornadoes. Returned values are copies; editing the record does not edit ECS
state.

`WeatherVortex:SampleVortex(position)` returns what one tornado does to the air
there: wind, pressure deficit, condensation, debris, damage potential and
influence, with the foot's position, the energy and the clock seconds they were
evaluated at.

## Algorithm version 1

Reference noise is periodic every 2^24 canonical cells on each axis. Coordinates
use their low 24 bits, independent of camera rebasing. Cumulative drift is a
modulo-2^32 Q8 sampling position plus twelve retained fractional bits.
Q20 per-tick wind preserves slow motion, and the combined position wraps modulo
2^44. The displacement period and spatial period
agree. Neighbor corner keys wrap at the lattice boundary. Negative wind and
coordinate wrap therefore preserve continuous sampling of the same torus.
The altitude envelope samples canonical cell centres, including one-cell layers.
It uses the full signed Y coordinate and finite layer
bounds. A remote coordinate never wraps into the authored vertical layer.

The hash operates on uint32 words with modular overflow:

1. XOR the word with itself shifted right 16.
2. Multiply by `0x7feb352d`.
3. XOR with itself shifted right 15.
4. Multiply by `0x846ca68b`.
5. XOR with itself shifted right 16.

Corner keys combine seed, hashed layer key, purpose, hashed time epoch and
coordinates multiplied by `0x9e3779b9`, `0x85ebca6b` and `0xc2b2ae35`.
The high eight hash bits provide the corner code. Spatial interpolation uses
Q8 smoothstep `(f*f*(768-2*f)+32768)>>16`, then rounded interpolation
`(a*(256-f)+b*f+128)>>8`. Integer divisions on signed scalar responses truncate
toward zero. No floating-point value enters reference evaluation.

The time epoch is the low 32 bits of `PhaseTick >> 8`. Its Q8 fraction is
`PhaseTick & 255`. Adjacent epochs blend with the same smoothstep; the seeded
noise has a declared 2^40-phase-tick period with matching value and smooth
underlying derivative at the wrap. Byte quantization has the expected discrete
steps. The fractional phase retained by anchors preserves timeline arithmetic;
version 1 reference cells sample whole phase ticks.

Front, moisture, body, erosion, temperature and each wind component use distinct
purpose keys. Fronts correlate moisture, temperature and pressure without
reshuffling unrelated purpose fields. Layer shape multiplies a bounded vertical
envelope, coverage response, growth envelope and moisture surplus. A named
linear cosmetic saturation proxy responds to the authored temperature/lapse
profile. This field is a designed weather approximation, not an atmospheric
forecast or a mass-conserving fluid simulation.

## Storm structure

Every control below defaults to zero, and zero leaves the bytes of the plain
field unchanged. `Compile` quantizes them once; scalar, batch and GLSL evaluation
share the same integer responses.

A sounding replaces the linear lapse, the single vapour ratio and the uniform
wind with up to four levels, interpolated by altitude. Each level carries the
code that saturates at its temperature, so a moist layer under a dry one makes
cloud only where it belongs. `WindMetresPerSecond` is then the storm motion. The
difference between a level's wind and that motion carries each noise lattice
away over that lattice's own life, so shear tilts and stretches cloud by a
bounded amount however old the weather is.

Storm cells live on a square lattice that drifts with the storm motion. Each
square hashes one cell per lifetime: whether it forms, how strong it is and where
it stands. The cell grows, rains and decays as a pure function of the phase tick
and stays inside its square, so one lookup is complete. It adds an updraft,
inflow below its middle, outflow above and an anvil over its upper half, and
scales rain through `PrecipitationCode`. Its cold pool spreads over the ground
with the gust fastest at the edge and warm air riding up over it.

A front is a line carried along its heading and bent by the large-scale noise.
The colder air forms a wedge under the warmer, two cells back per cell of height.
Air behind differs by the authored drop over the authored width, with a gust and
lift along the line.

`DensityUpperBound` includes the largest lift a cell or front adds, so an empty
certificate stays valid with storms on.

## Precipitation through the column

Rate, phase and temperature come from the column above the query. Hail grows with
the cold updraft it was held in: the mass-mean diameter runs from 5 to 50 mm
aloft, inside an exponential size distribution. A ventilated stone's diameter to
the power 1.75 shrinks with the warm degree-metres it falls through, so pea hail
melts out where large stones land. What is lost becomes rain.

`RainEvaporation` lets rain below cloud evaporate toward the wet-bulb
temperature. The vapour it adds and the heat it takes balance through the latent
heat used by the solver.

`weather-precipitation.glsl` mirrors this on the device for particles. The CPU
sampler stays the reference, and a GPU test compares them.

## Light under cloud

`QueryOverheadCloud` samples extinction on world-fixed columns round a viewer, and
`SkyLightBelow` turns it into the share of sky light left there: a two-stream
transmittance per column, averaged with weights that reach zero at the patch edge.
The share is continuous in the viewer's position, is 1 above the layer and never
falls below `MINIMUM_SKY_LIGHT`. The renderer multiplies `OutdoorAmbient` by it,
scaled by `WeatherCompute::AmbientDimming`; `Ambient`, which also lights indoors, is
left alone. The cloud itself stays lit by the undimmed sky.

## Tornadoes

A `WeatherVortex` is a child of its layer. `scene::PrepareVortex` resolves its
controls at the layer's clock and `scene::SampleVortex` evaluates it anywhere, so
every reader on every peer sees one tornado and nothing replicates per tick.
`weather-vortex.glsl` mirrors the same terms for clouds of dust and particles.
`ApplyVortices` puts it into a weather sample: the wind blends to the vortex by
influence, pressure falls by the deficit, the air cools as it expands into it,
and the funnel adds condensate.

`CloudBaseMetres` makes the funnel form as a real one does. Air drawn toward the
middle condenses once it has lost as much pressure as it would on its way up to
the cloud base, 0.12 hPa for each metre. The pressure is that of the vortex's own
wind, `drop / (1 + (radius / core)^2)`. So a weak vortex shows a tip high under the
cloud, a stronger one lets it down, and it reaches the ground at a drop of
`0.12 * CloudBaseMetres`. Wind goes by the root of `Energy` and pressure by
`Energy`, so dust whirls on the ground before the tip arrives. Round the funnel
the cloud sinks as a lump, the wall cloud.

| Control | What it does |
|---|---|
| `FunnelFlare` | The power of the pressure profile: 1 a trumpet, 0 a straight pipe |
| `LeanMetres`, `SwayMetres` | Bend the column between its foot and its top; the wind bends with it |
| `SuctionVortices`, `SuctionStrength` | Small whirls round the foot, each with a pressure drop and swirl of its own |
| `DebrisHeightMetres` | A dust skirt, or a shroud up the whole column |

A `FogVolume` that follows a vortex has its noise carried by it: the whole pattern
turns with the storm, and near the core the wind draws it out. The noise eats into
the edge of the cloud, which gives lumps, and leaves the inside thick.
`SampleVortex` holds the smooth shape without the noise.

Under a cloud base the lump and the funnel are one medium, thinner and with larger
lumps where it is the wall cloud. Which `FogVolume` asks does not matter, so a narrow
box round the funnel and a wide one over it show one cloud with no seam. The
hollows between its lumps get less light of the sky, and a high sun hardly reaches
it through the storm above.

The vortex is authored flow, not a solved one. It does not feed back into the
stateful solver or the layer's canonical cells.

## Time and changes

The scene-owned accepted clock carries one cumulative anchor per authored layer.
`InitialAnchor`, `ResolveTime` and `Reanchor` are pure functions over copied
values. Tick is the base-rate weather clock; accepted time scale applies to
phase and displacement once. Reanchoring resolves the old wind/rate first and
copies cumulative phase/displacement before accepting the new parameters.

Resolution uses bounded word products instead of casting absolute time to a
float. Every uint64 tick, including UINT64_MAX, takes constant work. Phase
arithmetic wraps modulo 2^64; field periodicity uses only its declared phase bits.
Seeking before the retained anchor is refused. A paused anchor accepts later
clock ticks while retaining the same phase, displacement and fractional residue.
Wind changes retain that residue before replacing velocity. Quantized velocity
error is at most half a Q20 cell per clock tick, so position error after N ticks
is at most `N * CellSizeMetres / 2097152` metres relative to the authored scaled
trajectory. Q8 presentation sampling adds less than `CellSizeMetres / 256` metres
of position quantization, independently of the retained residue. Older historical
seeking requires the appropriate saved anchor rather than replay from origin.

## Eight-byte semantic codec

The codec order is condensate, temperature anomaly, vapour, pressure anomaly,
wind X, wind Y, wind Z and ice fraction. Unsigned quantities span 0 through 255.
Signed quantities span -127 through 127 and encode as value plus 127; code 255
is reserved and refused. Code order does not prescribe renderer uint32 word
layout or host byte order. Every legal byte is exercised by the owning suite.

The physical profile declares condensate kg water/m^3, vapour kg water/kg dry
air, signed temperature/pressure scales, and velocity m/s per axis. Conversions
are cosmetic interpretations. Vapour water uses dry-air density times volume;
condensate uses volume alone. Optics explicitly multiplies condensate by a
mass extinction coefficient in m^2/kg. These helpers make units visible and do
not claim conservation for procedural growth or random reconstruction.

## Checks and performance

`engine.weather.weather` covers canonical fixtures, large ticks, signed/world
boundaries, changes of wind, pause/resume, scalar/batch parity, generation order,
codec refusal and water/optics conversion. `engine.weather.bench.weather` reports
cost per scalar cell, per batch cell and per direct timeline seek to stdout.
The batch API writes caller-owned spans and allocates nothing. Optimized builds
evaluate integer hash/noise/interpolation in four uint32 lanes using SSE2 or
NEON, then apply the shared scalar semantic response. Tail cells and unsupported
architectures use the scalar reference. O0 also selects scalar evaluation:
its unoptimized intrinsic wrappers measured slower on the available x86 host.
Exact byte parity is checked across spatial/phase boundaries and every tail
length. `just weather-neon` runs the NEON branch under qemu.
Stateful evolution and its complete checkpoints have separate owning APIs.

## Stateful terrain and falling water

The authoritative solver uses a fixed world lattice independent of cameras.
Each physical cell stores eight FP32 values (32 bytes); falling liquid adds one
FP32 concentration per cell. Accepted terrain adds one height per X/Z column
and one packed solid bit per cell. Scratch, retained forcing, diagnostic budgets,
checkpoints and renderer resources are additional memory. The eight-byte
procedural encoding is a presentation product, not complete physical state.

The host samples actual collision geometry when initializing a physical era.
`TerrainRevision` explicitly requests a new terrain snapshot. Seed, lattice,
boundary or physical-model edits start a new era after validation; wind and
appearance edits preserve evolved cells. Ground vapour flux applies only at
real ground-contact air cells. A grid detached above terrain has no invented
source at its artificial bottom face. Solid cells have no transport or weather
consumer response. Horizontal boundaries support periodic, closed and open
faces; the vertical bottom is impermeable to air and drains falling water.

Cloud-to-rain conversion moves water into the falling reservoir. Conservative
upwind flux transports that reservoir with projected air velocity plus a
downward terminal speed. Conversion is an internal transfer, not a ground sink.
Water remains in the inventory until it reaches terrain or an exterior face.
Terrain/bottom exits enter the precipitation budget; other open-face exchanges
enter the signed boundary budget. The declared dry-air/vapour enthalpy model
omits liquid sensible heat consistently. The solver checks CFL, finite ranges,
divergence and water/enthalpy residuals before publishing an entire tick.

Checkpoint format 5 contains the complete definition with its storm controls,
forcing history, budgets, storm diagnostics, terrain heights and mask, falling
reservoir, hail mass and stone count, and physical cells. Older formats are
refused. Decoding is bounded and transactional. Replicas retain checkpoint bytes
with a derived query index, not another solver grid. Both integrity metadata and observed ECS
write versions invalidate that index, including replacements that retain the
old footer. Failed initialization retains a diagnostic and retries after
accepted inputs or checkpoint writes change. Terrain preparation uses ECS
write/membership versions to skip unchanged broadphase synchronization and rays.

GPU stateful evolution is cosmetic and never supplies gameplay queries. It
stages physical cells, falling water and terrain flags together and publishes
them only after completed validation. Resource and recording failures retain a
compatible completed publication or select the graphics fallback. Runtime
parity and timing require the opt-in real-device fixtures.

A submission of it is limited by its work, `SIMULATION_SUBMISSION_WORK`, because
the device shows nothing else while one runs. A transition with more is cut
between dispatches, inside a tick or a projection too, and goes on with one
submission a frame. Where it is cut changes no bit of the result, and only its
end is published. A client shows a first checkpoint as it is and then works off
the ticks to its clock. One transition takes at most
`SIMULATION_TRANSITION_SUBMISSIONS` or a single tick. A device that steps slower
than the clock logs it once. The checkpoints then carry it on, and it lags by
the time between two of them and one transition.

## Stateful storm dynamics

With a sounding, storm cells, a front, rain evaporation or hail on, the solver
measures air against a hydrostatic reference built from the sounding, or from
the linear lapse without one. With all of them at zero the plain solver runs,
bit for bit. Buoyancy in m/s² is `g * clamp((T - T0) / T0K + 0.61 * (rv - rv0)
- (cloud + rain + hail) / rho, -1, 1)`, with `rho` fixed at 1.225 kg/m³. Rising
air cools at `g / 1005` °C per metre. Saturation uses the Tetens formula at
reference pressure, and reference humidity is capped at 95%.

Storm triggers are warm, moist bubbles placed by seed, epoch and tick. They
live for the first quarter of a cell's life and relax air over 60 s toward at
most 10 °C of extra warmth. A front is full depth to 1500 m above the bottom of
the grid, fades out by 4500 m, and sets matching inflow at open faces.

Rain collects cloud at `0.0052 * (rain / 1 g/m³)^0.875` per second. It
evaporates toward the wet bulb at `0.0015 * RainEvaporation *
(rain / 1 g/m³)^0.65` per second, which makes cold pools.

Hail stores mass (kg/m³) and stones (1/m³) per cell. Embryos start at 5 mm,
stones stop at 100 mm, fall speed is `114.5 * sqrt(D)` m/s, and `D^1.25`
shrinks linearly with time in warm air. Freezing releases 334 kJ/kg and melting
takes it back. Stones under 1 mm become rain.

Lift work, divergence enthalpy, trigger water and heat, and ground hail each
have a named budget, so the water and enthalpy residuals cover every source.
Substeps respect all three axes and the fastest stone.

Memory admission is 200 bytes per cell on the CPU and 260 on the GPU, or 224 and
284 with hail; the GPU also counts its diagnostics readback and storm frames.
Grids hold at most 65,536 cells, 2 to 128 per axis.

The GPU reads one storm frame per tick, built by the same CPU code, and mirrors
the cell formulas in `weather-evolve.comp`. It agrees within tested tolerances,
not bit for bit. Checkpoint replay is bit-exact only within one binary.

## CPU packing comparison

The owning benchmark suite compares two uint32 words, eight byte planes and
software E4M3 normalized values. These are offline CPU conversion fixtures,
not renderer layouts or hardware FP8 support claims. Words and byte planes
round-trip every semantic byte exactly. E4M3 is explicitly lossy: exhaustive
codec-byte checks bound the error to eight unsigned codes and four signed
anomaly/velocity codes. Signed fields normalize around zero rather than encoding
the codec's bias as a physical value. Software lookup tables implement nearest
even rounding and use only the finite normalized [-1,1] subset.

Every compared cell representation still occupies eight bytes. Software FP8
therefore provides no cell payload saving over the semantic byte codec; its
four conversion tables add 1024 bytes. The CPU comparisons do not choose a GPU
storage format, quantify optical image error or replace backend bandwidth and
shader measurements. The benchmark retains identical canonical input across
iterations, and consumes packed data before decoding to prevent folding the
round trip into a copy.


## Certified empty procedural intervals

`DensityUpperBound` bounds the condensate byte over every X/Z coordinate and
future phase in a closed Y interval. It refuses unsupported versions, invalid
canonical controls and reversed intervals. The caller includes the entire
sampling halo; testing eight corners at one tick cannot certify future absence.
A zero bound permits density payload omission. Vapour, temperature and wind
may still be nonzero, and stateful solver history is outside this certificate.

The proof treats each noise code as any integer from 0 through 255. The signed
positive extreme is therefore 128. It bounds vapour above, temperature and
saturation below, and moisture surplus above. The lapse response takes the
endpoint selected by its sign and preserves C++ signed truncation. A page's
cell-centred integer triangle reaches its maximum at an endpoint or one of the
two central layer cells clamped into the interval. Coverage and growth cannot
increase that envelope. The final bound is the integer floor of envelope maximum
times surplus maximum divided by 255. These are dimensionless encoded values,
not a claim of conserved physical water.

The owning suite covers signed coordinate extremes, thin layers, halo contact,
invalid canonical controls, and one million actual evaluator samples using
seeds 1, 7, 19, 101 and 1729. Independent brute force checks cover every interval
for thicknesses one through 64. The scratch mathematical check uses SymPy,
mpmath, NumPy and Z3 outside the project environment, with a fixed two-second
solver limit per lemma; no Python tooling is added to the repository.
