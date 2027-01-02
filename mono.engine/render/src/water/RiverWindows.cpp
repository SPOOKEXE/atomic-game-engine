// See RiverWindows.hpp.

#include "RiverWindows.hpp"

#include <engine/core/FrameGraph.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/scene/planets/PlanetGround.hpp>

#include <algorithm>
#include <cmath>
#include <utility>

namespace engine::render {
	namespace {
		// Metres that a window reaches past what one eye sees of rivers, so that the eye may move.
		constexpr double RIVER_WINDOW_MORE = 2048.0;
		// The share of its reach that an eye goes from the middle before the next one is laid.
		constexpr double RIVER_WINDOW_MOVED = 1.0 / 3.0;
		// Frames that a window nobody looks at is kept.
		constexpr uint64_t RIVER_KEPT_FRAMES = 600;

		glm::dvec3 RiverPlaceOf(const scene::PlanetPlace &place) {
			return {place[0], place[1], place[2]};
		}

		RoundAnchor RiverAnchorOf(const water::RiverWindow &window) {
			RoundAnchor anchor;
			anchor.AxisX = RiverPlaceOf(window.AxisX);
			anchor.Up = RiverPlaceOf(window.Up);
			anchor.AxisZ = RiverPlaceOf(window.AxisZ);
			return anchor;
		}

		// Whether both have the same rivers.
		bool SameRivers(const water::RoundWater::Ball &a, const water::RoundWater::Ball &b) {
			return a.Land == b.Land && a.HasSea == b.HasSea && a.Sea == b.Sea && a.Radius == b.Radius;
		}

		// The rivers of `window` as the one body of a world.
		void RiverSetOf(const water::RiverWindow &window, WaterSet &set) {
			water::CompiledWater body;
			body.Settings.Shape = scene::WaterShape::River;
			body.Rivers = window.Channels;
			body.Bounds = window.Channels->Bounds();
			// What is far from the eye has sunk under its level, over the ball.
			body.Bounds.Minimum.Y -= float(2.0 * window.Reach * window.Reach / window.Radius);
			WaterDraw draw;
			draw.Kind = WaterKind::River;
			draw.Bounds = body.Bounds;
			WaterRiver river;
			river.Channels = window.Channels;
			river.Rows.resize(window.Channels->Pieces().size(), WaterRiver::ABSENT);
			river.Sinks = float(0.5 / window.Radius);
			set.Field.Bodies.push_back(std::move(body));
			set.Bodies.push_back(draw);
			set.Waves.emplace_back();
			set.Rivers.push_back(std::move(river));
		}
	}

	RiverWindows::~RiverWindows() {
		for (const std::unique_ptr<Ground> &ground : Grounds)
			if (ground->Shown != nullptr) Water.Release(ground->Shown->Set);
	}

