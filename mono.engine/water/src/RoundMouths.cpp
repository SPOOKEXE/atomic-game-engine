// See RoundMouths.hpp.

#include <engine/core/Profiling.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/scene/planets/PlanetMap.hpp>
#include <engine/scene/planets/PlanetRivers.hpp>
#include <engine/water/RiverChannels.hpp>
#include <engine/water/RoundMouths.hpp>
#include <engine/water/RoundRivers.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>

namespace engine::water {
	namespace {
		using scene::PlanetPlace;
		using scene::PlanetRivers;
		using Point = MouthCourse::Point;

		// Metres that a river stands over the still water where it hides that for sure, and from where on no
		// wave comes over it.
		constexpr double MOUTH_HIDES = 0.4, MOUTH_ABOVE = 1.8;
		// Metres up a river that it is looked for at most.
		constexpr double MOUTH_UPSTREAM = 3000.0;
		// How far to the sides there is water of a river, for each metre of its width. All of its own bed
		// has to lie within 0.45 of that.
		constexpr double MOUTH_ASIDE = 1.15;
		// Metres that a plume is wide to each side at its end for each it is long, and the power that it gets
		// so wide by.
		constexpr double MOUTH_SPREADS = 0.5, MOUTH_BLOOMS = 0.75;
		// Metres it goes out for each 0.55th power of what comes down in a second. The areas of plumes grow
		// with the 0.65th power of their catchments: Warrick and Fong, "Dispersal scaling from the world's
		// rivers", 2004.
		constexpr double MOUTH_PLUME = 190.0, MOUTH_GROWS = 0.55, MOUTH_LONGEST = 9000.0;
		// How far out its last three points are, and how much of the water there is its own.
		constexpr std::array<std::array<double, 2>, 3> MOUTH_FADES{{{0.12, 0.88}, {0.42, 0.45}, {1.0, 0.0}}};
		// Metres of water that a plume wants under it.
		constexpr double MOUTH_AFLOAT = 0.3;
		constexpr uint32_t NOWHERE = PlanetRivers::NOWHERE;

		double MouthDot(const PlanetPlace &a, const PlanetPlace &b) {
			return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
		}
		PlanetPlace MouthCross(const PlanetPlace &a, const PlanetPlace &b) {
			return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
		}
		PlanetPlace MouthUnit(const PlanetPlace &way) {
			const double length = std::sqrt(MouthDot(way, way));
			return {way[0] / length, way[1] / length, way[2] / length};
		}
		double MouthEase(double low, double high, double value) {
			const double share = std::clamp((value - low) / (high - low), 0.0, 1.0);
			return share * share * (3.0 - 2.0 * share);
		}

		// A window whose middle is a mouth, for its metres.
		RiverWindow MouthFrame(const RiverMouth &mouth, double radius) {
			RiverWindow frame;
			frame.Up = mouth.Way, frame.AxisX = mouth.AxisX, frame.AxisZ = mouth.AxisZ;
			frame.Radius = radius;
			return frame;
		}

		// A river from place to place, in metres of the frame of a mouth.
		struct MouthStep {
			double X = 0.0, Z = 0.0, Level = 0.0, Width = 0.0;
		};

		// Down from the mouth to where its course ends, which is some way out.
		std::vector<MouthStep>
		DownFrom(const PlanetRivers &rivers, const RiverMouth &mouth, const RiverWindow &frame) {
			std::vector<MouthStep> out;
			const std::span<const PlanetRivers::Node> nodes = rivers.Nodes();
			uint32_t at = mouth.Node;
			double share = mouth.Share;
			// None is longer than the drowned valley of the widest river.
			for (int cells = 0; cells < 8; ++cells) {
				const auto points = rivers.PointsFrom(at);
				const double from = share * PlanetRivers::POINTS;
				for (auto point = uint32_t(from) + 1; point <= PlanetRivers::POINTS; ++point) {
					const std::array<double, 2> place = frame.To(points[point].Way);
					out.push_back({place[0], place[1], points[point].Level, points[point].Width});
				}
				const PlanetRivers::Node &node = nodes[at];
				if (node.Into != NOWHERE)
					at = node.Into, share = double(node.There);
				else if (nodes[node.Next].Next != NOWHERE)
					at = node.Next, share = 0.0;
				else
					break;
			}
			return out;
		}

