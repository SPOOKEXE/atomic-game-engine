// How far a point went on the screen between two clip positions, as a part of the
// image, right and down.
vec2 ScreenMotion(vec4 current, vec4 previous) {
	vec2 now = current.xy / current.w;
	// A point that was behind the eye has no place in the last picture; half an
	// image away reads as off its edge.
	vec2 before = previous.w > 1e-6 ? previous.xy / previous.w : now + 4.0;
	return (now - before) * vec2(0.5, -0.5);
}
