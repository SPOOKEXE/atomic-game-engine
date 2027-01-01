// The clouds round a planet as a frame draws them: from space, on the way down and on the ground, over a
// shift of the world's origin, for two clients, and with what they take of the sun.

#include "../StageFixture.hpp"
#include "sky/PlanetClouds.hpp"

#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/testing/Suite.hpp>

#include <glm/gtx/quaternion.hpp>

#include <array>
#include <cmath>
#include <complex>
#include <numbers>
#include <string>

TEST_SUITE_ID("engine.render.planetclouds")
TEST_DEPENDS("engine.render.planetsky")

namespace {
	using namespace engine;
	using namespace engine::render;
	using namespace engine::render::test;

	constexpr float RADIUS = 1'000'000.0f;
	constexpr float PI = std::numbers::pi_v<float>;

	float Bright(const glm::vec4 &pixel) {
		return 255.0f * std::pow(std::clamp((pixel.r + pixel.g + pixel.b) / 3.0f, 0.0f, 1.0f), 1.0f / 2.2f);
	}

	// The zero of the world lies on top of a body, and there the eye climbs along +Y.
	struct CloudStage : Stage {
		// Where the body's top lies from the world's origin.
		glm::dvec3 Shift{0.0};

		CloudStage(uint32_t width, uint32_t height) : Stage(width, height) {
			View.Lighting.Direct = {1.0f, 0.97f, 0.92f};
			View.Lighting.OutdoorAmbient = {0.2f, 0.23f, 0.28f};
			View.Lighting.Direction = {0.35f, -0.85f, 0.4f};
			View.Camera.FarPlane = 4'000'000.0f;
			scene::Environment &environment = Sky();
			environment.Planets.Count = 1;
			environment.Planets.Bodies[0].Planet = {.Radius = RADIUS};
			environment.HasClouds = true;
			environment.CloudLayer = {};
			environment.CloudTime = 5'000.0;
			Move({0.0, 0.0, 0.0});
			Use(Raster());
		}

		scene::Environment &Sky() {
			return View.Lighting.EnvironmentState;
		}

		void Move(const glm::dvec3 &shift) {
			Shift = shift;
			Sky().Planets.Bodies[0].Middle = {shift.x, shift.y - double(RADIUS), shift.z};
		}

		// @param up Radians over level.
		void Eye(double metres, float up) {
			View.CameraFrame = core::CFrame(
				{float(Shift.x), float(Shift.y + metres), float(Shift.z)},
				glm::angleAxis(up, glm::vec3(1, 0, 0))
			);
		}

		// Straight down from a height on ground `wide` metres high in the picture.
		void Down(double metres, double wide) {
			Eye(metres, -PI / 2);
			View.Camera.FieldOfViewRadians = float(2.0 * std::atan(wide * 0.5 / metres));
		}

		HdrImage Shot(const std::string &name, int frames = 10) {
			for (int frame = 0; frame < frames; ++frame)
				Draw();
			HdrImage image = Capture("image-export");
			image.Save("planetclouds " + name);
			return image;
		}

		void Ground(float height, float wide) {
			scene::DrawInstance &plate =
				Add(glm::vec3(Shift) + glm::vec3{0, height, 0},
					glm::angleAxis(-PI / 2, glm::vec3(1, 0, 0)),
					{wide, wide},
					{0.5f, 0.5f, 0.5f});
			plate.CastShadow = false;
		}
	};

	double MeanOf(const HdrImage &image) {
		double sum = 0.0;
		for (const glm::vec4 &pixel : image.Pixels)
			sum += Bright(pixel);
		return sum / double(image.Pixels.size());
	}

	double SpreadOf(const HdrImage &image) {
		const double mean = MeanOf(image);
		double sum = 0.0;
		for (const glm::vec4 &pixel : image.Pixels)
			sum += (Bright(pixel) - mean) * (Bright(pixel) - mean);
		return std::sqrt(sum / double(image.Pixels.size()));
	}

