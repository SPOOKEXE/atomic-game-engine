#include <engine/imagegraph/Channels.hpp>
#include <engine/imagegraph/Document.hpp>
#include <engine/imagegraph/Histogram.hpp>
#include <engine/imagegraph/Kernels.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <numbers>
#include <set>

TEST_SUITE_ID("engine.imagegraph.surface")
TEST_DEPENDS("engine.imagegraph.nodes")

using namespace engine::imagegraph;

namespace {
	using Point = std::array<float, 3>;
	using Rgba = std::array<int, 4>;

	Image Bake(const Document &document, const MeshAttributeData &mesh = {}, const Image *picture = nullptr) {
		Plan plan;
		Diagnostic diagnostic;
		const bool compiled = Compile(document, plan, diagnostic);
		INFO(diagnostic.Node << ": " << diagnostic.Message);
		REQUIRE(compiled);
		const Resolvers resolvers{
			[&](const Source &, Image &out, std::string &) {
				if (picture == nullptr) return false;
				out = *picture;
				return true;
			},
			[&](const MeshAttribute &, MeshAttributeData &out, std::string &) {
				out = mesh;
				return true;
			}
		};
		Image image;
		const bool ran = EvaluateWith(document, plan, {}, resolvers, image, diagnostic);
		INFO(diagnostic.Node << ": " << diagnostic.Message);
		REQUIRE(ran);
		return image;
	}
	Rgba At(const Image &image, uint32_t x, uint32_t y) {
		Rgba pixel{};
		for (size_t channel = 0; channel < 4; ++channel)
			pixel[channel] = std::to_integer<int>(image.Pixels[(size_t(y) * image.Width + x) * 4 + channel]);
		return pixel;
	}
	bool Near(const Rgba &a, const Rgba &b, int tolerance = 1) {
		for (size_t channel = 0; channel < 4; ++channel)
			if (std::abs(a[channel] - b[channel]) > tolerance) return false;
		return true;
	}
	Document One(MeshMap node) {
		Document document;
		document.Storage = Precision::Wide;
		document.Nodes = {{"map", node, {}, {}}};
		document.Outputs = {{"main", "map"}};
		return document;
	}
	// A quad from corner `a` along `u` and `v`, facing u x v, over a UV rectangle whose
	// first row is the `v` = 0 edge.
	void AddQuad(MeshAttributeData &mesh, Point a, Point u, Point v, std::array<float, 4> uv) {
		const auto base = uint32_t(mesh.Positions.size());
		const Point normal{u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0]};
		const float length = std::sqrt(normal[0] * normal[0] + normal[1] * normal[1] + normal[2] * normal[2]);
		for (uint32_t corner = 0; corner < 4; ++corner) {
			const float s = corner == 1 || corner == 2 ? 1.0f : 0.0f, t = corner >= 2 ? 1.0f : 0.0f;
			mesh.Positions.push_back(
				{a[0] + s * u[0] + t * v[0], a[1] + s * u[1] + t * v[1], a[2] + s * u[2] + t * v[2]}
			);
			mesh.Normals.push_back({normal[0] / length, normal[1] / length, normal[2] / length});
			mesh.UVs.push_back({uv[0] + s * (uv[2] - uv[0]), uv[1] + t * (uv[3] - uv[1])});
		}
		for (const uint32_t index : {0u, 1u, 2u, 0u, 2u, 3u})
			mesh.Indices.push_back(base + index);
	}
	// A cube of half size `h` at `c`, its faces +X -X +Y -Y +Z -Z in a 3 by 2 atlas inside
	// `uv`, each running with the picture seen from outside.
	void AddCube(MeshAttributeData &mesh, Point c, float h, std::array<float, 4> uv = {0, 0, 1, 1}) {
		struct Face {
			Point Corner, Across, Down;
		};
		const std::array<Face, 6> faces{{
			{{h, h, h}, {0, 0, -1}, {0, -1, 0}},
			{{-h, h, -h}, {0, 0, 1}, {0, -1, 0}},
			{{-h, h, -h}, {1, 0, 0}, {0, 0, 1}},
			{{-h, -h, h}, {1, 0, 0}, {0, 0, -1}},
			{{-h, h, h}, {1, 0, 0}, {0, -1, 0}},
			{{h, h, -h}, {-1, 0, 0}, {0, -1, 0}},
		}};
		for (size_t face = 0; face < faces.size(); ++face) {
			const float w = (uv[2] - uv[0]) / 3, d = (uv[3] - uv[1]) / 2;
			const float left = uv[0] + w * float(face % 3), top = uv[1] + d * float(face / 3);
			const auto scale = [&](Point p) { return Point{p[0] * 2 * h, p[1] * 2 * h, p[2] * 2 * h}; };
			const auto &[corner, across, down] = faces[face];
			// Wound so the normal points out: across then up from the bottom edge.
			const Point below{
				c[0] + corner[0] + down[0] * 2 * h,
				c[1] + corner[1] + down[1] * 2 * h,
				c[2] + corner[2] + down[2] * 2 * h
			};
			AddQuad(
				mesh,
				below,
				scale(across),
				scale({-down[0], -down[1], -down[2]}),
				{left + w * 0.1f, top + d * 0.9f, left + w * 0.9f, top + d * 0.1f}
			);
		}
	}
	// Centre of a cube face's atlas cell in an image of `size` pixels a side.
	std::array<uint32_t, 2> FaceCentre(size_t face, uint32_t size) {
		return {uint32_t((float(face % 3) + 0.5f) / 3 * size), uint32_t((float(face / 3) + 0.5f) / 2 * size)};
	}
	// A latitude and longitude sphere; UVs cover the tile.
	MeshAttributeData Ball(float radius, uint32_t rings = 24) {
		MeshAttributeData mesh;
		for (uint32_t ring = 0; ring <= rings; ++ring)
			for (uint32_t step = 0; step <= rings * 2; ++step) {
				const double down = std::numbers::pi * ring / rings;
				const double round = std::numbers::pi * step / rings;
				const Point unit{
					float(std::sin(down) * std::sin(round)),
					float(std::cos(down)),
					float(std::sin(down) * std::cos(round))
				};
				mesh.Positions.push_back({unit[0] * radius, unit[1] * radius, unit[2] * radius});
				mesh.UVs.push_back({float(step) / float(rings * 2), float(ring) / float(rings)});
			}
		const uint32_t row = rings * 2 + 1;
		for (uint32_t ring = 0; ring < rings; ++ring)
			for (uint32_t step = 0; step < rings * 2; ++step) {
				const uint32_t a = ring * row + step;
				for (const uint32_t index : {a, a + row, a + row + 1, a, a + row + 1, a + 1})
					mesh.Indices.push_back(index);
			}
		return mesh;
	}
	// Red, green, blue and yellow quarters: top left, top right, bottom left, bottom right.
	Image Quarters(uint32_t size = 16) {
		Image image{size, size, {}};
		for (uint32_t y = 0; y < size; ++y)
			for (uint32_t x = 0; x < size; ++x) {
				const bool right = x >= size / 2, below = y >= size / 2;
				const std::array<uint8_t, 4> colour{
					uint8_t(right == below ? 255 : 0),
					uint8_t(right ? 255 : 0),
					uint8_t(below && !right ? 255 : 0),
					255
				};
				for (const uint8_t channel : colour)
					image.Pixels.push_back(std::byte(channel));
			}
		return image;
	}
	constexpr Rgba RED{255, 0, 0, 255}, GREEN{0, 255, 0, 255}, BLUE{0, 0, 255, 255}, YELLOW{255, 255, 0, 255},
		CLEAR{0, 0, 0, 0};

	Document Projected(Project node, uint32_t size, bool normals) {
		MeshMap position{.Width = size, .Height = size};
		position.Minimum = -4;
		position.Maximum = 4;
		MeshMap normal = position;
		normal.Map = MeshMapKind::Normal;
		node.Minimum = -4;
		node.Maximum = 4;
		Document document;
		document.Storage = Precision::Wide;
		document.Nodes = {
			{"picture", Source{"picture"}, {}, {}},
			{"position", position, {}, {}},
			{"normal", normal, {}, {}},
			{"result", node, {"picture", "position"}, {}}
		};
		if (normals) document.Nodes.back().Inputs.push_back("normal");
		document.Outputs = {{"main", "result"}};
		return document;
	}
}