		// Up from the mouth, to where it stands `MOUTH_ABOVE` over it.
		std::vector<MouthStep>
		UpFrom(const PlanetRivers &rivers, const RiverMouth &mouth, const RiverWindow &frame) {
			std::vector<MouthStep> out;
			const std::span<const PlanetRivers::Node> nodes = rivers.Nodes();
			uint32_t at = mouth.Node;
			auto point = int32_t(std::ceil(mouth.Share * PlanetRivers::POINTS)) - 1;
			double way = 0.0;
			MouthStep last;
			while (way < MOUTH_UPSTREAM) {
				const auto points = rivers.PointsFrom(at);
				for (; point >= 0 && way < MOUTH_UPSTREAM; --point) {
					const std::array<double, 2> place = frame.To(points[size_t(point)].Way);
					const MouthStep step{
						place[0], place[1], points[size_t(point)].Level, points[size_t(point)].Width
					};
					way += std::hypot(step.X - last.X, step.Z - last.Z);
					out.push_back(step), last = step;
					if (step.Level > mouth.Level + MOUTH_ABOVE) return out;
				}
				const uint32_t before = nodes[at].Main;
				if (before == NOWHERE || nodes[before].Into != NOWHERE) return out;
				at = before, point = int32_t(PlanetRivers::POINTS) - 1;
			}
			return out;
		}

		// Where a river runs out of a lake: `down` it, or back into the lake.
		std::vector<MouthStep>
		OutOf(const PlanetRivers &rivers, const RiverMouth &mouth, const RiverWindow &frame, bool down) {
			std::vector<MouthStep> out;
			const auto points = rivers.PointsFrom(mouth.Node);
			const double at = mouth.Share * PlanetRivers::POINTS;
			for (int point = int(down ? std::floor(at) + 1.0 : std::ceil(at) - 1.0);
				 point >= 0 && point <= int(PlanetRivers::POINTS);
				 point += down ? 1 : -1) {
				const PlanetRivers::Point &here = points[size_t(point)];
				const std::array<double, 2> place = frame.To(here.Way);
				out.push_back({place[0], place[1], here.Level, here.Width});
				if (std::hypot(place[0], place[1]) > 3.0 * double(mouth.Width)) break;
			}
			return out;
		}

		// Metres that places lie off the straight line between two.
		double Strays(std::span<const MouthStep> steps, const Point &a, const Point &b) {
			const double x = b.X - a.X, z = b.Z - a.Z, square = std::max(x * x + z * z, 1.0e-6);
			double most = 0.0;
			for (const MouthStep &step : steps) {
				const double dx = step.X - a.X, dz = step.Z - a.Z;
				const double t = std::clamp((dx * x + dz * z) / square, 0.0, 1.0);
				most = std::max(most, std::hypot(dx - x * t, dz - z * t));
			}
			return most;
		}

		float MouthSmooth(float low, float high, float value) {
			const float share = std::clamp((value - low) / (high - low), 0.0f, 1.0f);
			return share * share * (3.0f - 2.0f * share);
		}
	}

	namespace {
		// How the sea stirs a plume, `MOUTH_STIRS` of water-mouth.glsl.
		struct Stir {
			float X, Z, Wide, Turns;
		};
		constexpr std::array<Stir, 6> MOUTH_STIRS{
			{{0.8829476f, 0.4694716f, 0.62f, 1.0f},
			 {-0.2272021f, 0.9738476f, 0.37f, -1.0f},
			 {0.6216100f, -0.7833269f, 0.21f, 2.0f},
			 {0.9950042f, 0.0998334f, 0.118f, -2.0f},
			 {0.3623578f, 0.9320391f, 0.066f, 3.0f},
			 {-0.7373937f, 0.6754632f, 0.037f, -4.0f}}
		};
		constexpr float MOUTH_STIRRED = 0.18f, MOUTH_TURN = 6.2831853f, MOUTH_CLOCK = MOUTH_TURN / 1024.0f;

