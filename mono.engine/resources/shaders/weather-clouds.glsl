#ifndef WEATHER_CLOUDS_GLSL
#define WEATHER_CLOUDS_GLSL

// The cloud march and its bake variant share every field read. The march
// is `weather-clouds.comp`; `weather-bake.comp` defines WEATHER_BAKE.

#include "projection.glsl"
#include "weather-common.glsl"
// The bake variant (`weather-bake.comp`) has no samplers, so its buffers
// start at binding 0.
#ifdef WEATHER_BAKE
#define WEATHER_BUFFER_BASE 0
#else
#define WEATHER_BUFFER_BASE 7
#endif
#define WEATHER_CLOCK_BINDING (WEATHER_BUFFER_BASE + 4)
#include "weather-clock.glsl"
#include "weather-assembly.glsl"
#include "weather-profile.glsl"

layout(local_size_x = 8, local_size_y = 8) in;
#ifndef WEATHER_BAKE
layout(set = 0, binding = 0) uniform sampler2D depthImage;
// Raw density baked from the field by `weather-bake.comp`; see `pass.Bake*`.
layout(set = 0, binding = 2) uniform sampler3D bakedDensity;
// Finished density near the camera from `weather-detail.comp`, one texture per
// clipmap level, finest first; see `pass.Detail*`.
layout(set = 0, binding = 3) uniform sampler3D detailDensity0;
layout(set = 0, binding = 4) uniform sampler3D detailDensity1;
layout(set = 0, binding = 5) uniform sampler3D detailDensity2;
#endif
layout(set = 0, binding = WEATHER_BUFFER_BASE, std430) readonly buffer Cells { uvec2 cells[]; } inputField;
layout(set = 0, binding = WEATHER_BUFFER_BASE + 1, std430) readonly buffer Summaries { uvec4 values[]; } inputSummary;
layout(set = 0, binding = WEATHER_BUFFER_BASE + 2, std430) readonly buffer Pages { ivec4 keys[]; } pageTable;
layout(set = 0, binding = WEATHER_BUFFER_BASE + 3, std430) readonly buffer PreviousPages { ivec4 keys[]; } previousPageTable;
#ifdef WEATHER_BAKE
layout(set = 1, binding = 0, r16f) writeonly uniform image3D bakeImage;
#else
layout(set = 1, binding = 0, rgba16f) writeonly uniform image2D outputImage;
layout(set = 1, binding = 1, rgba16f) writeonly uniform image2D cloudDepthImage;
#endif
struct WeatherSunShadow {
	vec4 Regions[4];
	vec4 Controls;
	vec4 ToSun;
	vec4 Receiver;
};

layout(set = 2, binding = 0) uniform Pass {
	// Clip space to world space measured from the eye.
	mat4 ClipToEye;
	vec4 Eye;
	vec4 Minimum;
	vec4 Maximum;
	vec4 ColourExtinction;
	vec4 Sun;
	vec4 SunColour;
	vec4 Ambient;
	uvec4 Quality;
	WeatherField Field;
	uvec4 ImageExtent;
	WeatherSunShadow SunShadow;
	// The baked density box: canonical cell origin and cell size, then the
	// voxel counts and the cells in the height of a voxel, zero when not in use.
	// With one cell to a voxel, voxel v holds the field at canonical cell
	// (origin + v), so hardware trilinear matches the field's.
	vec4 BakeOrigin;
	vec4 BakeVoxels;
	// Clipmap levels (`weather-detail.comp`), finest first: origin in the
	// level's own voxels and its voxel size, then the voxel counts and
	// whether it is in use.
	vec4 DetailOrigin[3];
	vec4 DetailVoxels[3];
	// x: the frame in the temporal jitter sequence, zero for none; see
	// `WeatherRayUniforms::Frame`.
	uvec4 Frame;
	// The drawing cloud's `WeatherLook`: canonical y = presented y * x + y,
	// then the texture's scale, strength and drift, and x of `LookKeys` its seed key and y the
	// bits of how far light spreads through it.
	vec4 Vertical;
	vec4 Texture;
	uvec4 LookKeys;
} pass;

// The cloud shadow map cached this frame, read as each sample's sun
// transmittance. Zero cascades means none, and every sample is fully lit.
#ifndef WEATHER_BAKE
#define WEATHER_SHADOW_INLINE_STATE
#define WEATHER_SHADOW_SAMPLER_SET 0
#define WEATHER_SHADOW_SAMPLER_BINDING 1
#define weatherShadow pass.SunShadow
#include "weather-shadow-lighting.glsl"