TEST_CASE("mesh maps bake position, normal, curvature and pieces of a surface", "[imagegraph][surface]") {
	constexpr uint32_t SIZE = 96;
	MeshAttributeData cube;
	AddCube(cube, {0, 0, 0}, 0.5f);
	MeshMap node{.Width = SIZE, .Height = SIZE};
	node.Padding = 0;

	const Image position = Bake(One(node), cube);
	node.Map = MeshMapKind::Normal;
	const Image normal = Bake(One(node), cube);
	const std::array<Rgba, 6> outward{{
		{255, 128, 128, 255},
		{0, 128, 128, 255},
		{128, 255, 128, 255},
		{128, 0, 128, 255},
		{128, 128, 255, 255},
		{128, 128, 0, 255},
	}};
	for (size_t face = 0; face < 6; ++face) {
		const auto [x, y] = FaceCentre(face, SIZE);
		INFO("face " << face);
		CHECK(Near(At(normal, x, y), outward[face]));
		// Half way from the centre to the range's end: 0.5 over -1..1.
		Rgba expected = outward[face];
		for (size_t axis = 0; axis < 3; ++axis)
			expected[axis] = expected[axis] == 255 ? 191 : expected[axis] == 0 ? 64 : 128;
		CHECK(Near(At(position, x, y), expected, 3));
	}
	CHECK(At(position, 0, 0) == CLEAR);

	// The same cube without normals of its own: its faces meet at one vertex each corner, so
	// the worked-out normals lean outwards there and stay outward at the face's middle.
	MeshAttributeData bare = cube;
	bare.Normals.clear();
	const auto [top, middle] = FaceCentre(2, SIZE);
	CHECK(At(Bake(One(node), bare), top, middle)[1] > 200);

	// Edges bulge and flats next to them bulge less; a ball bends by one over its radius.
	node.Map = MeshMapKind::Curvature;
	node.Minimum = -4;
	node.Maximum = 4;
	CHECK(At(Bake(One(node), cube), top, middle)[0] > 128);
	for (const float radius : {0.5f, 2.0f}) {
		const Image bend = Bake(One(node), Ball(radius));
		const double read = At(bend, SIZE / 4, SIZE / 2)[0] / 255.0 * 8 - 4;
		INFO("radius " << radius << " reads " << read);
		CHECK(std::abs(read - 1 / radius) < 0.06);
	}
	// Turned inside out, the same ball is hollow.
	MeshAttributeData hollow = Ball(1);
	for (size_t triangle = 0; triangle < hollow.Indices.size(); triangle += 3)
		std::swap(hollow.Indices[triangle], hollow.Indices[triangle + 1]);
	CHECK(At(Bake(One(node), hollow), SIZE / 4, SIZE / 2)[0] < 110);

	// Two cubes apart are two flat colours, however many faces their atlas splits them into.
	MeshAttributeData pair;
	AddCube(pair, {-1, 0, 0}, 0.4f, {0, 0, 0.5f, 1});
	AddCube(pair, {1, 0, 0}, 0.4f, {0.5f, 0, 1, 1});
	node.Map = MeshMapKind::Id;
	const Image pieces = Bake(One(node), pair);
	std::set<Rgba> left, right;
	for (uint32_t y = 0; y < SIZE; ++y)
		for (uint32_t x = 0; x < SIZE; ++x)
			if (const Rgba pixel = At(pieces, x, y); pixel[3] != 0)
				(x < SIZE / 2 ? left : right).insert(pixel);
	CHECK(left.size() == 1);
	CHECK(right.size() == 1);
	CHECK(left != right);

	// Eleven pixels lie between two pieces, so their padding meets in the middle one, which is
	// still one piece's colour.
	MeshAttributeData strips;
	AddQuad(strips, {-2, 0, 1}, {1, 0, 0}, {0, 0, -2}, {0, 0, 0.44f, 1});
	AddQuad(strips, {1, 0, 1}, {1, 0, 0}, {0, 0, -2}, {0.55f, 0, 1, 1});
	node.Padding = 16;
	const Image met = Bake(One(node), strips);
	std::set<Rgba> colours;
	for (uint32_t y = 0; y < SIZE; ++y)
		for (uint32_t x = 0; x < SIZE; ++x)
			colours.insert(At(met, x, y));
	CHECK(colours.size() == 2);
}