		// Where the water at `x` and `z` lay before it was stirred.
		std::array<float, 2>
		Stirred(const RiverMouth &mouth, const MouthCourse &course, float x, float z, float seconds) {
			const Point &coast = course.Points[MouthCourse::COAST],
						&next = course.Points[MouthCourse::COAST + 1];
			const float wayX = next.X - coast.X, wayZ = next.Z - coast.Z;
			const float out = ((x - coast.X) * wayX + (z - coast.Z) * wayZ) / std::hypot(wayX, wayZ);
			const float grows = MouthSmooth(0.0f, 0.2f, out / mouth.Plume);
			if (grows <= 0.0f) return {x, z};
			for (const Stir &stir : MOUTH_STIRS) {
				const float wide = stir.Wide * mouth.Plume;
				const float by =
					grows * MOUTH_STIRRED * wide *
					std::sin(
						MOUTH_TURN / wide * (x * stir.X + z * stir.Z) + MOUTH_CLOCK * stir.Turns * seconds +
						MOUTH_TURN * mouth.Luck * (stir.Turns + 5.0f)
					);
				x -= stir.Z * by, z += stir.X * by;
			}
			return {x, z};
		}
	}

	MouthWater MouthWaterOf(
		const RiverMouth &mouth, const MouthCourse &course, float x, float z, std::optional<float> seconds
	) {
		const float speed = mouth.Speed;
		// The waves know nothing of it.
		const float away = std::sqrt(x * x + z * z);
		if (seconds) {
			const auto [toX, toZ] = Stirred(mouth, course, x, z, *seconds);
			x = toX, z = toZ;
		}
		MouthWater out;
		out.Silt = mouth.Silt;
		float covered = 0.0f, sum = 0.0f, onward = 0.0f, flowX = 0.0f, flowZ = 0.0f;
		for (size_t part = 0; part + 1 < MouthCourse::POINTS; ++part) {
			const Point &a = course.Points[part], &b = course.Points[part + 1];
			const float wayX = b.X - a.X, wayZ = b.Z - a.Z,
						square = std::max(wayX * wayX + wayZ * wayZ, 1.0e-4f);
			const float offX = x - a.X, offZ = z - a.Z;
			const float t = std::clamp((offX * wayX + offZ * wayZ) / square, 0.0f, 1.0f);
			const float leftX = offX - wayX * t, leftZ = offZ - wayZ * t;
			const float aside = std::sqrt(leftX * leftX + leftZ * leftZ) / (a.Half + (b.Half - a.Half) * t);
			// Out at sea it has no banks, and thins out all the way from its middle.
			const float even = part < MouthCourse::COAST	? 0.45f
							   : part == MouthCourse::COAST ? 0.45f - 0.35f * t
															: 0.1f;
			const float inside = 1.0f - MouthSmooth(even, 1.0f, aside);
			if (inside <= 0.0f) continue;
			const float own = (a.Own + (b.Own - a.Own) * t) * inside;
			out.Own = std::max(out.Own, own);
			if (part < MouthCourse::CROSSING) {
				covered = std::max(covered, inside);
				continue;
			}
			// Weighed, so that there is no edge where another part is the nearest.
			const float runs = own * own / std::sqrt(square);
			sum += own;
			flowX += wayX * runs, flowZ += wayZ * runs;
			const float along = part < MouthCourse::COAST
									? (float(part - MouthCourse::CROSSING) + t) /
										  float(MouthCourse::COAST - MouthCourse::CROSSING)
									: 1.0f;
			onward += own * along;
		}
		out.Waves = MouthSmooth(0.2f * course.Calms, course.Calms, away) * (1.0f - covered);
		if (sum > 0.0f) {
			out.FlowX = speed * flowX / sum, out.FlowZ = speed * flowZ / sum;
			out.Out = onward / sum * (1.0f - covered);
		}
		return out;
	}

