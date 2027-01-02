const float DEPTH_NEAR = 1.0;
const float DEPTH_FAR = 0.0;
bool NothingDrawn(float raw) {
	return raw <= DEPTH_FAR;
}
