// engine/rain: where the rain reaches, for an authored Surface or Layer.
//
// The renderer draws the scene's depth along the rain's fall over a box round
// the camera (`Workspace.RainExposureExtent`) every few frames; a point under a
// roof sees the roof in that map. The view's rate and direction come from the
// weather at the eye.

#include "rain-common.glsl"

layout(set = 2, binding = 14) uniform sampler2D rainExposureImage;

// The unit direction rain falls along: down, with the wind.
vec3 RainDirection() {
	return lighting.Rain.xyz;
}

// The liquid rate over 10 mm/h; 0 when it is dry.
float RainRate() {
	return lighting.Rain.w;
}

// Whether open sky is above `worldPosition` along the rain, 0 to 1, filtered
// over a few map texels. 1 where no map was drawn.
float RainVisibility(vec3 worldPosition) {
	if (lighting.RainState.z <= 0.0) return 1.0;
	vec3 coordinate = RainMapCoordinate(lighting.RainMapX, lighting.RainMapY, lighting.RainMapZ, worldPosition);
	// Five centimetres, in the map's depth units.
	return RainMapOpen(rainExposureImage, coordinate, lighting.RainState.z, 0.05 * lighting.RainState.w);
}

// 0..1: how much of the rain lands on a surface at `worldPosition` facing
// `normal`, the map's visibility times `max(0, -dot(n, rainDirection))^0.5`.
float RainExposure(vec3 worldPosition, vec3 normal) {
	return RainVisibility(worldPosition + normal * 0.03) * RainFacing(normal, RainDirection());
}

// The film on an exposed surface with no `SurfaceWetness` of its own, stepped
// by the renderer from this world's rain history.
float RainFilm() {
	return lighting.RainState.x;
}

// Standing water on exposed level ground with no `SurfaceWetness`, 0 to 1.
float RainFlood() {
	return lighting.RainState.y;
}

// The four ripple layers at a world position on a level surface, as a world
// normal about the way up there.
vec3 RainRippleNormal(vec3 worldPosition, float time) {
	vec2 level = worldPosition.xz;
	vec3 up = PlaceUp(worldPosition);
	if (PlaceIsRound())
		level = vec2(
			dot(worldPosition, FromLevel(vec3(1.0, 0.0, 0.0), up)), dot(worldPosition, FromLevel(vec3(0.0, 0.0, 1.0), up))
		);
	vec3 ripple = RainRipples(level, RainRate(), time);
	vec3 normal = normalize(vec3(ripple.x, ripple.z, ripple.y));
	return PlaceIsRound() ? FromLevel(normal, up) : normal;
}