	std::shared_ptr<const RoundMouths> RoundMouths::Of(
		const std::shared_ptr<const scene::PlanetGround> &land, double radius, bool hasSea, double sea
	) {
		if (land == nullptr || land->AllRivers() == nullptr || land->Map() == nullptr) return nullptr;
		// The water of a world is compiled each tick, and its level may go up and down with the rain.
		constexpr double STEP = 0.05;
		sea = hasSea ? std::round(sea / STEP) * STEP : 0.0;
		struct Kept {
			std::weak_ptr<const scene::PlanetGround> Land;
			double Radius = 0.0, Sea = 0.0;
			bool HasSea = false;
			std::weak_ptr<const RoundMouths> Mouths;
		};
		static std::mutex guard;
		static std::vector<Kept> kept;
		// Under the lock.
		const auto find = [&]() -> std::shared_ptr<const RoundMouths> {
			std::erase_if(kept, [](const Kept &one) { return one.Mouths.expired(); });
			for (const Kept &one : kept)
				if (one.Radius == radius && one.HasSea == hasSea && one.Sea == sea && one.Land.lock() == land)
					if (auto held = one.Mouths.lock()) return held;
			return nullptr;
		};
		{
			const std::scoped_lock lock(guard);
			if (auto held = find()) return held;
		}

		ENGINE_PROFILE_CAT("mouths of a planet", core::ProfileCategory::Terrain);
		auto made = std::make_shared<RoundMouths>();
		made->Land = land, made->Radius = radius;
		RoundWater::Ball ball;
		ball.Radius = radius, ball.HasSea = hasSea, ball.Sea = sea, ball.Land = land;
		const PlanetRivers &rivers = *land->AllRivers();
		const std::span<const PlanetRivers::Node> nodes = rivers.Nodes();
		const std::span<const scene::PlanetCell> cells = land->Map()->Cells();
		// Which rivers end in still water, and which start in it.
		std::vector<std::pair<uint32_t, bool>> ends;
		for (uint32_t at = 0; at < nodes.size(); ++at) {
			const PlanetRivers::Node &node = nodes[at];
			if (node.Next == NOWHERE) continue;
			const bool toLake = cells[nodes[node.Next].Cell].IsLake() && !cells[node.Cell].IsLake();
			const bool toSea = hasSea && double(node.Level) > sea && double(node.Ends) <= sea + RIVER_STILL;
			if (toLake || toSea) ends.emplace_back(at, false);
			if (cells[node.Cell].IsLake() && !cells[nodes[node.Next].Cell].IsLake())
				ends.emplace_back(at, true);
		}
		std::vector<RiverMouth> found(ends.size());
		parallel::Jobs::For(ends.size(), 32, [&](size_t begin, size_t end) {
			for (size_t which = begin; which < end; ++which) {
				const auto [at, drains] = ends[which];
				const auto points = rivers.PointsFrom(at);
				RiverMouth mouth;
				double before = RiverOver(ball, points[0].Way, points[0].Level, RIVER_IN_LAKE), run = 0.0;
				std::array<double, PlanetRivers::POINTS + 1> ways{};
				for (uint32_t point = 1; point <= PlanetRivers::POINTS; ++point) {
					PlanetPlace step;
					for (size_t axis = 0; axis < 3; ++axis)
						step[axis] = (points[point].Way[axis] - points[point - 1].Way[axis]) * radius;
					ways[point] = ways[point - 1] + std::sqrt(MouthDot(step, step));
				}
				for (uint32_t point = 1; point <= PlanetRivers::POINTS; ++point) {
					const PlanetRivers::Point &to = points[point], &from = points[point - 1];
					const double over = RiverOver(ball, to.Way, to.Level, RIVER_IN_LAKE);
					if ((before <= RIVER_STILL) != drains || (over > RIVER_STILL) != drains) {
						before = over;
						continue;
					}
					const double t =
						std::clamp(
							(before - RIVER_STILL) / std::max(std::abs(before - over), 1.0e-6), -1.0, 1.0
						) *
						(drains ? -1.0 : 1.0);
					// The river is a curve through its points. Where it leaves a lake the water ends across
					// that.
					const uint32_t above = nodes[at].Main;
					const PlanetRivers::Point past = point > 1 ? points[point - 2]
													 : above != NOWHERE && nodes[above].Into == NOWHERE
														 ? rivers.PointsFrom(above)[PlanetRivers::POINTS - 1]
														 : from;
					PlanetPlace way, along;
					for (size_t axis = 0; axis < 3; ++axis) {
						way[axis] = from.Way[axis] + (to.Way[axis] - from.Way[axis]) * t;
						along[axis] = drains ? past.Way[axis] - to.Way[axis] : to.Way[axis] - from.Way[axis];
					}
					mouth.Way = MouthUnit(way);
					mouth.AxisZ = MouthUnit(MouthCross(along, mouth.Way));
					mouth.AxisX = MouthCross(mouth.Way, mouth.AxisZ);
					// What it runs into reaches its shares of a lake only at the other point.
					const scene::PlanetLake lake = land->LakeAt(drains ? from.Way : to.Way);
					const double level = from.Level + (to.Level - from.Level) * t;
					mouth.Sea = hasSea && std::abs(level - sea) < 0.5 &&
								!(lake.Share > double(RIVER_IN_LAKE) && lake.Level > sea);
					mouth.Level = mouth.Sea ? sea : lake.Level;
					mouth.Width = float(from.Width + (to.Width - from.Width) * t);
					const double depth = from.Depth + (to.Depth - from.Depth) * t;
					mouth.Speed = float(from.Speed + (to.Speed - from.Speed) * t);
					// That of the way before it too, for this one may have got level by now.
					double slope = 0.0;
					for (uint32_t part = point > 1 ? point - 1 : point; part <= point; ++part)
						slope = std::max(
							slope,
							(points[part - 1].Level - points[part].Level) /
								std::max(ways[part] - ways[part - 1], 0.1)
						);
					mouth.Rapids = drains ? 0.0f : RapidsOf(float(slope), mouth.Speed, float(depth));
					run = ways[point - 1] + (ways[point] - ways[point - 1]) * t;
					const auto [starts, ends_] = RiverSiltFrom(ball, at);
					mouth.Silt = float(starts + (ends_ - starts) * run / std::max(ways.back(), 1.0));
					mouth.Luck = float(at * 2654435769u) / 4294967296.0f;
					mouth.Node = at, mouth.Share = (point - 1 + t) / PlanetRivers::POINTS;
					// Two thirds of it, for the bed is a bow.
					const double comes = 0.67 * double(mouth.Width) * depth * double(mouth.Speed);
					mouth.Plume = float(std::clamp(
						MOUTH_PLUME * std::pow(comes, MOUTH_GROWS) *
							(0.12 + 0.88 * MouthEase(0.04, 0.5, double(mouth.Silt))),
						3.0 * double(mouth.Width),
						std::min(MOUTH_LONGEST, 0.03 * radius)
					));
					// The lake feels no more of it than that it goes there.
					if (drains) {
						mouth.Speed = -std::max(mouth.Speed, 1.0e-3f), mouth.Plume = 7.0f * mouth.Width;
						const double part = t * RIVER_PARTS;
						mouth.Leaves = float(
							std::max((std::floor(part) + 1.0 - part) / RIVER_PARTS, 0.1 / RIVER_PARTS) *
							(ways[point] - ways[point - 1])
						);
						mouth.Falls = float(std::clamp(
							(from.Level - to.Level) / std::max(ways[point] - ways[point - 1], 0.1), 0.0, 1.0
						));
						// Its `More` in the shader has the fall there.
						mouth.Luck = 0.0f;
					}
					break;
				}
				if (mouth.Width > 0.0f) {
					const RiverWindow frame = MouthFrame(mouth, radius);
					double off = 0.0;
					for (const MouthStep &step :
						 drains ? OutOf(rivers, mouth, frame, true) : UpFrom(rivers, mouth, frame))
						off = std::max(off, std::hypot(step.X, step.Z));
					double down = 0.0;
					for (const MouthStep &step :
						 drains ? OutOf(rivers, mouth, frame, false) : DownFrom(rivers, mouth, frame))
						down = std::max(down, std::hypot(step.X, step.Z));
					// To the sides it may stray by as much as it goes on.
					mouth.Reach = float(
						std::max(1.5 * off, down + (1.0 + MOUTH_SPREADS) * double(mouth.Plume)) +
						2.0 * MOUTH_ASIDE * double(mouth.Width) + 300.0
					);
				}
				found[which] = mouth;
			}
		});
		std::erase_if(found, [](const RiverMouth &mouth) { return !(mouth.Width > 0.0f); });
		if (found.empty()) return nullptr;
		made->Mouths = std::move(found);
		made->Courses = std::vector<Course>(made->Mouths.size());

		double widest = 0.0;
		made->Places.reserve(made->Mouths.size());
		for (const RiverMouth &mouth : made->Mouths)
			made->Places.push_back({float(mouth.Way[0]), float(mouth.Way[1]), float(mouth.Way[2])});
		for (const RiverMouth &mouth : made->Mouths)
			widest = std::max(widest, double(mouth.Reach) / radius);
		made->Box = 2.0 * widest;
		for (uint32_t at = 0; at < made->Mouths.size(); ++at) {
			const RiverMouth &mouth = made->Mouths[at];
			const double reach = double(mouth.Reach) / radius;
			PlanetPlace low = mouth.Way, high = mouth.Way;
			for (size_t axis = 0; axis < 3; ++axis)
				low[axis] -= reach, high[axis] += reach;
			const auto from = made->BoxOf(low), to = made->BoxOf(high);
			for (int32_t x = from[0]; x <= to[0]; ++x)
				for (int32_t y = from[1]; y <= to[1]; ++y)
					for (int32_t z = from[2]; z <= to[2]; ++z)
						made->Near.push_back({{x, y, z}, at});
		}
		std::ranges::sort(made->Near);
		const std::scoped_lock lock(guard);
		if (auto held = find()) return held;
		kept.push_back({land, radius, sea, hasSea, made});
		return made;
	}

