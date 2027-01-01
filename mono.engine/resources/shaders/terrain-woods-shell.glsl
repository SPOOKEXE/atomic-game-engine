// What `terrain-woods.frag` and, in the pictures that have no G-buffer, `terrain-woods-forward.frag` find in
// the shell of crowns.
//
// Include after `terrain-cover.glsl` with TERRAIN_WOODS.
layout(location = 0) in vec3 inNormal;
// On the ground under the shell.
layout(location = 1) in vec3 inPlace;
layout(location = 2) in float inPainted;
layout(location = 3) in float inShore;
layout(location = 4) in float inAbove;

// Of the crown, which is further off than the shell. Told so, the device still tests before it shades.
layout(depth_less) out float gl_FragDepth;

// How fast the normal leans over along the ground under the way, for one metre. Hollows count as level.
float GroundBend(vec3 way, vec3 normal) {
	vec3 along = way - normal * dot(way, normal), x = dFdx(inPlace), y = dFdy(inPlace);
	along /= max(length(along), 1e-4);
	float xx = dot(x, x), xy = dot(x, y), yy = dot(y, y), size = max(xx * yy - xy * xy, 1e-12);
	vec2 steps = vec2(yy * dot(x, along) - xy * dot(y, along), xx * dot(y, along) - xy * dot(x, along)) / size;
	return max(dot(dFdx(inNormal) * steps.x + dFdy(inNormal) * steps.y, along), 0.0);
}

// Triangles tell the round of a hill only roughly. With too much of it crowns sink behind the brow and leave holes in
// the skyline.
const float BEND_SURE = 0.5, BEND_MOST = 0.75;

struct WoodShell {
	vec3 Colour, Normal;
	float Light;
};

// Discards what no crown covers, and writes the depth of the others.
WoodShell WoodShellSeen() {
	TerrainOnBodyOf(inPlace);
	// Where somebody painted or dug is no wood.
	if (inPainted > 0.02 || inShore < 0.0) discard;
	vec3 up = TerrainUp(inPlace), normal = normalize(inNormal);
	float width = sqrt(length(dFdx(inPlace)) * length(dFdy(inPlace))) * terrainColours.Kind.y;
	vec3 seen = WOOD_SIGHT(inPlace) + up * inAbove;
	float away = length(seen);
	vec3 way = seen / away;
	// Trees stand by the slope there is under them, and that is past the brow of a hill for who looks up at it.
	float bend = GroundBend(way, normal), falls = max(-dot(way, normal), 0.05);
	float ahead = min(min(inAbove / falls, falls / max(bend, 1e-5)), 100.0);
	vec3 there = normalize(normal + normalize(way + normal * falls) * (bend * ahead));
	WoodStand wood = WoodAt(inPlace, dot(there, up), width, way, inAbove);
	wood.Height = min(wood.Height, inAbove / WOOD_GIANT);
	float crowned = WoodCrowned(wood, away, -dot(way, up));
	if (wood.Cover * crowned < 0.01 || wood.Height < 1.0) discard;
	CoverOn(CoverTiles(inPlace).First, inPlace);
	float pixel = away / terrainWoods.Eye.x * terrainColours.Kind.y;
	// What a way meets late on a slope lies behind the brow, where the ground is no more what it is here. Far off, crowns
	// of a pixel or two would stand in the sky there.
	float brow = smoothstep(0.15, 0.3, pixel / wood.Height) * smoothstep(0.985, 0.94, dot(normal, up));
	WoodCrown crown = WoodCrownAlong(
		CoverMetres(inPlace), CoverTo(way), CoverTo(normal), min(bend * BEND_SURE, falls * falls / (BEND_MOST * inAbove)), inAbove,
		wood, crowned, pixel, 2.0 * wood.Height / max(brow, 1e-6)
	);
	if (crown.Along < 0.0) discard;
	// Among the last trees where it is. Past them nearer, or the swells of the ground would come before it,
	// which it was not looked for behind. Depth goes by one over the distance.
	float along = mix(crown.Along, min(crown.Along * 0.3, 60.0), smoothstep(0.9, 1.0, away / terrainWoods.Eye.y));
#ifdef TERRAIN_WOODS_WITHIN
	// The near plane of a picture is that of its pane, so its depths have no zero at the end of the way.
	float end = dot(terrainWoods.Deep.xyz, way) * away * gl_FragCoord.w;
	gl_FragDepth = end + (gl_FragCoord.z - end) * away / (away + along);
#else
	gl_FragDepth = gl_FragCoord.z * away / (away + along);
#endif
	vec3 facing = crown.Normal, colour;
	float light;
	WoodCrownLook(crown, wood, CoverMetres(inPlace), CoverTo(way), CoverTo(normal), pixel, facing, colour, light);
	facing = CoverBack(facing);
	return WoodShell(colour * WoodGreens(inPlace, away, width) * WoodFacing(wood, WoodAgainst(way, up)), facing, light);
}