TEST_CASE("mesh maps cast rays for occlusion and for what an eye sees", "[imagegraph][surface]") {
	constexpr uint32_t SIZE = 32;
	// A floor with a wide roof one unit above it, the roof's own tile elsewhere.
	MeshAttributeData room;
	AddQuad(room, {-1, 0, 1}, {2, 0, 0}, {0, 0, -2}, {0, 0, 1, 1});
	const MeshAttributeData open = room;
	AddQuad(room, {-20, 1, 20}, {40, 0, 0}, {0, 0, -40}, {1, 0, 2, 1});
	MeshMap node{.Width = SIZE, .Height = SIZE};
	node.Map = MeshMapKind::Occlusion;
	node.Samples = 64;
	CHECK(At(Bake(One(node), open), 16, 16) == Rgba{255, 255, 255, 255});
	CHECK(At(Bake(One(node), room), 16, 16)[0] < 12);
	node.Distance = 0.5;
	CHECK(At(Bake(One(node), room), 16, 16)[0] == 255);
	// Rays longer than the gap meet the roof straight up and miss it at the sides: those within
	// acos(1/2) of the normal hold sin^2 = 3/4 of a cosine-weighted hemisphere.
	node.Distance = 2;
	CHECK(std::abs(At(Bake(One(node), room), 16, 16)[0] - 64) <= 6);

	node.Map = MeshMapKind::Visible;
	node.EyeY = 0.5;
	CHECK(At(Bake(One(node), room), 16, 16)[0] == 255);
	node.EyeY = 3;
	CHECK(At(Bake(One(node), room), 16, 16)[0] == 0);
	CHECK(At(Bake(One(node), open), 16, 16)[0] == 255);
	node.EyeY = -3;
	CHECK(At(Bake(One(node), open), 16, 16)[0] == 0);

	node.Map = MeshMapKind::Occlusion;
	node.Width = node.Height = 2048;
	node.Samples = 256;
	Plan plan;
	Diagnostic diagnostic;
	std::vector<float> out{1.0f};
	CHECK_FALSE(RasteriseMeshMap(node, open, out, diagnostic));
	CHECK(diagnostic.Message.find("ray budget") != std::string::npos);
	CHECK(out.size() == 1);
}