	std::array<int32_t, 3> RoundMouths::BoxOf(const PlanetPlace &way) const {
		std::array<int32_t, 3> box;
		for (size_t axis = 0; axis < 3; ++axis)
			box[axis] = int32_t(std::floor(way[axis] / Box));
		return box;
	}

	const MouthCourse &RoundMouths::CourseOf(size_t mouth) const {
		Course &course = Courses[mouth];
		std::call_once(course.Once, [&] {
			course.Made = Lay(Mouths[mouth]);
			course.Ready.store(true, std::memory_order_release);
		});
		return course.Made;
	}

	const MouthCourse *RoundMouths::CourseSoon(size_t mouth) const {
		Course &course = Courses[mouth];
		if (course.Ready.load(std::memory_order_acquire)) return &course.Made;
		if (!std::exchange(course.Asked, true))
			Laying.Start("lay out a mouth", [this, mouth] { (void)CourseOf(mouth); });
		Laying.Poll();
		return nullptr;
	}

	MouthCourse RoundMouths::Lay(const RiverMouth &mouth) const {
		const PlanetRivers &rivers = *Land->AllRivers();
		const RiverWindow frame = MouthFrame(mouth, Radius);
		const bool drains = mouth.Speed < 0.0f;
		const std::vector<MouthStep> up =
			drains ? OutOf(rivers, mouth, frame, true) : UpFrom(rivers, mouth, frame);
		std::vector<MouthStep> down =
			drains ? OutOf(rivers, mouth, frame, false) : DownFrom(rivers, mouth, frame);
		const double width = double(mouth.Width), aside = MOUTH_ASIDE * width;
		MouthCourse course;
		std::array<Point, MouthCourse::POINTS> &points = course.Points;
		const auto pointOf = [&](const MouthStep &step, double own) {
			return Point{
				float(step.X), float(step.Z), float(MOUTH_ASIDE * std::max(step.Width, width)), float(own)
			};
		};
		points[MouthCourse::CROSSING] = pointOf({0.0, 0.0, mouth.Level, width}, 1.0);

		// Up the river. It is its own there, but for what the still water shows of itself under it.
		size_t hides = 0;
		while (hides + 1 < up.size() && up[hides].Level < mouth.Level + MOUTH_HIDES)
			++hides;
		const MouthStep behind{-std::max(width, 10.0), 0.0, mouth.Level, width};
		points[1] = pointOf(up.empty() ? behind : up[hides], 1.0);
		points[0] = pointOf(up.empty() ? behind : up.back(), 1.0);
		const std::span<const MouthStep> above(up);
		points[1].Half +=
			float(2.2 * Strays(above.first(std::min(hides + 1, up.size())), points[2], points[1]));
		points[0].Half +=
			float(2.2 * Strays(above.subspan(std::min(hides, up.size())), points[1], points[0]));

		// Down to where there is land on neither side of it.
		const auto depthAt = [&](double x, double z) {
			return mouth.Level - Land->HeightAt(frame.WayAt(x, z), 4.0);
		};
		if (down.empty()) down.push_back({std::max(width, 10.0), 0.0, mouth.Level, width});
		// Its points may be a hundred metres apart.
		const double close = std::max(width, 8.0);
		std::vector<MouthStep> finer;
		for (MouthStep from; const MouthStep &to : down) {
			const auto parts =
				int(std::min(std::ceil(std::hypot(to.X - from.X, to.Z - from.Z) / close), 32.0));
			for (int part = 1; part < parts; ++part) {
				const double t = double(part) / parts;
				finer.push_back(
					{from.X + (to.X - from.X) * t,
					 from.Z + (to.Z - from.Z) * t,
					 mouth.Level,
					 std::max(from.Width, width)}
				);
			}
			finer.push_back(to), from = to;
		}
		down = std::move(finer);
		size_t ends = down.size() - 1;
		for (size_t at = 0; at < down.size(); ++at) {
			const MouthStep before = at > 0 ? down[at - 1] : MouthStep{};
			const double x = down[at].X - before.X, z = down[at].Z - before.Z;
			const double out = (0.8 * width + 12.0) / std::max(std::hypot(x, z), 1.0e-3);
			if (depthAt(down[at].X - z * out, down[at].Z + x * out) > MOUTH_AFLOAT &&
				depthAt(down[at].X + z * out, down[at].Z - x * out) > MOUTH_AFLOAT) {
				ends = at;
				break;
			}
		}
		const MouthStep last = ends > 0 ? down[ends - 1] : MouthStep{};
		double x = down[ends].X, z = down[ends].Z;
		double heading = std::atan2(z - last.Z, x - last.X);
		points[MouthCourse::COAST] = pointOf(down[ends], 1.0);
		const std::span<const MouthStep> drowned = std::span<const MouthStep>(down).first(ends + 1);
		// The one of its bends that is furthest out.
		size_t bend = ends / 2;
		double most = 0.0;
		for (size_t at = 0; at < ends; ++at)
			if (const double off = Strays(drowned.subspan(at, 1), points[2], points[4]); off > most)
				most = off, bend = at;
		points[3] =
			ends > 0 ? pointOf(down[bend], 1.0) : pointOf({0.5 * x, 0.5 * z, mouth.Level, width}, 1.0);
		points[3].Half += float(
			2.2 * std::max(
					  Strays(drowned.first(ends > 0 ? bend + 1 : 0), points[2], points[3]),
					  Strays(drowned.subspan(ends > 0 ? bend : 0), points[3], points[4])
				  )
		);

		// Out over the sea. Moving water leans to the right of its way in the north and to the left in the
		// south, and what comes from a coast then goes along that.
		constexpr int STEPS = 24, EACH = 8;
		const double length = double(mouth.Plume), step = length / STEPS;
		const double leans = MouthEase(0.0, 0.1, std::abs(mouth.Way[1])) * (mouth.Way[1] < 0.0 ? -1.0 : 1.0);
		// X, the way up and Z are a right hand, so from X toward Z is to the right.
		const double drifts = drains ? 0.0 : leans * 1.1 / STEPS;
		// Clear water is lost in clear water on the way to the coast. It would lie there as a dark spot with
		// an edge.
		const double earth = drains ? 1.0 : MouthEase(0.05, 0.35, double(mouth.Silt)),
					 shows = 0.03 + 0.97 * earth;
		points[MouthCourse::COAST - 1].Own = float(0.3 + 0.7 * earth);
		points[MouthCourse::COAST].Own = float(0.06 + 0.94 * earth);
		size_t next = MouthCourse::COAST + 1;
		for (int at = 1; at <= STEPS; ++at) {
			heading += drifts;
			// The way that is nearest to it with water on.
			double best = heading, least = -1.0e9;
			const double looks = std::max(3.0 * step, width);
			for (int turn = 0; turn < 2 * EACH + 1; ++turn) {
				const double by = (turn % 2 != 0 ? 1.0 : -1.0) * double((turn + 1) / 2) * 0.16;
				const double way = heading + by;
				double deep = 1.0e9;
				for (const double far : {0.35, 1.0})
					deep = std::min(
						deep, depthAt(x + std::cos(way) * looks * far, z + std::sin(way) * looks * far)
					);
				const double worth = std::min(deep, MOUTH_AFLOAT) * 100.0 - std::abs(by);
				if (worth > least) least = worth, best = way;
				if (deep >= MOUTH_AFLOAT) break;
			}
			heading += std::clamp(best - heading, -0.35, 0.35);
			x += std::cos(heading) * step, z += std::sin(heading) * step;
			const auto &[share, own] = MOUTH_FADES[next - MouthCourse::COAST - 1];
			if (double(at) / STEPS + 1.0e-6 < share) continue;
			points[next++] = {
				float(x),
				float(z),
				float(aside + MOUTH_SPREADS * std::pow(share, MOUTH_BLOOMS) * length),
				float(own * shows)
			};
			if (next == points.size()) break;
		}
		course.Calms = float(std::clamp(3.0 * width, 30.0, 220.0));
		return course;
	}