	// The strength of a picture, of 255, at the wavelengths of the jitter in `planet-clouds.comp`, which
	// repeats in both directions of a picture of twice the size.
	//
	// @param mirrored At those that slope the other way, where the march makes nothing and clouds as much as
	// here.
	double PatternOf(const HdrImage &image, bool mirrored) {
		const double mean = MeanOf(image), wide = image.Width, high = image.Height;
		std::vector<double> shown(image.Pixels.size());
		double windowed = 0.0;
		for (uint32_t y = 0; y < image.Height; ++y)
			for (uint32_t x = 0; x < image.Width; ++x) {
				const double window =
					std::sin(double(PI) * (x + 0.5) / wide) * std::sin(double(PI) * (y + 0.5) / high);
				shown[size_t(y) * image.Width + x] =
					(Bright(image.Pixels[size_t(y) * image.Width + x]) - mean) * window * window;
				windowed += window * window * window * window;
			}
		double power = 0.0;
		for (int harmonic = 1; harmonic <= 2; ++harmonic) {
			const double across = harmonic * 52.9829189 * 0.06711056,
						 down = harmonic * 52.9829189 * 0.00583715;
			const int column = int(std::lround((across - std::round(across)) * 0.5 * wide));
			const int row = int(std::lround((down - std::round(down)) * 0.5 * high)) * (mirrored ? -1 : 1);
			for (int v = row - 3; v <= row + 3; ++v)
				for (int u = column - 3; u <= column + 3; ++u) {
					std::complex<double> sum = 0.0;
					const std::complex<double> turn = std::polar(1.0, -2.0 * double(PI) * u / wide);
					for (uint32_t y = 0; y < image.Height; ++y) {
						std::complex<double> line = 0.0, way = 1.0;
						for (uint32_t x = 0; x < image.Width; ++x, way *= turn)
							line += shown[size_t(y) * image.Width + x] * way;
						sum += line * std::polar(1.0, -2.0 * double(PI) * v * y / high);
					}
					power += std::norm(sum);
				}
		}
		return std::sqrt(2.0 * power / (windowed * wide * high));
	}

	// Of the brightness of two pictures: 1 is the same but for a tint, 0 has nothing in common.
	double Alike(const HdrImage &one, const HdrImage &other) {
		const double first = MeanOf(one), second = MeanOf(other);
		double both = 0.0, a = 0.0, b = 0.0;
		for (size_t index = 0; index < one.Pixels.size(); ++index) {
			const double x = Bright(one.Pixels[index]) - first, y = Bright(other.Pixels[index]) - second;
			both += x * y, a += x * x, b += y * y;
		}
		return both / std::sqrt(std::max(a * b, 1e-9));
	}
}