TEST_CASE("an image projects onto a surface in every shape", "[imagegraph][surface]") {
	constexpr uint32_t SIZE = 96;
	const Image picture = Quarters();
	MeshAttributeData cube;
	AddCube(cube, {0, 0, 0}, 0.5f);
	// Atlas pixels a quarter in from a face's corners, in reading order.
	const auto quarters = [&](const Image &image, size_t face) {
		const auto [x, y] = FaceCentre(face, SIZE);
		return std::array{
			At(image, x - 6, y - 10),
			At(image, x + 6, y - 10),
			At(image, x - 6, y + 10),
			At(image, x + 6, y + 10)
		};
	};
	const std::array upright{RED, GREEN, BLUE, YELLOW};

	// The box shape shows the whole picture upright on all six sides.
	Project node{.Shape = ProjectionShape::Box};
	const Image box = Bake(Projected(node, SIZE, true), cube, &picture);
	for (size_t face = 0; face < 6; ++face) {
		INFO("face " << face);
		CHECK(quarters(box, face) == upright);
	}

	// The planar shape goes straight through: the front reads upright, the back mirrored.
	node.Shape = ProjectionShape::Planar;
	const Image planar = Bake(Projected(node, SIZE, false), cube, &picture);
	CHECK(quarters(planar, 4) == upright);
	CHECK(quarters(planar, 5) == std::array{GREEN, RED, YELLOW, BLUE});
	node.Facing = 0.5;
	const Image front = Bake(Projected(node, SIZE, true), cube, &picture);
	CHECK(quarters(front, 4) == upright);
	CHECK(quarters(front, 5) == std::array{CLEAR, CLEAR, CLEAR, CLEAR});
	CHECK(quarters(front, 0) == std::array{CLEAR, CLEAR, CLEAR, CLEAR});
	// Turned a quarter about Y the projector looks along -X instead.
	node.RotateY = 90;
	const Image side = Bake(Projected(node, SIZE, true), cube, &picture);
	CHECK(quarters(side, 0) == upright);
	CHECK(quarters(side, 4) == std::array{CLEAR, CLEAR, CLEAR, CLEAR});
	node.RotateY = 0;

	// A camera two units before the front face sees it fill 1 / (2 tan 15) / 2 of its picture.
	node.Shape = ProjectionShape::Camera;
	node.CentreZ = 2.5;
	node.FieldOfView = 2 * std::atan(0.25) * 180 / std::numbers::pi;
	const Image seen = Bake(Projected(node, SIZE, true), cube, &picture);
	CHECK(quarters(seen, 4) == upright);
	CHECK(quarters(seen, 5) == std::array{CLEAR, CLEAR, CLEAR, CLEAR});
	node.CentreZ = -2.5;
	node.Facing = -1;
	CHECK(quarters(Bake(Projected(node, SIZE, false), cube, &picture), 4)[0] == CLEAR);

	// Round a ball the wrap shapes put the picture's middle at +Z and its join at -Z. The ball's
	// own u starts at +Z, so its columns read the picture from the middle on.
	node = Project{.Shape = ProjectionShape::Sphere, .Wrap = LookupWrap::Repeat};
	const MeshAttributeData ball = Ball(1);
	for (const auto shape : {ProjectionShape::Sphere, ProjectionShape::Cylinder}) {
		node.Shape = shape;
		node.SizeY = shape == ProjectionShape::Sphere ? 1 : 2;
		const Image round = Bake(Projected(node, SIZE, false), ball, &picture);
		INFO("shape " << int(shape));
		CHECK(At(round, SIZE / 4, SIZE / 4) == GREEN);
		CHECK(At(round, SIZE * 3 / 4, SIZE / 4) == RED);
		CHECK(At(round, SIZE / 4, SIZE * 3 / 4) == YELLOW);
		CHECK(At(round, SIZE * 3 / 4, SIZE * 3 / 4) == BLUE);
	}

	// What a shape needs is refused at compile, named on the node.
	Plan plan;
	Diagnostic diagnostic;
	node.Shape = ProjectionShape::Box;
	CHECK_FALSE(Compile(Projected(node, SIZE, false), plan, diagnostic));
	CHECK(diagnostic.Node == "result");
	auto uneven = Projected(node, SIZE, true);
	std::get<MeshMap>(uneven.Nodes[2].Value).Width = SIZE / 2;
	REQUIRE(Compile(uneven, plan, diagnostic));
	ExecutionPlan execution;
	const std::array extents{SourceExtent{"picture", 16, 16}};
	CHECK_FALSE(Prepare(uneven, plan, {}, extents, execution, diagnostic));
	CHECK(diagnostic.Message.find("matching canvas") != std::string::npos);
}