	RoundMouths::Still
	RoundMouths::At(const PlanetPlace &way, double level, std::optional<float> seconds) const {
		Still out;
		const std::array<int32_t, 3> box = BoxOf(way);
		float none = 1.0f, weighs = 0.0f, onward = 0.0f, silt = 0.0f;
		for (auto at = std::ranges::lower_bound(Near, Boxed{box, 0}); at != Near.end() && at->Box == box;
			 ++at) {
			const RiverMouth &mouth = Mouths[at->Mouth];
			if (std::abs(mouth.Level - level) > 0.06) continue;
			const PlanetPlace off{way[0] - mouth.Way[0], way[1] - mouth.Way[1], way[2] - mouth.Way[2]};
			const double reach = double(mouth.Reach) / Radius;
			if (MouthDot(off, off) > reach * reach) continue;
			const std::array<double, 2> place = MouthFrame(mouth, Radius).To(way);
			const MouthWater here =
				MouthWaterOf(mouth, CourseOf(at->Mouth), float(place[0]), float(place[1]), seconds);
			out.Near = true;
			out.Waves = std::min(out.Waves, here.Waves);
			none *= 1.0f - here.Own;
			// Where all of the water is one's own, what others bring there counts for nothing.
			const float weight = here.Own / (1.01f - here.Own);
			weighs += weight, silt += weight * here.Silt, onward += weight * here.Out;
			for (size_t axis = 0; axis < 3; ++axis) {
				float &flow = axis == 0 ? out.Flow.X : axis == 1 ? out.Flow.Y : out.Flow.Z;
				flow +=
					weight *
					float(mouth.AxisX[axis] * double(here.FlowX) + mouth.AxisZ[axis] * double(here.FlowZ));
			}
		}
		if (weighs > 0.0f) {
			out.Own = 1.0f - none, out.Silt = silt / weighs, out.Out = onward / weighs;
			out.Flow = out.Flow / weighs;
		}
		return out;
	}
}