// The view's local lights and the atlas of what casts in front of them.
#define MEDIUM_UNIFORM_SET 2
#define MEDIUM_SAMPLER_SET 0
#define MEDIUM_LIGHTS_BINDING 1
#define MEDIUM_SHADOW_BINDING 2
#define MEDIUM_SHADOW_SAMPLER 6
#include "medium-lighting.glsl"
#include "medium-scatter.glsl"
#endif

WeatherField effectiveField;

#define WEATHER_FIELD_PAGES pageTable.keys
#include "weather-field.glsl"

// Bound the LOD approximation at the actual integration samples. A few
// residency probes cannot certify contrast between those probes.
float allowedDensityError = 0.0;
bool sampledCompact = false;

vec3 FromEye(vec2 uv, float depth) {
	vec4 position = pass.ClipToEye * vec4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, depth, 1.0);
	return position.xyz / position.w;
}

// Henyey-Greenstein phase for asymmetry `g` at the cosine between the ray and
// the direction to the sun.
float CloudPhase(float g, float cosine) {
	return (1.0 - g * g) / (12.566370614359 * max(pow(1.0 + g * g - 2.0 * g * cosine, 1.5), 0.0001));
}

bool Interval(vec3 origin, vec3 direction, float maximum, out float enter, out float exit) {
	enter = 0.0;
	exit = maximum;
	for (uint axis = 0u; axis < 3u; ++axis) {
		if (abs(direction[axis]) < 1e-7) {
			if (origin[axis] < pass.Minimum[axis] || origin[axis] > pass.Maximum[axis]) return false;
			continue;
		}
		float first = (pass.Minimum[axis] - origin[axis]) / direction[axis];
		float second = (pass.Maximum[axis] - origin[axis]) / direction[axis];
		enter = max(enter, min(first, second));
		exit = min(exit, max(first, second));
	}
	return exit > enter;
}

// Codes this ray has rebuilt for cells no resident page holds. Each such sample
// rebuilds eight with the full noise set, so a long horizon ray through
// unresident cloud could otherwise run thousands of evaluations for one pixel.
// Past the budget the ray stops. Resident pages, including the approximation
// guard over them, are not counted, so a fully resident layer is unchanged.
const uint RECONSTRUCTION_BUDGET = 1024u;
uint reconstructions = 0u;

float DensityCode(ivec3 point) {
	point = clamp(point, ivec3(0), ivec3(effectiveField.Grid.xyz) - 1);
	return float(WeatherChannelCode(inputField.cells[WeatherCellIndex(uvec3(point), effectiveField.Grid.xyz)], WEATHER_CHANNEL_DENSITY)) / 255.0;
}

int FindPreviousPage(ivec3 coordinate, uint lod) {
	ivec4 key = ivec4(PageOrigin(coordinate, 8 << lod), int(lod));
	uint low = 0u;
	uint high = pass.Quality.z;
	while (low < high) {
		uint middle = low + (high - low) / 2u;
		if (PageKeyLess(previousPageTable.keys[middle], key)) low = middle + 1u;
		else high = middle;
	}
	return low < pass.Quality.z && all(equal(previousPageTable.keys[low], key)) ? int(low) : -1;
}

uint PreviousLodAt(vec3 canonical) {
	if (pass.Quality.z == 0u) return 0u;
	uint maximumLod = uint(previousPageTable.keys[pass.Quality.z - 1u].w) & 31u;
	ivec3 coordinate = ivec3(floor(canonical));
	for (uint lod = 0u; lod <= maximumLod; ++lod)
		if (FindPreviousPage(coordinate, lod) >= 0) return lod;
	return 0u;
}

int PageAt(vec3 canonical) {
	ivec3 coordinate = ivec3(floor(canonical));
	for (uint lod = 0u; lod <= effectiveField.Phase.w; ++lod) {
		int page = FindPage(coordinate, lod);
		if (page >= 0) return page;
	}
	return -1;
}