TEST_CASE("curves pass through their points without overshoot", "[imagegraph][surface]") {
	Curves node;
	node.Points = {{0, 0.1}, {0.3, 0.2}, {0.35, 0.9}, {0.7, 0.9}, {1, 0.4}};
	Document document;
	document.Storage = Precision::Wide;
	document.Nodes = {{"ramp", Gradient{256, 1}, {}, {}}, {"curved", node, {"ramp"}, {}}};
	document.Outputs = {{"main", "curved"}};
	const Image image = Bake(document);
	const auto read = [&](double x) { return At(image, uint32_t(x * 255.0 + 0.5), 0)[0] / 255.0; };
	for (const auto &point : node.Points)
		CHECK(std::abs(read(point[0]) - point[1]) < 0.03);
	int before = 0;
	for (uint32_t x = 0; x < 256; ++x) {
		const int value = At(image, x, 0)[0];
		// Rises to 0.9, holds it, then falls.
		if (x < 90) CHECK(value >= before);
		if (x > 180) CHECK(value <= before);
		CHECK(value <= 230);
		CHECK(At(image, x, 0)[3] == 255);
		before = value;
	}
	Plan plan;
	Diagnostic diagnostic;
	for (const auto &points : std::vector<std::vector<std::array<double, 2>>>{
			 {{0, 0}}, {{0.5, 0}, {0.5, 1}}, {{1, 0}, {0, 1}}, {{0, 0}, {1, 1.5}}
		 }) {
		std::get<Curves>(document.Nodes[1].Value).Points = points;
		CHECK_FALSE(Compile(document, plan, diagnostic));
		CHECK(diagnostic.Node == "curved");
	}
	Operation operation = Curves{};
	REQUIRE(SetProperty(operation, "points", std::string("0 0; 0.5 0.25; 1 1")));
	CHECK(std::get<Curves>(operation).Points.size() == 3);
}

