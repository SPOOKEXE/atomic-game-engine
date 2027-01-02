// The rays through a picture, from the four vectors `DescribeTrace` makes of a camera.
//
// `eye.w` is one where the rays start at the eye and part, and zero where they are
// parallel: a pixel's place in the picture then moves where its ray starts and not
// where it goes. What a pixel shows at a depth along the camera's axis is at
// `CameraStart(eye, across) + CameraAlong(eye, forward, across) * depth`.

// @param screen The pixel, -1 to 1 from the left and from the top.
vec3 CameraAcross(vec4 right, vec4 up, vec2 screen) {
	return right.xyz * screen.x - up.xyz * screen.y;
}

vec3 CameraStart(vec4 eye, vec3 across) {
	return eye.xyz + across * (1.0 - eye.w);
}

// Not of unit length: a depth of one further along.
vec3 CameraAlong(vec4 eye, vec4 forward, vec3 across) {
	return forward.xyz + across * eye.w;
}

// How much larger than at a depth of one the picture is at another.
float CameraSpread(vec4 eye, float depth) {
	return mix(1.0, depth, eye.w);
}

// How far apart two depths may be and still be one surface: a share of the depth. A
// camera with parallel rays may stand anywhere, so there it is a share of the distance a
// lens of 70 degrees shows as much from, or what a stored depth is rounded by.
float CameraSlack(vec4 eye, vec4 up, float depth, float share) {
	return eye.w > 0.5 ? share * depth : max(share * 1.428 * length(up.xyz), 0.001 * depth);
}