	std::optional<RiverView> RiverWindows::ViewOf(
		SDL_GPUCommandBuffer *command,
		const RoundSeas &seas,
		const RoundSeaView &view,
		const WaterWakes &wakes,
		uint32_t count,
		uint64_t frame
	) {
		const water::RoundWater::Ball &ball = seas.Water->Balls[view.Ball];
		if (ball.Land == nullptr || ball.Land->AllRivers() == nullptr) return std::nullopt;
		auto held =
			std::ranges::find_if(Grounds, [&](const auto &ground) { return SameRivers(ground->Ball, ball); });
		if (held == Grounds.end()) {
			if (command == nullptr) return std::nullopt;
			held = Grounds.insert(held, std::make_unique<Ground>());
			(*held)->Ball = ball;
		}
		Ground &ground = **held;
		ground.Seen = frame;
		const scene::PlanetPlace up{view.Up.x, view.Up.y, view.Up.z};
		if (command != nullptr) {
			if (ground.Scope.Outstanding() > 0) ground.Scope.Poll();
			if (ground.Done.exchange(false, std::memory_order_acquire)) {
				if (ground.Shown != nullptr) Water.Release(ground.Shown->Set);
				ground.Shown = std::move(ground.Next);
			}
			const auto moved = [&] {
				const std::array<double, 2> off = ground.Shown->Window.To(up);
				return std::hypot(off[0], off[1]) > RIVER_WINDOW_MOVED * ground.Shown->Window.Reach;
			};
			if (ground.Next == nullptr && (ground.Shown == nullptr || moved())) {
				ground.Next = std::make_unique<Laid>();
				ground.Scope.Start("lay out rivers", [&ground, up] {
					Laid &laid = *ground.Next;
					// The one shown stays until this one is done.
					laid.Window = water::LayRivers(
						ground.Ball,
						up,
						double(OCEAN_REACH_METRES) + RIVER_WINDOW_MORE,
						water::RiverDetail::Channels,
						ground.Shown != nullptr ? &ground.Shown->Window : nullptr
					);
					if (laid.Window.Channels != nullptr) RiverSetOf(laid.Window, laid.Set);
					ground.Done.store(true, std::memory_order_release);
				});
			}
		}
		if (ground.Shown == nullptr || ground.Shown->Window.Channels == nullptr) return std::nullopt;
		const water::RiverWindow &window = ground.Shown->Window;
		WaterSet &set = ground.Shown->Set;
		const std::array<double, 2> at = window.To(up);
		if (std::hypot(at[0], at[1]) > window.Reach ||
			view.Altitude > double(window.Channels->Bounds().Maximum.Y + OCEAN_REACH_METRES))
			return std::nullopt;

		// For what a view sees the window is level at the eye, and lies lower the further from it.
		const RoundAnchor middle = RiverAnchorOf(window);
		RoundAnchor here = middle;
		CarrySeaAnchor(here, view.Up);
		glm::dmat4 toWorld(glm::dmat3(here.AxisX, here.Up, here.AxisZ));
		toWorld[3] = glm::dvec4(
			RiverPlaceOf(ball.Middle) + here.Up * ball.Radius - here.AxisX * at[0] - here.AxisZ * at[1], 1.0
		);
		const glm::mat4 level(glm::dmat4(view.Matrix) * glm::inverse(view.ToWorld) * toWorld);
		const core::Vector3 eye{float(at[0]), float(view.Altitude), float(at[1])};
		if (command != nullptr && !Water.UploadSections(command, set, level, eye, frame)) return std::nullopt;

		RiverView out{
			.Set = &set, .View = view.View, .Rows = view.Rows, .Sight = {level, eye, false}, .Seen = {}
		};
		WaterBodyRow &row = set.Bodies.front().Row;
		row = seas.Looks[ball.LakeDress].Row;
		row.Place = glm::vec4(0.0f);
		row.Extent = {
			1.0f,
			1.0f,
			std::clamp(seas.Water->Dresses[ball.LakeDress].Settings.ShoreFade, 0.0f, 1.0e6f),
			float(WaterKind::River)
		};
		// The wind raises no waves on it.
		row.Flow.w = 0.0f;
		row.Wind = glm::vec4(0.0f);
		out.Seen = SeenOf(set, out.Sight);
		if (out.Seen.Runs.empty() || out.Seen.Runs.front().empty()) return std::nullopt;
		size_t shown = 0;
		for (const auto &run : out.Seen.Runs.front())
			shown += run.Steps;
		core::FrameGraph::Count("planet.rivers", core::ProfileCategory::Terrain, double(shown));

		const RoundAnchor &anchor = seas.Anchors[view.Ball];
		const glm::dmat3 back = glm::transpose(glm::dmat3(anchor.AxisX, anchor.Up, anchor.AxisZ));
		out.Rows.LakeX = glm::vec4(glm::vec3(back * middle.AxisX), float(window.Pattern[0]));
		out.Rows.LakeZ = glm::vec4(glm::vec3(back * middle.AxisZ), float(window.Pattern[1]));
		out.Rows.Window = glm::vec4(glm::vec3(back * ((middle.Up - anchor.Up) * ball.Radius)), 0.0f);
		out.Rows.Reach = {1.0e9f, 0.0f, 0.0f, seas.GroundCell};
		out.Rows.Wind = RoundWindOf(seas, view, ball.LakeDress);
		out.Wakes = WakesFrom(ball, middle, wakes, count);
		return out;
	}

	std::optional<water::RiverSpot>
	RiverWindows::SpotAt(const RoundSeas &seas, const core::Vector3 &eye) const {
		const water::RoundWater::Ball &ball = seas.Water->Nearest(eye);
		const auto held =
			std::ranges::find_if(Grounds, [&](const auto &ground) { return SameRivers(ground->Ball, ball); });
		if (held == Grounds.end() || (*held)->Shown == nullptr) return std::nullopt;
		const water::RiverWindow &window = (*held)->Shown->Window;
		if (window.Channels == nullptr) return std::nullopt;
		const glm::dvec3 up = glm::normalize(glm::dvec3(eye.X, eye.Y, eye.Z) - RiverPlaceOf(ball.Middle));
		const std::array<double, 2> at = window.To({up.x, up.y, up.z});
		if (std::hypot(at[0], at[1]) > window.Reach) return std::nullopt;
		return window.Channels->At(float(at[0]), float(at[1]));
	}

	bool RiverWindows::Arriving() const {
		return std::ranges::any_of(Grounds, [](const auto &ground) { return ground->Next != nullptr; });
	}

	void RiverWindows::Sweep(uint64_t frame) {
		std::erase_if(Grounds, [&](const auto &ground) {
			// One that is being laid out is written to.
			const bool busy = ground->Next != nullptr && !ground->Done.load(std::memory_order_acquire);
			if (ground->Seen + RIVER_KEPT_FRAMES >= frame || busy) return false;
			if (ground->Shown != nullptr) Water.Release(ground->Shown->Set);
			return true;
		});
	}
}
