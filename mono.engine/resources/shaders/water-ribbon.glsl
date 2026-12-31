// The surface of a river between its cross-sections, for the vertices of a flat one and of one round a
// ball.
//
// Before this, include water-common.glsl and declare the blocks `sections` and `body`.
#ifndef WATER_RIBBON_GLSL
#define WATER_RIBBON_GLSL

// Metres a river's mouth is kept over the waves of the water it opens into.
const float MOUTH_CLEARANCE = 0.15;
// Metres a sheet that falls is drawn before the rock.
const float FALL_CLEARANCE = 1.0;
// How far the middle of a falling sheet stands out before its sides: a share of half its width, and metres
// at most.
const float FALL_ROUND = 0.3, FALL_ROUND_MOST = 0.5;
// Metres its sides go apart for each it has fallen, and at most: drops leave it there.
const float FALL_SPREAD = 0.06, FALL_SPREAD_MOST = 0.35;
// Metres before the shore of that water at which it starts.
const float MOUTH_REACH = 3.0;

vec2 CornerOf(int corner) {
	return vec2(corner == 1 || corner == 2 || corner == 4 ? 1.0 : 0.0,
		corner == 2 || corner == 4 || corner == 5 ? 1.0 : 0.0);
}

// What `water-surface.vert` hands over of a river.
struct WaterRibbon {
	vec2 Rest;
	float Surface;
	float Depth;
	float Fade;
	float White;
	float Width;
	vec3 Flow;
	vec3 Normal;
	vec4 Channel;
	// xy of `WaterSection::Carries`, z metres a second in the middle of the stream.
	vec3 Carries;
	// z of it, the same all over a quad: between two falls there is no third.
	float Luck;
};

// Quads along the river between two cross-sections, and across it.
WaterRibbon WaterRibbonAt(int vertex) {
	int alongs = int(body.Row.Rows.y), acrosses = int(body.Row.Rows.z);
	int quad = vertex / 6;
	vec2 corner = CornerOf(vertex % 6);
	int across = quad % acrosses;
	int along = quad / acrosses;
	float share = (float(along % alongs) + corner.y) / float(alongs);
	int first = int(body.Row.Rows.w) + along / alongs;
	WaterSection a = sections.Row[first], b = sections.Row[first + 1];
	float side = (float(across) + corner.x) / float(acrosses) * 2.0 - 1.0;
	vec4 centre = mix(a.Centre, b.Centre, share);
	vec2 right = normalize(mix(a.Right.xy, b.Right.xy, share));
	WaterRibbon ribbon;
	ribbon.Rest = centre.xz + right * side * centre.w;
	ribbon.Width = centre.w * (body.Row.Wind.w > 0.0 ? 2.0 : -2.0);
	ribbon.Depth = mix(a.Right.z, b.Right.z, share) * (1.0 - side * side);
	ribbon.Fade = WaterShoreFade(centre.w * (1.0 - abs(side)), min(body.Row.Extent.z, centre.w));
	vec3 along3 = normalize(mix(a.Along.xyz, b.Along.xyz, share));
	ribbon.Normal = normalize(cross(vec3(right.x, 0.0, right.y), along3));
	ribbon.Flow = along3 * (mix(a.Right.w, b.Right.w, share) * (1.0 - 0.7 * side * side));
	ribbon.White = mix(a.Along.w, b.Along.w, share);
	// Counted from a whole turn, so that a long river keeps its last digits.
	float turned = floor(a.Way.x / CHANNEL_TURN) * CHANNEL_TURN;
	a.Way.x -= turned;
	b.Way.x -= turned;
	vec4 way = mix(a.Way, b.Way, share);
	ribbon.Channel = vec4(way.x, side * centre.w, way.yz);
	ribbon.Carries = vec3(mix(a.Carries.xy, b.Carries.xy, share), mix(a.Right.w, b.Right.w, share));
	ribbon.Luck = a.Carries.z;
	// `ChannelSection::DipAt`. `Depth` stays what came to the lip: the water is thinner
	// there because it runs faster, and as much of it goes over.
	ribbon.Surface = centre.y - way.w * (1.0 - side * side);
	float tilt = 2.0 * way.w * side / centre.w * ribbon.Normal.y;
	ribbon.Normal = normalize(ribbon.Normal - vec3(right.x, 0.0, right.y) * tilt);
	// The sheet is round and no board, and frays the wider the further it falls. A low step hardly has
	// the way to go out and come back to its ledge, and would show a kink.
	float hangs = 1.0 - smoothstep(0.3, 0.7, ribbon.Normal.y);
	float bulge = min(FALL_ROUND * centre.w, FALL_ROUND_MOST) * smoothstep(0.3, 4.0, ribbon.Channel.z) * hangs;
	// What flew out lands there, and the foam it makes goes back to the width of the stream as it is carried off.
	float spread = min(FALL_SPREAD * ribbon.Channel.z, FALL_SPREAD_MOST) * max(hangs, smoothstep(0.1, 0.8, ribbon.Channel.w));
	ribbon.Rest += right * side * spread;
	if (bulge > 0.0) {
		vec2 outward = ribbon.Normal.xz / max(length(ribbon.Normal.xz), 1e-3);
		ribbon.Rest += outward * bulge * (1.0 - side * side);
		ribbon.Normal = normalize(ribbon.Normal + vec3(right.x, 0.0, right.y) * 2.0 * side * bulge / centre.w);
	}
	return ribbon;
}

// Metres toward the eye that its depth is moved. Water that falls runs over the bulges of its rock,
// which would stand out of the thin sheet with a cut edge.
//
// @param rest   The place at rest.
// @param climbs How steeply the way to the eye goes up or down there, as the sine of the angle.
float WaterRibbonNearer(vec3 rest, vec3 normal, float climbs) {
	float nearer = FALL_CLEARANCE * (1.0 - smoothstep(0.35, 0.75, normal.y));
	// The mouth lies over the waves it fades into, or the two would cut through each
	// other. It moves from before the shore, so it is clear of them by the time it is there.
	if (WaterNearJoin(body.Row, rest, MOUTH_REACH) > 0.0) nearer = max(nearer, MOUTH_CLEARANCE / max(climbs, 0.05));
	return nearer;
}

#endif
