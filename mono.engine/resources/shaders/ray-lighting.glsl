// Real-time rays from the G-buffer (R08); see RayLighting.hpp. Each traced pixel
// starts at the surface the rasteriser drew there, so what the camera sees has no
// noise of its own, and `path-common.glsl` carries on from it.
//
// One dispatch does one job: the sun's shadow, occlusion, light bounced off the
// surroundings, reflections, or a whole path tracer's light by layer. What comes
// out leaves the surface's own colour out, so the denoiser never blurs a texture.
//
// Glass is the exception. The rasteriser draws it over the finished picture, so that job
// sends rays from the eye and answers for all one sees at the first glass they meet. A flat
// doorway is to it as glass that lets all light by.
//
// Each job is a program of its own, a `ray-lighting-*.comp` that says which with
// `RAY_JOB`. Five of them in one took over twice as long to follow the same paths.

layout(local_size_x = 8, local_size_y = 8) in;

#define RAY_SCENE_COLOUR 0
#define RAY_SCENE_BUFFER 8
#ifdef RAY_CACHED
#define RAY_CACHE 8
#define RAY_CACHE_ACCESS readonly
#endif
#include "path-common.glsl"
#include "environment-brdf.glsl"
#include "camera-rays.glsl"
#include "ray-guide.glsl"
#include "surface-planes.glsl"
#include "plant-shadow.glsl"

layout(set = 0, binding = 3) uniform sampler2D depthImage;
layout(set = 0, binding = 4) uniform sampler2D normalImage;
layout(set = 0, binding = 5) uniform sampler2D materialImage;
layout(set = 0, binding = 6) uniform sampler2D albedoImage;

// rgb light, a how far away it was found: of the sun, off the surroundings and in
// reflections. The jobs of a frame run side by side in one pass, so each has its own.
layout(set = 1, binding = 0, rgba16f) uniform writeonly image2D sunImage;
layout(set = 1, binding = 1, rgba16f) uniform writeonly image2D aroundImage;
layout(set = 1, binding = 2, rgba16f) uniform writeonly image2D mirrorImage;
// What a mirror or glass shows that came by no chance, as the neon behind a pane, which nothing
// averages: how the picture in a moving one moves is not known, so old frames would trail. The
// light on the surfaces seen there is noise, and goes into `mirrorImage` for the denoiser over
// the share of light they give back, or it would blur their colours. The alpha here has that
// share as `PackShare` makes it.
layout(set = 1, binding = 3, rgba32f) uniform writeonly image2D plainImage;
// The guide `ray-guide.glsl` tells of, from the jobs that know what is seen in a surface.
layout(set = 1, binding = 4, rgba16f) uniform writeonly image2D guideImage;
// The last three once more, of the glass the eye sees in front of those surfaces.
layout(set = 1, binding = 5, rgba16f) uniform writeonly image2D glassImage;
layout(set = 1, binding = 6, rgba32f) uniform writeonly image2D glassPlainImage;
layout(set = 1, binding = 7, rgba16f) uniform writeonly image2D glassGuideImage;

// `trace.Size` is the traced image's, `trace.Counts.x` the rays a pixel, and
// `trace.Size.z` the frame.
layout(set = 2, binding = 1) uniform LightingValues {
	uvec4 Job;	  // x bit 1 to end paths at light kept by place, bit 2 to answer for doorways, y the scale, zw the scene's width and height
	vec4 Jitter;  // xy the camera's in scene pixels, z the sky's distance, w a pixel's size at distance one
	vec4 Limits;  // x occlusion's reach, y most light one ray may bring, z most nodes a path may read or 0 for all, w where rays end
	// x roughness past which a reflection is the bounced light, y the depth past which a
	// pixel rests every other frame, or 0 for none, z how far around a depth of w the sun's
	// shadow maps have the plants
	vec4 Surface;
} job;

// What `RAY_JOB` may be.
const uint JOB_SHADOW = 0u, JOB_OCCLUSION = 1u, JOB_BOUNCE = 2u, JOB_REFLECT = 3u, JOB_PATH = 4u, JOB_GLASS = 5u;
const float FAR_AWAY = 65000.0;