TEST_CASE("a detail normal turns with the base it lies on", "[imagegraph][surface]") {
	const auto encode = [](double x, double y, double z) {
		const double length = std::sqrt(x * x + y * y + z * z);
		const auto byte = [&](double value) {
			return uint8_t(std::lround((value / length * 0.5 + 0.5) * 255));
		};
		return Solid{2, 2, {byte(x), byte(y), byte(z), 255}};
	};
	const auto blend = [&](const Solid &base, const Solid &detail, double strength) {
		Document document;
		document.Nodes = {
			{"base", base, {}, {}},
			{"detail", detail, {}, {}},
			{"both", NormalBlend{strength}, {"base", "detail"}, {}}
		};
		document.Outputs = {{"main", "both"}};
		return At(Bake(document), 0, 0);
	};
	const auto pixel = [](const Solid &solid) {
		return Rgba{solid.Colour[0], solid.Colour[1], solid.Colour[2], solid.Colour[3]};
	};
	const Solid flat = encode(0, 0, 1), tilted = encode(0.5, 0, 0.8660254), back = encode(-0.5, 0, 0.8660254);
	CHECK(Near(blend(flat, tilted, 1), pixel(tilted), 2));
	CHECK(Near(blend(tilted, flat, 1), pixel(tilted), 2));
	// Two 30 degree tilts the same way make 60, and opposite ones cancel.
	CHECK(Near(blend(tilted, tilted, 1), pixel(encode(0.8660254, 0, 0.5)), 2));
	CHECK(Near(blend(tilted, back, 1), pixel(flat), 2));
	CHECK(Near(blend(tilted, back, 0), pixel(tilted), 2));

	// Alone it brings a shortened normal, as a filter leaves it, back to unit length.
	Document alone;
	alone.Nodes = {{"base", Solid{2, 2, {160, 128, 160, 90}}, {}, {}}, {"unit", NormalBlend{}, {"base"}, {}}};
	alone.Outputs = {{"main", "unit"}};
	const Rgba unit = At(Bake(alone), 1, 1);
	double square = 0;
	for (size_t axis = 0; axis < 3; ++axis)
		square += std::pow(unit[axis] / 127.5 - 1, 2);
	CHECK(std::abs(square - 1) < 0.02);
	CHECK(unit[3] == 90);
}

TEST_CASE("a histogram names the levels that stretch an image", "[imagegraph][surface]") {
	Image image{8, 4, std::vector<std::byte>(8 * 4 * 4), OutputSpace::Linear, OutputFormat::RGBA8};
	// 51..153 in red and green, one flat blue, and a transparent row that must not count.
	for (size_t pixel = 0; pixel < 32; ++pixel) {
		const uint8_t value = pixel % 2 == 0 ? 51 : 153;
		const bool hidden = pixel >= 24;
		image.Pixels[pixel * 4] = std::byte{hidden ? uint8_t{0} : value};
		image.Pixels[pixel * 4 + 1] = std::byte{hidden ? uint8_t{255} : value};
		image.Pixels[pixel * 4 + 2] = std::byte{102};
		image.Pixels[pixel * 4 + 3] = std::byte{hidden ? uint8_t{0} : uint8_t{255}};
	}
	const Histogram histogram = Measure(image);
	CHECK(histogram.Pixels == 24);
	CHECK(histogram.Bins[0][51] == 12);
	CHECK(histogram.Bins[1][153] == 12);
	CHECK(histogram.Bins[1][255] == 0);
	CHECK(histogram.Bins[2][102] == 24);
	CHECK(histogram.Bins[3][255] == 24);
	CHECK(LevelsRange(histogram) == std::array<double, 2>{51 / 255.0, 153 / 255.0});

	// One stray pixel in a thousand does not hold the range open.
	Image noisy{100, 100, std::vector<std::byte>(100 * 100 * 4, std::byte{128}), OutputSpace::Linear, {}};
	for (size_t pixel = 0; pixel < 5000; ++pixel)
		for (size_t channel = 0; channel < 3; ++channel)
			noisy.Pixels[pixel * 4 + channel] = std::byte{64};
	for (size_t channel = 0; channel < 3; ++channel)
		noisy.Pixels[channel] = std::byte{255};
	CHECK(LevelsRange(Measure(noisy)) == std::array<double, 2>{64 / 255.0, 128 / 255.0});
	CHECK(LevelsRange(Measure(noisy), 0) == std::array<double, 2>{64 / 255.0, 1.0});

	CHECK(LevelsRange({}) == std::array<double, 2>{0, 1});
	Image wide{2, 2, std::vector<std::byte>(32), OutputSpace::Linear, OutputFormat::RGBA16F};
	CHECK(Measure(wide).Pixels == 0);
}
