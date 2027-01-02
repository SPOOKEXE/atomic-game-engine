// `sky.glsl` in a world with round bodies.

// The air takes the stars at the horizon, and the ground hides them.
#define STAR_LEVEL(direction) 1.0
#include "sky.glsl"
#include "planet-air.glsl"

// The sky a pixel sees. `space` is the picture of what lies past the air.
vec3 PlanetSkyColour(sampler2D space, vec2 uv) {
	vec3 way = ViewDirection(uv);
	float pixelAngle = max(length(ViewDirection(uv + vec2(1.0 / max(pass.Target.x, 1.0), 0.0)) - way), 1e-6);
	AirBetween air = AirBeforeEye(way);
	vec3 light = air.Light * AIR_LIGHT.rgb;
	if (air.Lands) return light + air.Through * BareGround(way, air.Ground) * AIR_LIGHT.rgb;

	vec3 past = texture(space, SkyUv(way)).rgb * AIR_GROUND.w;
	if (pass.AuroraFoot.w > 0.0 && PLACE_EYE.w < AIR_GAS.w)
		// Its curtains hang over level ground: the way as a stander sees it, by the shortest turn of up.
		past += Aurora(
			AsSeenLevel(way, PLACE_BODY.xyz),
			pass.AuroraFoot,
			pass.AuroraCrown,
			pass.AuroraMotion.x,
			pass.AuroraMotion.y,
			uv * pass.Target.xy
		);
	// Day is as bright here as a wall in the sun, and an eye that sees that sees no star. The first
	// come out when the sun is some degrees down.
	float dark = 1.0 - smoothstep(0.002, 0.012, max(light.r, max(light.g, light.b)));
	// Nor does one that hangs over a wide sunlit planet, though its sky is black there. Over a rock without
	// air they stay, as everybody draws them.
	if (AirIsThere()) {
		float lit = smoothstep(-0.1, 0.25, dot(PLACE_BODY.xyz, AIR_SUN.xyz));
		float wide = PLACE_BODY.w / (PLACE_BODY.w + max(PLACE_EYE.w, 0.0));
		dark *= 1.0 - 0.95 * lit * smoothstep(0.2, 0.9, wide * wide);
	}
	if (pass.StarMotion.w > 0.5 && dark > 0.0) past += dark * Stars(way, past, pixelAngle);
	return light + past * air.Through + SunDisc(way, pixelAngle, air.Through) * AIR_LIGHT.rgb;
}
