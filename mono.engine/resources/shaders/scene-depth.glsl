#ifndef SCENE_DEPTH_GLSL
#define SCENE_DEPTH_GLSL
// Which way the depth of a scene runs. `SceneDepth.hpp` tells the pipelines the same, and the two
// change together. Shadow maps, the rain map and the images an impostor is made of have a direction
// of their own and do not use this.

// What a point on the near and on the far plane is stored as. A float is finest next to nought and
// the picture of a lens is most crowded next to the far plane, so the two meet there.
const float DEPTH_NEAR = 1.0;
const float DEPTH_FAR = 0.0;

// Whether nothing was drawn at a stored depth, so the sky is seen there. Only the value the
// depth is cleared to says so: ground tens of kilometres off is stored just short of it.
bool NothingDrawn(float raw) {
	return raw <= DEPTH_FAR;
}

// Whether stored depth `a` is nearer the eye than `b`.
bool Nearer(float a, float b) {
	return a > b;
}

float NearerOf(float a, float b) {
	return max(a, b);
}

float FartherOf(float a, float b) {
	return min(a, b);
}

// A stored depth for a channel that keeps the least of what is written: the nearer, the lesser, and
// nought where nothing is.
float LesserNearer(float raw) {
	return -raw;
}

// And back.
float FromLesserNearer(float kept) {
	return -kept;
}

// A stored depth a five-thousandth of its distance nearer the eye, for a surface that is drawn again
// over itself.
float PulledNearer(float raw) {
	return raw * 1.0002;
}

// The first depth behind `raw` that its format can hold.
//
// @param quantum One step of a format with even steps.
// @param floating Whether the format is a 32-bit float, whose steps are not even.
float NextFarther(float raw, float quantum, bool floating) {
	return floating ? uintBitsToFloat(floatBitsToUint(raw) - 1u) : raw - quantum;
}

// A stored depth as 0 at the near plane and 1 at the far one, which is what a game's own shaders
// were promised whichever way the scene's runs.
float DepthFromNear(float raw) {
	return 1.0 - raw;
}

// A stored depth as a grey to look at: black at the near plane, white at the far one, and as much
// lighter for each doubling of the distance.
//
// @param nearShare The near plane's distance over the far one's, or less than nought for parallel
//                  rays, whose grey is even in metres.
float DepthGrey(float raw, float nearShare) {
	if (nearShare < 0.0) return DepthFromNear(raw);
	float nearOverDistance = mix(nearShare, 1.0, raw);
	return log(nearOverDistance) / log(nearShare);
}
#endif
