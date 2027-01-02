// How a plant's impostor shades itself. Comes after `impostor-look.glsl`.
#include "crown-shade.glsl"
#include "highlight.glsl"
#include "surface-planes.glsl"

// The shadow the clumps of a crown throw on what stands behind them. `CrownLight` takes the
// leaves for an even haze, which lights a crown smoothly from its sunny side to its dark one. The
// atlas already holds the crown as the sun sees it, so the view nearest to the way to the sun
// serves as its shadow map: what lies far behind the leaf that view recorded is darker than the
// haze says, and that leaf itself is lighter.
//
// The two even out. In a haze that lets the share `sun` through to a point, the first leaf on the
// way to the sun stands so that `exp(-2 * density * gap)` comes to `sun * (2 - sun)` on average.
//
// @param sun `CrownLight`'s share of the sun.
// @return The share to take in its place.
float CrownShadow(ImpostorHit hit, vec3 scale, float density, vec3 shrink, vec3 toSun, float sun) {
	// A metre toward the sun, squeezed.
	vec3 metre = toSun * shrink / scale;
	float squeezed = length(metre);
	vec3 way = metre / squeezed;
	// One of the three nearest views by the plant's place, as `LookIntoImpostor` does it, so the
	// plants of a wood change theirs one at a time while the sun moves.
	vec2 place = ImpostorTile(way), corner = min(floor(place), vec2(IMPOSTOR_VIEWS - 2.0)), part = place - corner;
	float drawn = fract(dot(inCentre, vec3(0.4377, 0.5698, 0.7549)));
	vec2 tile = drawn < 1.0 - max(part.x, part.y) ? corner
				: drawn < 1.0 - min(part.x, part.y)
					? corner + (part.x > part.y ? vec2(1.0, 0.0) : vec2(0.0, 1.0))
					: corner + 1.0;
	ImpostorView view = ImpostorViewOf(tile, 1.0, way);
	// Two texels at once, or every leaf would throw a shadow of its own that flickers.
	float level = max(hit.Level, 1.0), texel = 2.0 * exp2(level) / IMPOSTOR_TILE;
	vec2 at = ImpostorUv(view, hit.Point, 0.5 * exp2(ceil(level)) / IMPOSTOR_TILE);
	float covered = textureLod(impostorColour, at, level).a;
	if (covered < 0.02) return sun;
	float height = textureLod(impostorSurface, at, level).a / covered * 2.0 - 1.0;
	float gap = max(height - dot(hit.Point, view.Direction) - texel, 0.0) / squeezed;
	float even = 1.0 / (2.0 - sun);
	// With the sun behind the eye one sees the leaves the sun sees, and few of their shadows.
	vec3 toEye = normalize((inEye.xyz - inEye.w * hit.Point) * inHalf);
	even *= mix(1.0, even, 0.6 * smoothstep(0.8, 1.0, dot(toEye, toSun)));
	return mix(sun, exp(-2.0 * density * gap) * even, covered);
}

// @param scale, shift Take a squeezed point into the crown's ball. The second's last is how
//                     fast light fades there, or nought for a plant that shades nothing.
// @return The share of the sun and of the sky the plant leaves for the point.
vec2 ImpostorCrown(ImpostorHit hit, vec3 scale, vec4 shift, vec3 shrink, vec3 toSun) {
	if (shift.w <= 0.0) return vec2(1.0);
	vec2 light = CrownLight(hit.Point * scale + shift.xyz, shrink, toSun, shift.w);
	light.x = CrownShadow(hit, scale, shift.w, shrink, toSun, light.x);
	light.x = min(light.x * ClumpSun(hit.Traits.z), 1.0);
	return mix(vec2(1.0), light, hit.Traits.w);
}

// `LeavesMirror` over the ring of leaves that `SpreadSun` takes them to stand in.
//
// @param seen  The cosine between the mean normal and the way to the eye.
// @param lit   The one between it and the way to the sun.
// @param apart The one between the two ways.
float RingMirror(float seen, float lit, float apart, float together) {
	const int LEAVES = 6;
	float swing = sqrt(max(1.0 - together * together, 0.0)), over = sqrt(max(1.0 - seen * seen, 0.0));
	// The way to the sun across the mean normal: along the way to the eye, and beside it.
	float along = (apart - seen * lit) / max(over, 1e-4);
	float beside = sqrt(max(1.0 - lit * lit - along * along, 0.0)), sum = 0.0;
	for (int leaf = 0; leaf < LEAVES; ++leaf) {
		float turn = (float(leaf) + 0.5) * (6.2831853 / float(LEAVES));
		sum += LeavesMirror(
			together * seen + swing * over * cos(turn), together * lit + swing * (along * cos(turn) + beside * sin(turn))
		);
	}
	return sum / float(LEAVES);
}