// Where a job leaves its answer. Only a path has a second, of its reflections.
void Store(ivec2 pixel, vec4 first, vec4 second) {
	if (RAY_JOB == JOB_SHADOW) imageStore(sunImage, pixel, first);
	else if (RAY_JOB == JOB_REFLECT) imageStore(mirrorImage, pixel, first);
	else imageStore(aroundImage, pixel, first);
	if (RAY_JOB == JOB_PATH) imageStore(mirrorImage, pixel, second);
}

// A ray that ran into something very bright by chance would leave a speck no
// filter can hide, so it brings no more than this.
vec3 Bounded(vec3 light) {
	if (any(isnan(light)) || any(isinf(light))) return vec3(0.0);
	float most = max(light.r, max(light.g, light.b));
	return most > job.Limits.y ? light * (job.Limits.y / most) : light;
}

vec3 Reflectance(Surface surface, float nv) {
	return max(LayerReflectance(surface.Base, sqrt(surface.Alpha), nv), vec3(1e-3));
}

const uint GATHERED = RAY_BOUNCE | RAY_BOUNCE_BLENDED | RAY_BOUNCE_HAZE | RAY_GROUND;

// Whether a surface shows a picture as sharp as the scene itself.
bool Mirrors(Surface surface) {
	return surface.Alpha <= 0.003;
}

#ifdef RAY_SPLIT
// What `Gather` found at a mirror beside the light it returns: the light that came by no
// chance, and the share and the roughness of the surface seen in it.
vec3 mirrorPlain, mirrorShare;
float mirrorRoughness;
bool mirrorByChance;
#endif

// Light on its way off one layer: a ray, and whatever it runs into.
vec3 Gather(Surface surface, vec3 view, bool specular, bool aimed, out float reached) {
	reached = 0.0;
#ifdef RAY_SPLIT
	mirrorPlain = vec3(0.0);
	mirrorShare = vec3(1.0);
	mirrorRoughness = 0.0;
	mirrorByChance = false;
	plainStart = specular && Mirrors(surface);
	bool exact = plainStart;
#else
	const bool exact = false;
#endif
	vec3 direction, carried;
	float likely = -1.0;
	if (exact) {
		direction = reflect(-view, surface.Normal);
		carried = Fresnel(surface, max(dot(surface.Normal, view), 1e-3));
	} else {
		vec2 point = Sample(1u + PAIR_DIRECTION);
		DoorAim aim;
		aim.Share = 0.0;
		if (!specular && doors.Counts.x > 0u) aim = DoorsAround(surface.Position, surface.Normal);
		if (point.x < aim.Share) direction = TowardsDoor(aim, surface.Position, point);
		else {
			point.x = min((point.x - aim.Share) / (1.0 - aim.Share), 0.99999994);
			direction = ScatterLobe(surface, view, specular, point);
		}
		Lobes lobes = EvaluateLobes(surface, view, direction);
		float density = specular ? lobes.SpecularDensity : lobes.DiffuseDensity;
		if (density > 0.0 && aim.Share > 0.0)
			density = density * (1.0 - aim.Share) + DoorDensity(aim, surface.Position, direction);
		if (density <= 0.0) return vec3(0.0);
		carried = (specular ? lobes.Specular : lobes.Diffuse) / density;
		if (aimed) likely = density;
	}
	vec3 origin = Leave(surface, direction);
	// Under water a mirror shows it and what lies past its surface. What lights anything else
	// there is as in air: the rasteriser takes the water from it after.
	uint round_ = WatersRound(surface.Position);
	if (exact) PutInWaters(pathClears, round_);
	else pathPasses = round_;
#ifdef RAY_SPLIT
	// At a mirror also the smaller part of the light at a border of glass, as a path of its own.
	vec3 light = vec3(0.0);
	sideCarried = vec3(0.0);
	for (int way = 0; way < (exact ? 2 : 1); ++way) {
		if (way == 1) {
			if (Luminance(sideCarried) < 1e-3) break;
			origin = sideOrigin;
			direction = sideDirection;
			carried = sideCarried;
			pathClears = sideClears;
		}
		float gone;
		light += Follow(origin, direction, GATHERED, carried, surface.Position, likely, 1u, gone);
		if (!exact) {
			reached = gone;
			break;
		}
		mirrorPlain += plainFound;
		if (way == 0) {
			reached = gone;
			mirrorShare = seenShare;
			mirrorRoughness = seenRoughness;
			mirrorByChance = reachedByChance;
		}
	}
	return light;
#else
	return Follow(origin, direction, GATHERED, carried, surface.Position, likely, 1u, reached);
#endif
}

