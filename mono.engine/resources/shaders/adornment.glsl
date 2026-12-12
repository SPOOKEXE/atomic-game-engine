// The arithmetic that turns one adornment line into a camera-facing quad.
//
// Written in the subset of GLSL that is also C++ over GLM, because
// `render/tests/interface/AdornmentBatch.cpp` compiles this file and checks it.

// How far an adornment is pulled toward the eye before its depth is compared,
// as a fraction of its distance. The pull runs along the view ray, so it moves
// no pixel; it only lets a line lying on a surface win against that surface.
const float ADORNMENT_DEPTH_PULL = 0.001f;

// One corner of a line's quad.
struct AdornmentCorner {
	vec3 World;
	// Signed distance from the line's axis, and where its edge is, in studs.
	// The quad reaches half a pixel past the edge so the edge can fade.
	float Across;
	float HalfWidth;
};

// Places one corner.
//
// `depth` is this end's clip-space w, negative behind the eye, and `pixel` the
// studs one pixel covers at a depth of one. A line is never thinner than one
// pixel, and one aimed straight at the eye collapses to nothing.
AdornmentCorner AdornmentLineCorner(
	vec3 from, vec3 to, float thickness, vec3 eye, float depth, float pixel, float along, float side
) {
	vec3 end = along < 0.5f ? from : to;
	float onePixel = depth * pixel;
	AdornmentCorner corner;
	corner.HalfWidth = (thickness > 0.0f ? max(thickness, onePixel) : onePixel) * 0.5f;
	corner.Across = side * (corner.HalfWidth + onePixel * 0.5f);
	vec3 sideways = cross(to - from, eye - end);
	float reach = length(sideways);
	corner.World = reach > 0.0f ? end + sideways * (corner.Across / reach) : end;
	return corner;
}