// Leaves that face apart shine over a wider angle than each of them does.
// A pixel of leaves keeps its own: how `LeavesMirror` spreads light does not hang on it.
float SpreadRoughness(float rough, float together, float through) {
	return through >= 0.5 / 255.0 ? rough : pow(min(pow(rough, 4.0) + 2.0 * (1.0 - together), 1.0), 0.25);
}

// The share of the sun for a pixel that shows leaves and wood together. The light that is worked
// out later takes the whole pixel for a leaf, and a leaf's mirrored light does not ask which way
// the normal turns, so a trunk would shine on its dark side. This takes that light off the wood.
// It is over one where the mean normal turns from the sun or the eye and some leaves do not: the
// crown's shade leaves room for that, and only the finished share is held to one.
//
// @param colour The pixel's colour.
// @param through How much light passes through the pixel, as `SpreadSun` has it.
// @param roughness How rough a leaf is.
// @param toSun  The way to the sun in the world.
float SunOnLeafShare(ImpostorHit hit, vec3 colour, float through, float roughness, vec3 toSun) {
	// Too little for the surface's eight bits: that is wood, and shines as wood does.
	if (through < 0.5 / 255.0) return 1.0;
	vec3 toEye = normalize(ImpostorTurn(inTurn, (inEye.xyz - inEye.w * hit.Point) * inHalf));
	float fresnel = LeavesFresnel(max(dot(normalize(toEye + toSun), toEye), 0.0), vec3(0.02), roughness).g;
	float seen = dot(hit.Normal, toEye), lit = dot(hit.Normal, toSun);
	float mirrored = fresnel * LeavesMirror(seen, lit);
	float matte = max(lit, 0.0) + SurfaceTransmission(2.0 / 3.0, through, hit.Normal, toEye, toSun);
	matte *= max(ImpostorLight(colour), 1e-3);
	float ring = fresnel * RingMirror(seen, lit, dot(toEye, toSun), hit.Together);
	return (matte + hit.Traits.y * ring) / max(matte + mirrored, 1e-5);
}

// How much of a pixel's light its leaves hold. Leaves are lighter than the wood between them, so
// that is more than the share they cover, and it is what the pixel's colour has to be taken by
// for the light that passes through them. None of it where there is only wood.
float LeafLight(ImpostorHit hit) {
	return min(hit.Traits.x / max(ImpostorLight(hit.Colour), 1e-4), 1.0);
}

// The sun of a pixel that many leaves share, of which only the mean normal is left. Some of them
// face the sun where the mean turns from it, and where it hardly faces the sun they catch far more
// between them than one leaf that faces the mean way. Their normals are taken to stand in a ring
// round the mean, which is how short of one it is.
//
// @param through What passes through one leaf times `LeafLight`.
// @return The sun's share, to be held to one when all shares are multiplied, and how much light
//         passes through the pixel. The second takes what the first cannot hold and what the
//         mean's far side would lose. Lamps only ask whether light passes through at all, which
//         this never changes.
vec2 SpreadSun(ImpostorHit hit, float through, vec3 toSun) {
	float facing = dot(hit.Normal, toSun), lit = max(facing, 0.0), middle = hit.Together * facing;
	float swing = sqrt(max((1.0 - hit.Together * hit.Together) * (1.0 - facing * facing), 0.0));
	float caught = max(middle, 0.0);
	if (swing > abs(middle))
		caught = (middle * acos(-middle / swing) + sqrt(swing * swing - middle * middle)) / 3.14159265;
	// Wood lets nothing through, and its dark side stays dark.
	if (through < 0.5 / 255.0) return vec2(facing > 0.0 ? min(caught / facing, 1.0) : 1.0, through);
	vec3 toEye = normalize(ImpostorTurn(inTurn, (inEye.xyz - inEye.w * hit.Point) * inHalf));
	// What `SurfaceTransmission` gives a leaf that lets everything through, and what the leaves
	// have between them: those turned from the sun show it through them.
	float whole = SurfaceTransmission(2.0 / 3.0, 1.0, hit.Normal, toEye, toSun);
	float wanted = caught + through * (whole + 0.65 * (caught - middle + min(facing, 0.0)));
	through = clamp((wanted - lit) / max(whole, 1e-4), facing > 0.0 ? through : 1.0 / 255.0, 1.0);
	return vec2(wanted / max(lit + through * whole, 1e-4), through);
}