float SparseCode(ivec3 coordinate, uint lod) {
	bool budgeted = true;
	int index = FindPage(coordinate, lod);
	if (index >= 0) {
		ivec4 page = pageTable.keys[index];
		uint descriptor = uint(page.w);
		uint kind = (descriptor >> 5u) & 3u;
		if (kind == 2u) return 0.0;
		uvec3 point = uvec3((coordinate - page.xyz) / (1 << (descriptor & 31u)));
		uint baseWord = descriptor >> 7u;
		if (kind == 0u) {
			uint cell = baseWord / 2u + point.x + 8u * (point.y + 8u * point.z);
			return float(WeatherChannelCode(inputField.cells[cell], WEATHER_CHANNEL_DENSITY)) / 255.0;
		}
		if (kind == 1u) {
			uvec2 address = WeatherAssemblyAddress(point);
			uvec2 scalarWords = inputField.cells[baseWord / 2u + address.x * 4u];
			if (!WeatherAssemblyUnsafe(scalarWords)) {
				sampledCompact = true;
				return float(WeatherAssemblyDensityCode(scalarWords, address.y)) / 255.0;
			}
			budgeted = false;
		}
	}
	// Border and missing pages reconstruct canonical samples, so allocation
	// refusal cannot make a hole nearby; only a ray past its reconstruction
	// budget stops short.
	if (budgeted) {
		if (reconstructions >= RECONSTRUCTION_BUDGET) return 0.0;
		++reconstructions;
	}
	return float(WeatherDensityCode(effectiveField, coordinate)) / 255.0;
}

bool SparseEmpty(vec3 canonical, int selected) {
	if (selected < 0) return false;
	uint descriptor = uint(pageTable.keys[selected].w);
	// The empty certificate covers every canonical sample in the page and its
	// interpolation halo for every time, independent of a sampled summary.
	if (((descriptor >> 5u) & 3u) == 2u) return true;
	uint lod = descriptor & 31u;
	// Coarse point samples cannot certify the occupancy between canonical cells.
	if (lod > 0u) return false;
	if (pass.Quality.z > 0u && uintBitsToFloat(pass.Quality.w) < 1.0) return false;
	int stride = 1 << lod;
	vec3 local = canonical - vec3(pageTable.keys[selected].xyz);
	vec3 edge = min(local, vec3(8 * stride) - local);
	if (min(min(edge.x, edge.y), edge.z) < 1.5 * float(stride)) return false;
	// The edge margin keeps all eight lod-0 trilinear corners in this same page.
	return inputSummary.values[selected].x == 0u;
}

float SparseDensityAtLod(vec3 canonical, uint lod) {
	int stride = 1 << lod;
	vec3 point = canonical / float(stride);
	ivec3 cell = ivec3(floor(point)) * stride;
	float corners[8];
	for (uint corner = 0u; corner < 8u; ++corner)
		corners[corner] = SparseCode(cell + TrilinearCorner(corner) * stride, lod);
	return TrilinearMix(corners, fract(point));
}

float CanonicalDensityAtLod(vec3 canonical, uint lod) {
	int stride = 1 << lod;
	vec3 point = canonical / float(stride);
	ivec3 cell = ivec3(floor(point)) * stride;
	float corners[8];
	for (uint corner = 0u; corner < 8u; ++corner)
		corners[corner] = float(WeatherDensityCode(effectiveField, cell + TrilinearCorner(corner) * stride)) / 255.0;
	return TrilinearMix(corners, fract(point));
}

float SparseCurrentDensity(vec3 canonical, int selected, out bool approximated) {
	uint lod = selected >= 0 ? uint(pageTable.keys[selected].w) & 31u : 0u;
	uint parentLod = lod + 1u;
	float edgeDistance = 1.5;
	if (selected >= 0) {
		float stride = float(1 << lod);
		vec3 local = canonical - vec3(pageTable.keys[selected].xyz);
		vec3 edge = min(local, vec3(8.0 * stride) - local);
		edgeDistance = min(min(edge.x, edge.y), edge.z) / stride;
	}
	// Near its edge a page blends into the nearest coarser page that holds the point.
	bool blended = edgeDistance < 1.5;
	if (blended) {
		while (parentLod <= effectiveField.Phase.w && FindPage(ivec3(floor(canonical)), parentLod) < 0) ++parentLod;
		blended = parentLod <= effectiveField.Phase.w;
	}
	// Compact means need the same optical error check as coarse samples.
	// Comparing them with their own decoded means would not bound that error.
	sampledCompact = false;
	float densities[2];
	for (uint level = 0u; level < (blended ? 2u : 1u); ++level)
		densities[level] = SparseDensityAtLod(canonical, level == 0u ? lod : parentLod);
	approximated = blended || lod > 0u || sampledCompact;
	// Blend one density before integrating; overlap never doubles optical depth.
	return blended ? mix(densities[1], densities[0], smoothstep(0.5, 1.5, edgeDistance)) : densities[0];
}