TEST_CASE("the weather of a planet follows from its seed and the time alone", "[render][planet]") {
	scene::Environment environment;
	environment.HasClouds = true;
	environment.CloudLayer.Enabled = true;
	environment.Planets.Count = 1;
	scene::PlanetSet::Body &body = environment.Planets.Bodies[0];
	body.Middle = {0.0, -double(RADIUS), 0.0};
	body.Planet = {.Radius = RADIUS};
	const core::Vector3 eye{300.0f, 2'000.0f, -40.0f};

	REQUIRE(CloudedPlanet(environment, eye) == &body);
	body.Planet.HasAir = false;
	CHECK(CloudedPlanet(environment, eye) == nullptr);
	body.Planet.HasAir = true;
	environment.CloudLayer.Enabled = false;
	CHECK(CloudedPlanet(environment, eye) == nullptr);
	environment.CloudLayer.Enabled = true;

	// A tile of noise lies at the same place wherever the world's origin does.
	const PlanetCloudRows here = PlanetCloudRowsOf(environment, body, eye, 90'000.0);
	const core::Vector3 shift{409'600.0f, -819'200.0f, 4'096.0f};
	scene::PlanetSet::Body moved = body;
	moved.Middle = {body.Middle[0] + shift.X, body.Middle[1] + shift.Y, body.Middle[2] + shift.Z};
	const PlanetCloudRows there = PlanetCloudRowsOf(environment, moved, eye + shift, 90'000.0);
	for (size_t size = 0; size < here.Cells.size(); ++size)
		for (int axis = 0; axis < 3; ++axis) {
			const float apart = std::abs(here.Cells[size][axis] - there.Cells[size][axis]);
			CHECK(std::min(apart, 1.0f - apart) / here.Cells[size].w < 0.1f);
		}

	// The wind takes the clouds round, east for +X, by its metres a second.
	const glm::dvec3 travel = PlanetCloudTravel(environment, body, {0, 0, 0}, 100.0, 110.0);
	environment.CloudLayer.WindDirection = {1.0f, 0.0f};
	const core::Vector3 side{RADIUS, -RADIUS, 0.0f};
	const glm::dvec3 east = PlanetCloudTravel(environment, body, side, 100.0, 110.0);
	CHECK(glm::length(travel) < 1.0);
	CHECK(std::abs(glm::length(east) - 60.0) < 0.5);
	CHECK(east.z < -59.0);

	const PlanetCloudCoverRows one = PlanetCloudCoverRowsOf(environment, body, 90'000.0);
	const PlanetCloudCoverRows same = PlanetCloudCoverRowsOf(environment, moved, 90'000.0);
	environment.CloudVolume.Seed = 8;
	const PlanetCloudCoverRows other = PlanetCloudCoverRowsOf(environment, body, 90'000.0);
	environment.CloudVolume.Seed = 1;
	CHECK(one.StormAt == same.StormAt);
	CHECK(one.StormLook == same.StormLook);
	CHECK(one.StormAt != other.StormAt);
	// No storm comes or goes at once.
	for (double time = 0.0; time < 60'000.0; time += 97.0) {
		const PlanetCloudCoverRows before = PlanetCloudCoverRowsOf(environment, body, time);
		const PlanetCloudCoverRows after = PlanetCloudCoverRowsOf(environment, body, time + 8.0);
		for (size_t storm = 0; storm < scene::PLANET_STORMS; ++storm) {
			const bool replaced = before.StormAt[storm] != after.StormAt[storm];
			const float grown = std::abs(after.StormLook[storm].x - before.StormLook[storm].x);
			INFO("storm " << storm << " at " << time << " s grew by " << grown);
			REQUIRE(grown < 0.03f);
			if (replaced) REQUIRE(after.StormLook[storm].x < 0.03f);
		}
	}
}

TEST_CASE("clouds stay over their place from space to the ground", "[render][gpu][planet]") {
	CloudStage stage(192, 192);
	stage.Ground(0.0f, 900'000.0f);
	stage.Rows[0].Tint = {0.02f, 0.05f, 0.1f};
	SECTION("as the eye comes down") {
		// The same 60 km of ground from four heights.
		std::array<HdrImage, 4> from;
		size_t index = 0;
		for (const double metres : {1'500'000.0, 243'000.0, 120'000.0, 60'000.0}) {
			stage.Down(metres, 60'000.0);
			from[index++] = stage.Shot("down from " + std::to_string(int(metres)));
		}
		CHECK(SpreadOf(from[1]) > 12.0);
		for (size_t each = 1; each < from.size(); ++each) {
			const double alike = Alike(from[each - 1], from[each]);
			INFO("pictures " << each - 1 << " and " << each << " are alike by " << alike);
			CHECK(alike > 0.8);
			WARN(
				"alike by " << alike << ", mean " << MeanOf(from[each - 1]) << " and " << MeanOf(from[each])
			);
			CHECK(std::abs(MeanOf(from[each - 1]) - MeanOf(from[each])) < 12.0);
		}
	}
	SECTION("as the origin of the world moves") {
		stage.Down(30'000.0, 60'000.0);
		const HdrImage before = stage.Shot("before the shift");
		stage.Move({409'600.0, 0.0, -204'800.0});
		stage.Rows.clear();
		stage.Ground(0.0f, 900'000.0f);
		stage.Rows[0].Tint = {0.02f, 0.05f, 0.1f};
		stage.Down(30'000.0, 60'000.0);
		// The very next frame, with what is kept from the last one.
		const HdrImage after = stage.Shot("after the shift", 0);
		const double apart = DisplayError(before, after) * 255.0;
		INFO("apart by " << apart << " of 255");
		CHECK(Alike(before, after) > 0.985);
		CHECK(apart < 5.0);
	}
}

TEST_CASE("two clients see the same weather at the same time of the server", "[render][gpu][planet]") {
	const auto shot = [](double time, uint32_t seed, double late) {
		CloudStage stage(160, 160);
		stage.Sky().CloudVolume.Seed = seed;
		// One was there before.
		stage.Sky().CloudTime = time - late;
		stage.Down(2'000'000.0, 900'000.0);
		if (late > 0.0) stage.Shot("early", 2);
		for (int frame = 0; frame < 12; ++frame) {
			stage.Sky().CloudTime = time - (12 - frame) / 60.0;
			stage.Draw();
		}
		stage.Sky().CloudTime = time;
		return stage.Shot("client " + std::to_string(int(late)) + " " + std::to_string(seed));
	};
	const HdrImage one = shot(8'003.0, 1, 0.0), other = shot(8'003.0, 1, 20.0), third = shot(8'003.0, 2, 0.0);
	const HdrImage later = shot(20'000.0, 1, 0.0);
	INFO("apart by " << DisplayError(one, other) * 255.0f);
	CHECK(DisplayError(one, other) * 255.0f < 1.5f);
	CHECK(Alike(one, third) < 0.8);
	CHECK(Alike(one, later) < 0.8);
}

TEST_CASE("a server knows what clouds stand over a place and what falls there", "[render][gpu][planet]") {
	constexpr uint32_t SIDE = 192;
	constexpr double WIDE = 24'000.0, HIGH = 200'000.0;
	CloudStage stage(SIDE, SIDE);
	stage.Sky().CloudLayer.WindSpeed = 60.0f;
	stage.Sky().Weather.ShadowsEnabled = false;
	// The same light everywhere, so a picture shows how much stands in the way of the dark ground.
	stage.View.Lighting.Direct = stage.View.Lighting.OutdoorAmbient = {0.0f, 0.0f, 0.0f};
	stage.View.Lighting.Ambient = {0.5f, 0.5f, 0.5f};
	stage.Sky().AirCompute.Rayleigh = stage.Sky().AirCompute.Mie = 0.0f;
	stage.Sky().HasAtmosphereCompute = true;
	const scene::TerrainPlanet planet = scene::SanitizedPlanet(stage.Sky().Planets.Bodies[0].Planet);
	const double height = scene::PlanetCloudHeightsOf(stage.Sky(), planet).Base;
	const auto server = [&](const glm::dvec3 &way) {
		return scene::PlanetWeather::Of(stage.Sky(), planet, nullptr).value().At({way.x, way.y, way.z}, 0.0);
	};
	// Of the pixels of a picture from straight above a place that the server is sure about, those that show
	// what it says. Veils of ice hide some, and those are left out.
	struct Agreed {
		size_t Full = 0, FullShown = 0, Empty = 0, EmptyShown = 0;
	};
	const auto compare = [&](Agreed &sum,
							 const HdrImage &image,
							 const HdrImage &veils,
							 const glm::dvec3 &over,
							 const glm::dquat &turn,
							 auto &&of,
							 double full,
							 double empty) {
		const scene::PlanetWeather weather = scene::PlanetWeather::Of(stage.Sky(), planet, nullptr).value();
		const glm::dvec3 eye = over * (double(RADIUS) + HIGH);
		const double slope = WIDE * 0.5 / HIGH, ball = double(RADIUS) + height;
		for (uint32_t y = 0; y < SIDE; ++y)
			for (uint32_t x = 0; x < SIDE; ++x) {
				const size_t pixel = size_t(y) * SIDE + x;
				if (Bright(veils.Pixels[pixel]) > 12.0f) continue;
				const glm::dvec3 ray = turn * glm::normalize(
												  glm::dvec3{
													  (2.0 * (x + 0.5) / SIDE - 1.0) * slope,
													  (1.0 - 2.0 * (y + 0.5) / SIDE) * slope,
													  -1.0
												  }
											  );
				const double ahead = glm::dot(eye, ray);
				const double root = std::sqrt(ahead * ahead - glm::dot(eye, eye) + ball * ball);
				const glm::dvec3 way = glm::normalize(eye - ray * (ahead + root));
				const double said = of(weather.At({way.x, way.y, way.z}, 0.0));
				const float shown = Bright(image.Pixels[pixel]);
				if (said >= full) ++sum.Full, sum.FullShown += shown > 90.0f;
				if (said <= empty) ++sum.Empty, sum.EmptyShown += shown < 90.0f;
			}
	};
	Agreed cloudy, rainy;
	int seen = 0;
	for (int place = 0; place < 4'000 && seen < 8; ++place) {
		// Another part of the planet and another time each.
		const double y = 1.0 - (place + 0.5) / 2'000.0, aside = std::sqrt(1.0 - y * y);
		const glm::dvec3 over{aside * std::sin(place * 2.4), y, aside * std::cos(place * 2.4)};
		stage.Sky().CloudTime = 3'003.0 + place * 97.0;
		// Showers, and fair weather in turn.
		const scene::PlanetWeatherAt found = server(over);
		const bool fair = found.Cover > 0.15f && found.Cover < 0.5f && found.MillimetresPerHour() == 0.0f;
		if ((seen % 2 == 0 ? found.MillimetresPerHour() < 8.0f : !fair) || place < seen * 400) continue;
		++seen;
		stage.Sky().Planets.Bodies[0].Middle = {
			-over.x * double(RADIUS), -over.y * double(RADIUS), -over.z * double(RADIUS)
		};
		const glm::dquat turn = glm::rotation(glm::dvec3{0, 0, -1}, -over);
		stage.View.CameraFrame =
			core::CFrame({float(over.x * HIGH), float(over.y * HIGH), float(over.z * HIGH)}, glm::quat(turn));
		stage.View.Camera.FieldOfViewRadians = float(2.0 * std::atan(WIDE * 0.5 / HIGH));
		const std::string at = std::to_string(place);
		stage.Sky().CloudLayer.Density = 0.6f;
		const HdrImage clouds = stage.Shot("clouds over " + at);
		// So thin that only what falls out of them is left.
		stage.Sky().CloudLayer.Density = 1e-7f;
		const HdrImage falls = stage.Shot("rain over " + at);
		stage.Sky().Rain.Enabled = false;
		const HdrImage none = stage.Shot("no rain over " + at);
		CHECK(server(over).MillimetresPerHour() == 0.0f);
		stage.Sky().Rain.Enabled = true;
		compare(cloudy, clouds, none, over, turn, [](const auto &one) { return one.Cloud; }, 0.99, 0.0);
		compare(
			rainy, falls, none, over, turn, [](const auto &one) { return one.MillimetresPerHour(); }, 6.0, 0.0
		);
		INFO("over " << place);
		if (!fair) CHECK(MeanOf(falls) > MeanOf(none) + 5.0);
	}
	const auto check = [](const char *what, const Agreed &sum, double least) {
		INFO(
			what << ": " << sum.FullShown << " of " << sum.Full << " and " << sum.EmptyShown << " of "
				 << sum.Empty
		);
		CHECK(sum.Full > 2'000);
		CHECK(sum.Empty > 2'000);
		CHECK(double(sum.FullShown) > 0.97 * double(sum.Full));
		CHECK(double(sum.EmptyShown) > least * double(sum.Empty));
	};
	// The server leaves the finest shreds of a cloud out, which stand over their gaps.
	check("clouds", cloudy, 0.8);
	check("rain", rainy, 0.97);
	CHECK(seen == 8);
}

TEST_CASE("clouds round a planet shade the ground under them, near and far", "[render][gpu][planet]") {
	CloudStage stage(192, 192);
	stage.Ground(0.0f, 900'000.0f);
	stage.Sky().CloudLayer.WindSpeed = 0.0f;
	const auto shaded = [&](const std::string &name) {
		stage.Sky().Weather.ShadowsEnabled = false;
		const HdrImage lit = stage.Shot(name + " unshaded");
		stage.Sky().Weather.ShadowsEnabled = true;
		const HdrImage dark = stage.Shot(name + " shaded");
		const double lost = MeanOf(lit) - MeanOf(dark);
		INFO(name << ": " << MeanOf(lit) << " lit, " << MeanOf(dark) << " shaded, spread " << SpreadOf(dark));
		CHECK(lost > 2.5);
		return std::array{lit, dark};
	};
	SECTION("near") {
		stage.Down(900.0, 1'500.0);
		stage.View.Camera.FieldOfViewRadians = 2.4f;
		const auto [lit, dark] = shaded("near");
		// Patches, and not all alike.
		CHECK(SpreadOf(dark) > SpreadOf(lit) + 3.0);
	}
	SECTION("far") {
		// The ground is flat, and further out it lies over the clouds.
		stage.Down(243'000.0, 90'000.0);
		(void)shaded("far");
	}
	SECTION("under the cloud that casts it") {
		// With the sun overhead, what is dark from below the clouds is what they hide from above.
		stage.View.Lighting.Direction = {0, -1, 0};
		stage.Sky().Weather.ShadowStrength = 1.0f;
		stage.Down(1'000.0, 8'000.0);
		const HdrImage ground = stage.Shot("under the clouds");
		stage.Sky().Weather.ShadowsEnabled = false;
		stage.Rows[0].Tint = {0.0f, 0.0f, 0.0f};
		stage.Down(200'000.0, 8'000.0);
		const double alike = Alike(ground, stage.Shot("the same clouds from above"));
		INFO("alike by " << alike);
		CHECK(SpreadOf(ground) > 6.0);
		CHECK(alike < -0.8);
	}
	SECTION("in the air under them") {
		// Black ground gives nothing back, so all light there is from the air before it.
		stage.Sky().Weather.ShadowStrength = 1.0f;
		stage.Rows[0].Tint = {0.0f, 0.0f, 0.0f};
		stage.Down(1'000.0, 8'000.0);
		stage.Sky().Weather.ShadowsEnabled = false;
		const HdrImage lit = stage.Shot("lit air");
		stage.Sky().Weather.ShadowsEnabled = true;
		const HdrImage dark = stage.Shot("shaded air");
		double least = 1.0, most = 0.0;
		for (size_t index = 0; index < lit.Pixels.size(); ++index) {
			const double left = double(dark.Pixels[index].b) / std::max(double(lit.Pixels[index].b), 1e-6);
			least = std::min(least, left);
			most = std::max(most, left);
		}
		INFO("of the light of the air " << least << " to " << most << " is left");
		CHECK(MeanOf(lit) > 1.0);
		// What the rest of the sky sends stays, and beside a shadow there is all of it.
		CHECK(least < 0.75);
		CHECK(least > 0.1);
		CHECK(most > 0.97);
		CHECK(most < 1.01);
	}
	SECTION("none") {
		stage.Down(900.0, 1'500.0);
		stage.Sky().CloudLayer.Cover = 0.0f;
		stage.Sky().Weather.ShadowsEnabled = true;
		const HdrImage clear = stage.Shot("no clouds");
		stage.Sky().HasClouds = false;
		CHECK(DisplayError(clear, stage.Shot("no layer")) * 255.0f < 0.01f);
	}
}

TEST_CASE("the march through the clouds of a planet leaves no pattern", "[render][gpu][planet]") {
	// A step too long for a cloud meets it in one pixel and misses it in the next, and the picture has a grid
	// of dots. Worst is low cloud about the eye, some tens of metres deep, and there the wind of one frame is
	// far for the history too.
	CloudStage stage(320, 180);
	stage.Sky().CloudLayer.WindSpeed = 12.0f;
	const PlanetCloudRows shell = PlanetCloudRowsOf(stage.Sky(), stage.Sky().Planets.Bodies[0], {}, 5'000.0);
	const double base = shell.Heights.x, thick = shell.Heights.y;
	double whitest = 0.0, bluest = 255.0;
	const auto look = [&](const std::string &name, double metres, double speed, double time) {
		for (int frame = 0; frame < 40; ++frame) {
			stage.Sky().CloudTime = time + frame / 60.0;
			stage.Eye(metres, 0.5f);
			stage.View.CameraFrame.Position.X += float(speed * frame / 60.0);
			stage.Draw();
		}
		const HdrImage image = stage.Capture("image-export");
		image.Save("planetclouds pattern " + name);
		const double pattern = PatternOf(image, false), beside = PatternOf(image, true), mean = MeanOf(image);
		whitest = std::max(whitest, mean), bluest = std::min(bluest, mean);
		INFO(name << ": pattern " << pattern << " of 255, beside it " << beside << ", mean " << mean);
		CHECK(pattern < 0.1 + 1.6 * beside);
		WARN(name << ": pattern " << pattern << " of 255, beside it " << beside << ", mean " << mean);
	};
	for (int hour = 0; hour < 6; ++hour) {
		// The wind has brought other clouds by then.
		const double time = 5'000.0 + 700.0 * hour;
		const std::string at = " at " + std::to_string(int(time)) + " s";
		look("mist" + at, base + 0.08 * thick, 0.0, time);
		look("in flight" + at, base + 0.45 * thick, 50.0, time);
		look("under" + at, base - 0.6 * thick, 0.0, time);
	}
	stage.Move({0.0, 0.0, 0.0});
	stage.Down(1'500'000.0, 900'000.0);
	const HdrImage space = stage.Shot("pattern from space", 40);
	const double pattern = PatternOf(space, false), beside = PatternOf(space, true);
	INFO("from space: pattern " << pattern << " of 255, beside it " << beside);
	CHECK(pattern < 0.1 + 1.6 * beside);
	WARN("from space: pattern " << pattern << " of 255, beside it " << beside << ", mean " << MeanOf(space));
	// In clouds and between them, or it says nothing.
	CHECK(whitest - bluest > 30.0);
}

TEST_CASE("nothing jumps on a flight through the clouds of a planet", "[render][gpu][planet]") {
	// Over the ball that the sky pass draws, as a flat ground would come and go in it from far away.
	CloudStage stage(128, 128);
	// Close to one part in a hundred higher each time.
	constexpr int FRAMES = 1'400;
	for (const float up : {-1.35f, 0.35f}) {
		std::array<double, FRAMES + 1> means{};
		for (int frame = 0; frame <= FRAMES; ++frame) {
			stage.Sky().CloudTime = 5'000.0 + frame / 60.0;
			const double metres = 2.0 * std::pow(2'300'000.0 / 2.0, double(frame) / FRAMES);
			// As in a game, where the world's zero comes after the eye: 2,000 km from it no lens is exact.
			stage.Move({0.0, -std::floor(metres / 1'024.0) * 1'024.0, 0.0});
			stage.Eye(metres, up);
			means[size_t(frame)] = MeanOf(stage.Capture("image-export"));
		}
		// Looking down they are there to the last.
		stage.Sky().HasClouds = false;
		if (up < 0.0f) CHECK(means[FRAMES] - MeanOf(stage.Shot("top without clouds", 2)) > 1.0);
		// A step that its neighbours do not make.
		double most = 0.0, where = 0.0;
		for (int frame = 2; frame < FRAMES; ++frame) {
			const double step = means[size_t(frame)] - means[size_t(frame - 1)];
			const double before = means[size_t(frame - 1)] - means[size_t(frame - 2)];
			const double after = means[size_t(frame + 1)] - means[size_t(frame)];
			const double jump = std::min(std::abs(step - before), std::abs(step - after));
			if (jump > most) most = jump, where = 2.0 * std::pow(2'300'000.0 / 2.0, double(frame) / FRAMES);
		}
		INFO("looking " << up << " up: " << most << " of 255 at " << where << " m");
		CHECK(most < 1.5);
		WARN("largest jump of the mean: " << most << " of 255 at " << where << " m");
	}
}