#ifdef RAY_GLASS
// What is seen at the first glass or flat doorway in front of a drawn surface. The guide has no
// distance where there is none.
void Glass(ivec2 pixel) {
	ivec2 scene = ivec2(job.Job.zw), at = ScenePixel(pixel, int(job.Job.y), scene);
	vec2 screen = (vec2(at) + 0.5 - job.Jitter.xy) / vec2(scene) * 2.0 - 1.0;
	vec3 across = CameraAcross(trace.Right, trace.Up, screen), along = CameraAlong(trace.Eye, trace.Forward, across);
	float stretch = length(along), depth = texelFetch(depthImage, at, 0).r;
	vec3 origin = CameraStart(trace.Eye, across), direction = along / stretch, view = -direction;
	float farthest = depth < job.Jitter.z ? depth * stretch : 1e30, nearest = 0.0;
	if (job.Limits.w > 0.0) farthest = min(farthest, job.Limits.w * stretch);

	imageStore(glassGuideImage, pixel, vec4(0.0));
	imageStore(glassPlainImage, pixel, vec4(0.0));
	imageStore(glassImage, pixel, vec4(0.0));
	int door = -1;
	float mouth = (job.Job.x & 4u) != 0u ? DoorBorder(origin, direction, 0.0, -1, door) : 1e30;
	// A ball is drawn with the bend of its own, and another world by its picture.
	bool doorway = mouth < farthest && !LeavesWorld(door) && int(doors.Mouths[door].Shape.x) != DOOR_SPHERE;
	if (doorway) farthest = mouth;
	SceneHit hit;
	Surface surface;
	// `began` says that the eye is in the glass, whose far side it looks at from within.
	bool found = false, began = false;
	for (int pass = 0; pass < MOST_PASSES && !found; ++pass) {
		if (!TraceScene(origin, direction, nearest, farthest, RAY_CAMERA_BLENDED, false, hit)) break;
		surface = SurfaceAt(hit, origin, direction);
		bool within = (surface.Flags & (RAY_SOLID | RAY_LEAVING)) == (RAY_SOLID | RAY_LEAVING);
		began = within && pass == 0 && InBoxOf(hit.Instance, origin);
		found = surface.Passing > 0.0 && surface.Opacity > 0.0 && (began || !within);
		nearest = hit.Distance * 1.00001 + 1e-5;
	}
	doorway = doorway && !found;
	if (!found && !doorway) return;
	if (doorway) {
		// The one way there is starts at the eye and goes through by itself.
		began = true;
		surface.Position = origin;
		surface.Normal = vec3(doors.Mouths[door].Out[0].z, doors.Mouths[door].Out[1].z, doors.Mouths[door].Out[2].z);
		if (dot(surface.Normal, direction) > 0.0) surface.Normal = -surface.Normal;
		surface.Facing = surface.Normal;
		surface.Alpha = surface.Passing = 0.0;
		surface.Opacity = surface.Index = 1.0;
		surface.Flags = 0u;
		hit.Distance = mouth;
	}

	pixelSeed = Hash(Hash(Hash(trace.Size.w, uint(pixel.x)), uint(pixel.y)), RAY_JOB);
	uint count = max(trace.Counts.x, 1u);
	bool solid = (surface.Flags & RAY_SOLID) != 0u;
	Clears start = NO_CLEARS;
	float drawn = 0.0;
	if (doorway) PutInWaters(start, WatersRound(origin));
	else if (began) PutIn(start, surface, hit.Instance);
	else if (waters.Counts.x > 0u) {
		uint round_ = WatersRound(Leave(surface, view));
		PutInWaters(start, round_);
		// The rasteriser lays the water an eye is in over all it looks at, glass too: as far as
		// the drawn surface behind it, or as the water goes on that line.
		if (trace.Eye.w > 0.5) round_ &= WatersRound(trace.Eye.xyz);
		if (round_ != 0u) {
			drawn = farthest;
			if (direction.y > 1e-4) drawn = min(drawn, (waters.Bodies[findLSB(round_)].Place.y - origin.y) / direction.y);
			drawn = max(drawn - hit.Distance, 0.0);
		}
	}
	float slower = surface.Index / ClearIndex(start);
	float passing = surface.Passing;
	// What does not go through is a body under the same skin, whose light the skin already took from.
	Surface body = surface;
	body.Passing = 0.0;
	vec3 sum = vec3(0.0), plains = vec3(0.0);
	vec3 shares = vec3(0.0);
	float distances = 0.0, rough = 0.0;
	bool chance = false;
	for (uint ray = 0u; ray < count; ++ray) {
		sampleIndex = trace.Size.z * count + ray;
		raySteps = 0u;
		raySpent = false;
		emittersWeighed = EMITTERS_WEIGHED;
		pathEye = trace.Eye.xyz;
		hazeSeen = vec3(0.0);
		float reached = 0.0;
		// Where the surface is not there, straight on is the one way.
		bool missing = began || (surface.Opacity < 1.0 && Sample(1u + PAIR_PASS).x >= surface.Opacity);
		vec3 normal = surface.Alpha > 0.003 ? VisibleNormal(surface, view, Sample(1u + PAIR_DIRECTION)) : surface.Normal;
		float reflects = DielectricFresnel(clamp(dot(view, normal), 0.0, 1.0), slower) * surface.Grazing;
		// A sheet has a second side, which reflects some of what the first let by.
		if (!solid) reflects = 2.0 * reflects / (1.0 + reflects);
		vec3 off = Reflected(surface, direction, normal);
		// The sun and the lamps shine on the body as well as on its skin.
		vec3 light = vec3(0.0), plain = vec3(0.0);
		if (!missing) {
			aimPasses = drawn > 0.0 ? ~0u : 0u;
			Lobes aimed = DirectLobes(body, view, 1u, AIM_SUN | AIM_LOCAL, true);
			light = aimed.Specular + (1.0 - passing) * aimed.Diffuse;
			plain = surface.Emission;
		}
		vec3 share = vec3(1.0);
		float seen = 0.0;
		sideCarried = vec3(0.0);
		// All the ways light comes from are followed, as a choice between them would be noise
		// right where the picture is sharpest: off the skin, through it, off the body, and last
		// the smaller part at a border one of these came to. In a loop, since a program that has
		// `Follow` in it more than once is much slower.
		for (int way = 0; way < (missing && !began ? 1 : 4); ++way) {
			if (began && way != 0 && way != 3) continue;
			vec3 goes = off, carried = vec3(reflects);
			if (way == 3) {
				goes = sideDirection;
				carried = sideCarried;
			} else if (missing) {
				goes = direction;
				carried = vec3(1.0);
			} else if (way == 1) {
				goes = solid ? Refracted(surface, direction, normal, slower)
							 : normalize(off - 2.0 * dot(off, surface.Normal) * surface.Normal);
				if (dot(goes, surface.Facing) >= 0.0) goes = direction;
				carried = (solid ? vec3(1.0) : surface.Albedo) * (passing * (1.0 - reflects));
			} else if (way == 2) {
				goes = ScatterLobe(body, view, false, Sample(1u + PAIR_POINT));
				carried = body.Albedo * ((1.0 - passing) * (1.0 - reflects));
			}
			if (Luminance(carried) < 1e-3) continue;
			pathClears = way == 3 ? sideClears : start;
			pathDrawn = drawn;
			if (way == 1 && solid && pathClears.Deep < MOST_CLEARS) PutIn(pathClears, surface, hit.Instance);
			plainStart = (began || !missing) && way != 2 && surface.Alpha <= 0.003 && surface.Opacity >= 1.0;
			float gone;
			vec3 from = way == 3 ? sideOrigin : began ? origin : Leave(surface, goes);
			light += Follow(from, goes, GATHERED, carried, surface.Position, -1.0, 1u, gone);
			plain += plainFound;
			if (doorway && way == 0) chance = chance || reachedByChance;
			if (missing && !began) reached = gone;
			else if (way == (began || reflects >= 0.5 ? 0 : 1)) reached = gone, share = seenShare, seen = seenRoughness;
		}
		sum += Bounded(light);
		plains += Bounded(plain);
		distances += min(reached, FAR_AWAY);
		shares += share;
		rough += seen;
	}
	sum /= float(count);
	float share = PackShare(shares / float(count));
	rough = max(sqrt(surface.Alpha), rough / float(count));
	if (doorway) rough += SEEN_IN_MIRROR + (chance ? SEEN_BY_CHANCE : 0.0);
	imageStore(
		glassGuideImage, pixel,
		vec4(FoldNormal(surface.Normal), rough, min(hit.Distance / stretch, 65000.0))
	);
	imageStore(glassPlainImage, pixel, vec4(plains / float(count), share));
	imageStore(glassImage, pixel, vec4(sum / UnpackShare(share), distances / float(count)));
}
#endif