float SparseDensity(vec3 canonical, int selected) {
	bool approximated;
	float density = SparseCurrentDensity(canonical, selected, approximated);
	float transition = clamp(uintBitsToFloat(pass.Quality.w), 0.0, 1.0);
	if (pass.Quality.z > 0u && transition < 1.0) {
		// Retain topology only. Reevaluate its samples at the accepted current
		// time so a transition never blends two different weather clocks.
		float previous = CanonicalDensityAtLod(canonical, PreviousLodAt(canonical));
		density = mix(previous, density, transition);
		approximated = true;
	}
	if (!approximated) return density;
	float fine = CanonicalDensityAtLod(canonical, 0u);
	// One guard bounds compact, spatial LOD and topology blending together.
	return abs(density - fine) <= allowedDensityError ? density : fine;
}

float DensityAt(vec3 world, int selected) {
	vec3 lattice = world / pass.Minimum.w;
	if (effectiveField.Origin.w == 0) return SparseDensity(lattice, selected);
	vec3 point = (lattice - vec3(effectiveField.Origin.xyz)) / float(effectiveField.Origin.w);
	ivec3 cell = ivec3(floor(point));
	float corners[8];
	for (uint corner = 0u; corner < 8u; ++corner)
		corners[corner] = DensityCode(cell + TrilinearCorner(corner));
	return TrilinearMix(corners, fract(point));
}

bool EmptyNeighborhood(vec3 world, out int selected) {
	selected = -1;
	// Sparse borders may reconstruct missing neighbours; their old maxima cannot prove emptiness.
	if (effectiveField.Origin.w == 0) {
		vec3 canonical = world / pass.Minimum.w;
		selected = PageAt(canonical);
		return SparseEmpty(canonical, selected);
	}
	ivec3 cell = ivec3(floor((world / pass.Minimum.w - vec3(effectiveField.Origin.xyz)) / float(effectiveField.Origin.w)));
	ivec3 brick = clamp(cell / 8, ivec3(0), ivec3(effectiveField.Bricks.xyz) - 1);
	// Interpolation reaches neighboring bricks. Their maxima must also be zero before skipping.
	for (int z = -1; z <= 1; ++z) for (int y = -1; y <= 1; ++y) for (int x = -1; x <= 1; ++x) {
		ivec3 point = clamp(brick + ivec3(x, y, z), ivec3(0), ivec3(effectiveField.Bricks.xyz) - 1);
		if (inputSummary.values[WeatherBrickIndex(uvec3(point), effectiveField.Bricks.xyz)].x != 0u) return false;
	}
	return true;
}

#ifdef WEATHER_BAKE
// The field's exact value at one canonical cell. A voxel sits on a cell, so
// trilinear weights are zero and one read replaces `DensityAt`'s eight: the
// cell of a dense resident page, zero in a certified empty page, otherwise
// the canonical code. Compact and coarse pages approximate, so they take the
// canonical code too, which is what `DensityAt` falls back to with no error
// allowed. Dense fields read their grid.
float BakedCellDensity(ivec3 cell) {
	if (effectiveField.Origin.w != 0) {
		vec3 world = vec3(cell) * pass.Minimum.w;
		int selected;
		return EmptyNeighborhood(world, selected) ? 0.0 : DensityAt(world, selected);
	}
	int page = FindPage(cell, 0u);
	if (page >= 0) {
		ivec4 key = pageTable.keys[page];
		uint descriptor = uint(key.w);
		uint kind = (descriptor >> 5u) & 3u;
		if (kind == 2u) return 0.0;
		if (kind == 0u) {
			uvec3 point = uvec3(cell - key.xyz);
			uint index = (descriptor >> 7u) / 2u + point.x + 8u * (point.y + 8u * point.z);
			return float(WeatherChannelCode(inputField.cells[index], WEATHER_CHANNEL_DENSITY)) / 255.0;
		}
	}
	return float(WeatherDensityCode(effectiveField, cell)) / 255.0;
}

// One thread per (x, z) column of the baked box, writing every voxel of it.
void main() {
	effectiveField = WeatherClockField(pass.Field);
	ivec3 voxels = ivec3(pass.BakeVoxels.xyz);
	ivec2 column = ivec2(gl_GlobalInvocationID.xy);
	if (any(greaterThanEqual(column, voxels.xz))) return;
	// Exact cell values: the LOD guard accepts no approximation error.
	allowedDensityError = 0.0;
	// A tall layer takes one cell in every few up a column. The field changes
	// slowly over cells, so the march's filter fills the rest in closer than an
	// average of them would.
	ivec3 stride = ivec3(1, int(pass.BakeVoxels.w), 1);
	for (int y = 0; y < voxels.y; ++y) {
		ivec3 voxel = ivec3(column.x, y, column.y);
		float density = 0.0;
		if (effectiveField.Phase.z != 0xffffffffu) density = BakedCellDensity(ivec3(pass.BakeOrigin.xyz) + voxel * stride);
		imageStore(bakeImage, voxel, vec4(density));
	}
}
#else
// Raw density from the baked box, or a negative value when `world` is
// outside it and the field must be read directly. Away from the box edge it
// is the cubic B-spline of the bake, so distant cloud edges do not show the
// cell grid as blocks; the outer voxels, whose B-spline taps would reach past
// the baked counts, and voxel clouds, which keep their blocks, use trilinear.
float BakedDensity(vec3 world, uint profile) {
	if (pass.BakeVoxels.w == 0.0) return -1.0;
	vec3 voxel = (world / pass.BakeOrigin.w - pass.BakeOrigin.xyz) / vec3(1.0, pass.BakeVoxels.w, 1.0);
	if (any(lessThan(voxel, vec3(0.0))) || any(greaterThan(voxel, pass.BakeVoxels.xyz - 1.0))) return -1.0;
	if (profile != PROFILE_VOXEL && all(greaterThanEqual(voxel, vec3(1.5))) &&
		all(lessThanEqual(voxel, pass.BakeVoxels.xyz - 2.5)))
		return max(WeatherSmoothDensity(bakedDensity, voxel + 0.5, pass.BakeVoxels.xyz), 0.0);
	vec3 at = min(voxel + 0.5, WeatherLastTexel(pass.BakeVoxels.xyz));
	return texture(bakedDensity, at / vec3(textureSize(bakedDensity, 0))).r;
}

// Finished density from one clipmap level, and how much of it to use: one
// inside, falling to zero over the outer tenth of the level so the switch to
// the next does not show as a line. The bottom and top fade only where the
// level stops short of the layer's own. Zero weight outside. Voxel clouds keep
// their blocks, so they never read a level. Level 0's voxels are a quarter
// cell and read trilinear; the coarser levels' voxels reach a whole cell, where
// trilinear shows the voxel grid as blocks in distant cloud edges, so they
// read the cubic B-spline instead.
vec2 DetailSample(uint level, vec3 world) {
	vec4 origin = pass.DetailOrigin[level];
	vec4 counts = pass.DetailVoxels[level];
	if (counts.w == 0.0 || pass.ImageExtent.z == PROFILE_VOXEL) return vec2(0.0);
	vec3 voxel = world / origin.w - origin.xyz;
	vec3 fraction = voxel / counts.xyz;
	if (any(lessThan(fraction, vec3(0.0))) || any(greaterThan(fraction, vec3(1.0)))) return vec2(0.0);
	float density = level == 0u
		? texture(detailDensity0, min(voxel, WeatherLastTexel(counts.xyz)) / vec3(textureSize(detailDensity0, 0))).r
		: level == 1u ? WeatherSmoothDensity(detailDensity1, voxel, counts.xyz)
					  : WeatherSmoothDensity(detailDensity2, voxel, counts.xyz);
	if (density < 0.0) return vec2(0.0);
	vec2 horizontal = min(fraction.xz, 1.0 - fraction.xz);
	float inside = min(horizontal.x, horizontal.y);
	if (origin.y * origin.w > pass.Minimum.y) inside = min(inside, fraction.y);
	if ((origin.y + counts.y) * origin.w < pass.Maximum.y) inside = min(inside, 1.0 - fraction.y);
	return vec2(density, smoothstep(0.0, 0.1, inside));
}