void main() {
	ivec2 pixel = ivec2(gl_GlobalInvocationID.xy);
	// Never so. Metal numbers a program's images in a row, those it names alone, so every
	// job names all of them to find its own at the number the pass has it under.
	if ((job.Job.x & 1u) != 0u) {
		imageStore(sunImage, pixel, vec4(0.0));
		imageStore(aroundImage, pixel, vec4(0.0));
		imageStore(mirrorImage, pixel, vec4(0.0));
		imageStore(plainImage, pixel, vec4(0.0));
		imageStore(guideImage, pixel, vec4(0.0));
		imageStore(glassImage, pixel, vec4(0.0));
		imageStore(glassPlainImage, pixel, vec4(0.0));
		imageStore(glassGuideImage, pixel, vec4(0.0));
		return;
	}
	if (any(greaterThanEqual(pixel, ivec2(trace.Size.xy)))) return;
#ifdef RAY_CACHED
	cacheAsked = (job.Job.x & 2u) != 0u;
#endif
#ifdef RAY_GLASS
	Glass(pixel);
	return;
#endif
	ivec2 scene = ivec2(job.Job.zw), at = ScenePixel(pixel, int(job.Job.y), scene);
	float depth = texelFetch(depthImage, at, 0).r;
	vec4 packed_ = texelFetch(normalImage, at, 0);
	bool shaped = depth < job.Jitter.z && packed_.a >= 0.5, drawn = shaped && (job.Limits.w <= 0.0 || depth < job.Limits.w);
	vec4 material = texelFetch(materialImage, at, 0);
	vec3 normal = normalize(packed_.xyz * 2.0 - 1.0);
#ifdef RAY_SPLIT
	vec4 guide = shaped ? vec4(FoldNormal(normal), material.r, min(depth, 65000.0)) : vec4(0.0);
	imageStore(guideImage, pixel, guide);
	imageStore(plainImage, pixel, vec4(vec3(0.0), PackShare(vec3(1.0))));
#endif
	if (!drawn) {
		Store(pixel, vec4(0.0), vec4(0.0));
		return;
	}

	// Far off, a pixel sends its rays every other frame, and its neighbours in between.
	// Not on a smooth surface, whose picture moves by itself.
	bool rests = ((pixel.x + pixel.y + int(trace.Size.z)) & 1) != 0;
	if (rests && job.Surface.y > 0.0 && depth > job.Surface.y && material.r > 0.3) {
		Store(pixel, vec4(0.0, 0.0, 0.0, NO_RAY), vec4(0.0, 0.0, 0.0, NO_RAY));
		return;
	}
	// A surface this rough shows its bounced light in place of a reflection.
	if (RAY_JOB == JOB_REFLECT && material.r >= job.Surface.x) {
		Store(pixel, vec4(0.0, 0.0, 0.0, NO_RAY), vec4(0.0, 0.0, 0.0, NO_RAY));
		return;
	}
	material.g = SurfaceMetalness(packed_.a, material.g);
	material.a = SurfaceSpecular(packed_.a, material.a);
	// Metal has no use for its bounced light, but a thin thing beside it that no traced
	// pixel met borrows it.
	if (RAY_JOB == JOB_BOUNCE) material.g = 0.0;
	vec3 albedo = texelFetch(albedoImage, at, 0).rgb;
	vec2 screen = (vec2(at) + 0.5 - job.Jitter.xy) / vec2(scene) * 2.0 - 1.0;
	vec3 across = CameraAcross(trace.Right, trace.Up, screen), along = CameraAlong(trace.Eye, trace.Forward, across);
	vec3 view = -normalize(along);
	// The sun shines through a leaf from its far side, so its shadow is asked there.
	if (RAY_JOB == JOB_SHADOW && SurfaceLetsThrough(packed_.a) && dot(normal, trace.ToSun.xyz) < 0.0) normal = -normal;
	// The rasteriser may have drawn a coarser level than the rays meet, which is
	// off by about a pixel, so a ray starts a pixel's size above.
	vec3 position = OutOfGround(CameraStart(trace.Eye, across) + along * depth, normal) +
		normal * (CameraSpread(trace.Eye, depth) * job.Jitter.w);
	Surface surface = DrawnSurface(position, normal, view, albedo, material);
	float roughness = clamp(material.r, 0.045, 1.0);

	pixelSeed = Hash(Hash(Hash(trace.Size.w, uint(pixel.x)), uint(pixel.y)), RAY_JOB);
	float nv = max(dot(surface.Normal, view), 1e-3);
	vec3 first = vec3(0.0), second = vec3(0.0);
	float firstReached = 0.0, secondReached = 0.0;
	uint shone = 0u, shaded = 0u;
	if (job.Limits.z > 0.0) rayStepsMost = uint(job.Limits.z);
	uint count = max(trace.Counts.x, 1u);
	// The rasteriser lays the water round a drawn surface over it.
	uint drawnWater = waters.Counts.x > 0u ? WatersRound(surface.Position) : 0u;
	bool leaf = SurfaceLetsThrough(packed_.a);
	bool shadows = RAY_JOB == JOB_SHADOW;
#ifdef RAY_SPLIT
	bool exact = Mirrors(surface);
	vec3 plain = vec3(0.0), share = vec3(0.0);
	float shown = 0.0;
	bool chance = false;
#else
	const bool exact = false;
#endif
	float mapped = shadows ? PlantsMapped(across * CameraSpread(trace.Eye, depth), depth, job.Surface.zw) : 0.0;
	for (uint ray = 0u; ray < count; ++ray) {
		sampleIndex = trace.Size.z * count + ray;
		float reached = 0.0;
		raySteps = 0u;
		raySpent = false;
		emittersWeighed = EMITTERS_WEIGHED;
		pathEye = trace.Eye.xyz;
		aimPasses = drawnWater;
		// Set again for every ray, as a path changes it on its way.
		hazeSeen = leaf ? view : vec3(0.0);
		if (shadows) {
			vec3 direction = TowardsSun(Sample(1u + PAIR_SUN));
			if (dot(surface.Normal, direction) <= 0.0) continue;
			passesPlants = Sample(1u + PAIR_PASS).x < mapped;
			if (trace.Values.w > 0.5) {
				first += 1.0;
				continue;
			}
			first += Reach(surface, direction, 1e30, reached);
			if (reached >= 0.0) firstReached += min(reached, FAR_AWAY), ++shaded;
		} else if (RAY_JOB == JOB_OCCLUSION) {
			vec3 direction = ScatterLobe(surface, view, false, Sample(1u + PAIR_DIRECTION));
			SceneHit hit;
			bool met = TraceScene(Leave(surface, direction), direction, 0.0, job.Limits.x, RAY_BOUNCE | RAY_GROUND, false, hit);
			// Fades out at its reach, where a hard end would draw a line.
			float share = met ? hit.Distance / job.Limits.x : 1.0;
			first += vec3(share * share);
			firstReached += met ? hit.Distance : job.Limits.x;
		} else if (RAY_JOB == JOB_BOUNCE) {
			Lobes aimed = DirectLobes(surface, view, 1u, AIM_EMITTER | AIM_SKY, true);
			first += Bounded(aimed.Diffuse + Gather(surface, view, false, true, reached));
			if (reached < 0.0) {
				// The way it went is not known, and to count it as dark or bright would show.
				// The frames before and the pixels around answer for it.
				Store(pixel, vec4(0.0, 0.0, 0.0, NO_RAY), vec4(0.0, 0.0, 0.0, NO_RAY));
				return;
			}
			firstReached += min(reached, FAR_AWAY);
		} else if (RAY_JOB == JOB_REFLECT) {
			// A near mirror finds its lights by itself, better than aiming does.
			bool aims = roughness > 0.2;
			vec3 light = aims ? DirectLobes(surface, view, 1u, AIM_EMITTER | AIM_SKY, true).Specular : vec3(0.0);
			if (roughness < job.Surface.x) light += Gather(surface, view, true, aims, reached);
			first += Bounded(light / Reflectance(surface, nv));
			firstReached += min(reached, FAR_AWAY);
#ifdef RAY_SPLIT
			plain += Bounded(mirrorPlain / Reflectance(surface, nv));
			share += mirrorShare;
			shown += mirrorRoughness;
			chance = chance || mirrorByChance;
#endif
		} else {
			// The sun has a shadow of its own, whose edge the noise of the rest would
			// have the filter wash out.
			Lobes aimed = DirectLobes(surface, view, 1u, AIM_ALL & ~AIM_SUN, true);
			// One path a ray, off the layer that matters more. A smooth surface's own
			// gets enough of them to show a clean picture.
			float specular = material.g < 0.99 ? SpecularChance(surface, nv) : 1.0;
			specular = max(specular, 0.5 * (1.0 - smoothstep(0.2, 0.5, roughness)));
			// What a mirror shows has no noise only when both layers are followed.
			bool both = exact && specular < 1.0;
			bool shines = both || Sample(1u + PAIR_LOBE).x < specular;
			vec3 around = aimed.Diffuse, mirrored = aimed.Specular;
			for (int layer = 0; layer < (both ? 2 : 1); ++layer) {
				if (layer == 1) shines = false;
				vec3 light = Gather(surface, view, shines, true, reached) / (both ? 1.0 : shines ? specular : 1.0 - specular);
				reached = min(reached, FAR_AWAY);
				if (shines) {
					mirrored += light;
					secondReached += reached;
					++shone;
#ifdef RAY_SPLIT
					plain += Bounded(mirrorPlain / Reflectance(surface, nv));
					share += mirrorShare;
					shown += mirrorRoughness;
					chance = chance || mirrorByChance;
#endif
				} else {
					around += light;
					firstReached += reached;
				}
			}
			first += Bounded(around);
			second += Bounded(mirrored / Reflectance(surface, nv));
		}
	}
	// Below zero where no ray went, or nothing stood in its way, so nothing is known
	// of how far.
	if (shadows) firstReached = shaded > 0u ? firstReached / float(shaded) * float(count) : -float(count);
	secondReached = shone > 0u ? secondReached / float(shone) : -1.0;
#ifdef RAY_SPLIT
	if (exact) {
		float packs = PackShare(share / float(count));
		if (RAY_JOB == JOB_REFLECT) first /= UnpackShare(packs);
		else second /= UnpackShare(packs);
		guide.z = SEEN_IN_MIRROR + shown / float(count) + (chance ? SEEN_BY_CHANCE : 0.0);
		imageStore(guideImage, pixel, guide);
		imageStore(plainImage, pixel, vec4(plain / float(count), packs));
	}
#endif
	Store(pixel, vec4(first, firstReached) / float(count), vec4(second / float(count), secondReached));
}