// The coarse path: the baked box, or the field itself outside it, shaped by
// the preset and textured like the coarsest clipmap level (one voxel per
// cell), so clouds keep the same detail across the switch out of the last
// level. Zero where the field is empty.
float CoarseDensity(uint profile, vec3 world) {
	vec3 sampled = ProfileSample(profile, world, pass.Minimum.w);
	float raw = BakedDensity(sampled, profile);
	if (raw < 0.0) {
		int selected;
		if (EmptyNeighborhood(sampled, selected)) return 0.0;
		raw = DensityAt(sampled, selected);
	}
	if (raw <= 0.0) return 0.0;
	float height = ProfileHeight(world, pass.Minimum.y, pass.Maximum.y);
	float density = ProfileErode(profile, ProfileDensity(profile, raw, height), world, height, pass.Minimum.w);
	return ProfileDetail(profile, density, world, pass.Minimum.w, pass.Minimum.w);
}

// The finished density the march draws at a canonical point: the finest level
// that holds it, blended into the next one out, and the coarse path past the last.
float CloudDensityAt(uint profile, vec3 world) {
	vec2 levels[3];
	uint used = 0u;
	for (; used < 3u; ++used) {
		levels[used] = DetailSample(used, world);
		if (levels[used].y >= 1.0) break;
	}
	float density = used == 3u ? CoarseDensity(profile, world) : levels[used].x;
	for (uint level = min(used, 3u); level > 0u; --level)
		density = mix(density, levels[level - 1u].x, levels[level - 1u].y);
	return density;
}

// The share of a local light that crosses the cloud between a drawn point and
// the lamp, over the part of the way that is inside the layer.
float LocalCloudTransmittance(uint profile, vec3 point, vec3 lamp) {
	const uint LOCAL_SHADOW_STEPS = 4u;
	vec3 offset = lamp - point;
	float span = length(offset);
	if (span < 1e-3) return 1.0;
	vec3 toLamp = offset / span * vec3(1.0, pass.Vertical.x, 1.0);
	vec3 origin = vec3(point.x, point.y * pass.Vertical.x + pass.Vertical.y, point.z);
	float enter;
	float exit;
	if (!Interval(origin, toLamp, span, enter, exit)) return 1.0;
	float stepLength = (exit - enter) / float(LOCAL_SHADOW_STEPS);
	float total = 0.0;
	for (uint index = 0u; index < LOCAL_SHADOW_STEPS; ++index)
		total += CloudDensityAt(profile, origin + toLamp * (enter + (float(index) + 0.5) * stepLength));
	return exp(-pass.ColourExtinction.w * total * stepLength);
}

// What the lights in `reaching` scatter to the eye from one step of the march,
// by the same single and multiple scattering terms the sun uses. `spread` is how far light
// spreads through the cloud.
vec3 LocalCloudLight(uint profile, uint reaching, vec3 ray, float start, float end, float spread) {
	vec3 total = vec3(0.0);
	while (reaching != 0u) {
		int index = findLSB(reaching);
		reaching &= reaching - 1u;
		float at;
		float falloff = MediumLightSegment(index, pass.Eye.xyz, ray, start, end, at);
		if (falloff <= 0.0) continue;
		vec3 point = pass.Eye.xyz + ray * at;
		float visibility = MediumShadowVisibility(index, point);
		if (visibility <= 0.0) continue;
		vec3 lamp = mediumLights.Position[index].xyz;
		float transmittance = LocalCloudTransmittance(profile, point, lamp);
		float cosine = dot(ray, lamp - point) / max(length(lamp - point), 1e-4);
		float phase = mix(CloudPhase(0.6, cosine), CloudPhase(-0.3, cosine), 0.35);
		total += mediumLights.Colour[index].rgb * falloff * visibility *
			(phase * transmittance + 0.25 * sqrt(sqrt(transmittance)) +
				spread * 0.25 * MediumGlow(transmittance, cosine));
	}
	return total;
}

// Radical inverse of `index` in `base`: the Halton sequence.
float Halton(uint index, uint base) {
	float result = 0.0;
	float scale = 1.0;
	while (index > 0u) {
		scale /= float(base);
		result += scale * float(index % base);
		index /= base;
	}
	return result;
}

// Where in its pixel frame `frame`'s ray passes, in pixels from the centre.
// Eight Halton (2, 3) points cover the pixel evenly over eight frames, so the
// temporal pass's running average filters cloud silhouettes the way
// supersampling would. Frame zero is the centre.
vec2 SubpixelOffset(uint frame) {
	if (frame == 0u) return vec2(0.0);
	uint index = frame % 8u + 1u;
	return vec2(Halton(index, 2u), Halton(index, 3u)) - 0.5;
}

void main() {
	effectiveField = WeatherClockField(pass.Field);
	// The `CloudComputeShader` preset; see weather-profile.glsl.
	uint profile = pass.ImageExtent.z;
	profileTexture = pass.Texture;
	profileSeed = pass.LookKeys.x;
	ivec2 pixel = ivec2(gl_GlobalInvocationID.xy);
	// The budgeted corner of the image this pass marches; see WeatherRayExtent.
	ivec2 size = pass.ImageExtent.w != 0u
		? ivec2(pass.ImageExtent.w & 0xffffu, pass.ImageExtent.w >> 16u) : imageSize(outputImage);
	if (any(greaterThanEqual(pixel, size))) return;
	vec2 uv = (vec2(pixel) + 0.5 + SubpixelOffset(pass.Frame.x)) / vec2(size);
	ivec2 fullExtent = all(greaterThan(pass.ImageExtent.xy, uvec2(0)))
		? ivec2(pass.ImageExtent.xy) : textureSize(depthImage, 0);
	ivec2 depthPixel = clamp(ivec2(uv * vec2(fullExtent)), ivec2(0), fullExtent - 1);
	float sceneDepth = texelFetch(depthImage, depthPixel, 0).r;
	vec3 delta = FromEye(uv, sceneDepth);
	float rayLength = length(delta);
	float maximum = NothingDrawn(sceneDepth) ? max(pass.Maximum.w, rayLength) : rayLength;
	vec4 metadata = vec4(NothingDrawn(sceneDepth) ? 1.0 : 0.0, 0.0, min(rayLength, 65504.0), 0.0);
	imageStore(outputImage, pixel, vec4(0.0, 0.0, 0.0, 1.0));
	imageStore(cloudDepthImage, pixel, metadata);
	// A stateful replay awaiting validation publishes a neutral initialized layer.
	if (effectiveField.Phase.z == 0xffffffffu) return;
	if (!(rayLength > 0.0) || !(maximum > 0.0)) return;
	vec3 ray = delta / rayLength;
	// The field is read along the ray mapped to canonical height, so a cloud
	// drawn higher or thicker than its weather layer reads the layer itself.
	// Distances along `canonicalRay` stay in drawn metres.
	vec3 canonicalEye = vec3(pass.Eye.x, pass.Eye.y * pass.Vertical.x + pass.Vertical.y, pass.Eye.z);
	vec3 canonicalRay = ray * vec3(1.0, pass.Vertical.x, 1.0);
	float enter;
	float exit;
	if (!Interval(canonicalEye, canonicalRay, maximum, enter, exit)) return;
	// An oblique capture starts at its arrival aperture, not its virtual eye.
	// Ordinary views use their near plane through this same inverse projection.
	enter = max(enter, max(0.0, dot(FromEye(uv, DEPTH_NEAR), ray)));
	if (!(exit > enter)) return;
	allowedDensityError = max(0.0, uintBitsToFloat(pass.Quality.y)) /
		max(pass.ColourExtinction.w * (exit - enter), .000001);
	uint steps = clamp(pass.Quality.x, 1u, 256u);
	// Samples sit between world-fixed planes across the ray's dominant axis,
	// so moving the camera never slides them through the field: only the
	// plane spacing, a power of two of metres, changes with distance (LOD).
	// The spacing follows a square curve over the ray's span, short beside
	// the eye and long far away, so a camera inside a cloud still samples the
	// fog around it finely. Each step integrates its own length, so the
	// total extinction along the ray is unchanged.
	float span = exit - enter;
	float invSteps = 1.0 / float(steps);
	vec3 axisRay = abs(canonicalRay);
	int axis = axisRay.x >= axisRay.y && axisRay.x >= axisRay.z ? 0 : axisRay.y >= axisRay.z ? 1 : 2;
	float axisDirection = canonicalRay[axis];
	float axisEye = canonicalEye[axis];
	float transmittance = 1.0;
	vec3 scattered = vec3(0.0);
	float weightedDistance = 0.0;
	float opacityWeight = 0.0;
	float cosine = dot(ray, normalize(-pass.Sun.xyz));
	// Two lobes: the forward silver lining, and a weaker back lobe that keeps
	// a sunlit top bright when seen from above with the sun behind the viewer.
	float phase = mix(CloudPhase(0.6, cosine), CloudPhase(-0.3, cosine), 0.35);
	vec3 ambientLight = pass.ColourExtinction.rgb * pass.Ambient.rgb;
	vec3 sunLight = pass.ColourExtinction.rgb * pass.SunColour.rgb * phase;
	// Light scattered many times inside the cloud, which is most of what makes
	// a thick cloud white: roughly a diffuse reflector's share of the sun,
	// reaching deeper than the direct beam does.
	vec3 multipleLight = pass.ColourExtinction.rgb * pass.SunColour.rgb * 0.25;
	float spread = uintBitsToFloat(pass.LookKeys.y);
	// Only the lights that reach this ray inside the layer are looked at per step.
	uint reaching = 0u;
	// The count is read before the loop. llvmpipe crashes when the loop's end reads it with every ray done.
	int lights = min(int(mediumLights.Count.x), MAX_LIGHTS);
	for (int index = 0; index < lights; ++index) {
		float lightEnter = enter;
		float lightExit = exit;
		if (MediumLightInterval(index, pass.Eye.xyz, ray, lightEnter, lightExit)) reaching |= 1u << uint(index);
	}
	float segmentStart = enter;
	for (uint index = 0u; index < steps + 8u && segmentStart < exit; ++index) {
		// The square curve's step length here, rounded up to a power of two
		// along the axis, ends at the next plane of that spacing.
		float fraction = sqrt(max(segmentStart - enter, 0.0) / span);
		float nominal = span * ((fraction + invSteps) * (fraction + invSteps) - fraction * fraction);
		float quantum = exp2(ceil(log2(max(nominal * abs(axisDirection), 1e-3))));
		float axisAt = axisEye + axisDirection * segmentStart;
		// A step ends on its plane only to rounding. The slack stops one that ended
		// just short from aiming at that plane again: those slivers would use up the
		// steps and end the ray inside the cloud.
		float cell = axisAt / quantum;
		float plane = (axisDirection > 0.0 ? floor(cell + 0.01) + 1.0 : ceil(cell - 0.01) - 1.0) * quantum;
		float segmentEnd = min(max((plane - axisEye) / axisDirection, segmentStart + 1e-3), exit);
		float stepLength = segmentEnd - segmentStart;
		float distance = segmentStart + 0.5 * stepLength;
		float stepStart = segmentStart;
		segmentStart = segmentEnd;
		vec3 world = canonicalEye + canonicalRay * distance;
		float density = CloudDensityAt(profile, world);
		if (!(density > 0.0)) continue;
		float height = ProfileHeight(world, pass.Minimum.y, pass.Maximum.y);
		float stepTransmittance = exp(-pass.ColourExtinction.w * density * stepLength);
		float contribution = transmittance * (1.0 - stepTransmittance);
		// The shadow map covers the drawn band, so it is read at the drawn position.
		float sunShadow = WeatherShadowFactor(pass.Eye.xyz + ray * distance);
		vec3 light = ambientLight + sunLight * sunShadow + multipleLight * sqrt(sqrt(sunShadow));
		if (spread > 0.0) {
			// The whole depth of the cloud, however strongly it is told to shade the ground.
			float through = clamp(1.0 - (1.0 - sunShadow) / max(weatherShadow.Controls.x * weatherShadow.Receiver.w, 1e-3), 0.0, 1.0);
			light = mix(light, ambientLight * MediumSky(through) + sunLight * through +
				multipleLight * (0.5 * sqrt(through) + MediumGlow(through, cosine)), spread);
		}
		if (reaching != 0u)
			light += pass.ColourExtinction.rgb * LocalCloudLight(profile, reaching, ray, stepStart, segmentEnd, spread);
		scattered += contribution * light * ProfileLight(profile, height);
		weightedDistance += contribution * distance;
		opacityWeight += contribution;
		transmittance *= stepTransmittance;
		if (transmittance < 0.003 || reconstructions >= RECONSTRUCTION_BUDGET) break;
	}
	if (opacityWeight > .00001) {
		metadata.y = min(weightedDistance / opacityWeight, 65504.0);
		metadata.w = 1.0;
	}
	imageStore(outputImage, pixel, vec4(scattered, transmittance));
	imageStore(cloudDepthImage, pixel, metadata);
}
#endif

#endif
