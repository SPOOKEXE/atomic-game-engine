// See RoundRiverPaint.hpp.

#include "RoundRiverPaint.hpp"

#include "resources/GpuHeap.hpp"

#include <engine/core/Log.hpp>
#include <engine/scene/planets/PlanetGround.hpp>

#include <algorithm>
#include <cmath>
#include <utility>

namespace engine::render {
	namespace {
		// Of the reach of a window: how far an eye goes from its middle before the next one is laid,
		// and how far from the eye rivers are painted. Together less than all of it.
		//@{
		constexpr double FAR_RIVERS_MOVED = 0.2;
		constexpr double FAR_RIVERS_FADE = 0.7;
		//@}
	}

	RoundRiverPaint::Bound RoundRiverPaint::Get(
		SDL_GPUDevice *device,
		SDL_GPUCommandBuffer *command,
		const scene::RoundGround::Body &body,
		const scene::PlanetPlace &from,
		uint64_t frame
	) {
		if (body.Land == nullptr || body.Land->AllRivers() == nullptr) return {};
		const double far = std::hypot(from[0], from[1], from[2]);
		// The squares of a table end there.
		const double reach = std::min(scene::RIVER_LAND, 0.25 * body.Radius);
		if (!(far > 0.0) || far - body.Radius > FAR_RIVERS_FADE * reach) return {};
		const scene::PlanetPlace up{from[0] / far, from[1] / far, from[2] / far};
		auto held =
			std::ranges::find_if(Grounds, [&](const auto &ground) { return ground->Land == body.Land; });
		if (held == Grounds.end()) {
			held = Grounds.insert(held, std::make_unique<Ground>());
			(*held)->Land = body.Land;
		}
		Ground &ground = **held;
		ground.Seen = frame;
		if (ground.Scope.Outstanding() > 0) ground.Scope.Poll();
		if (ground.Done.exchange(false, std::memory_order_acquire)) {
			if (ground.Rows != nullptr) gpu::ReleaseBuffer(device, std::exchange(ground.Rows, nullptr));
			ground.Window = std::move(ground.NextWindow);
			ground.Table = std::exchange(ground.Next, {});
			ground.Any = true, ground.Asked = false;
			if (!ground.Table.Words.empty()) {
				ground.Rows = SendTerrainWords(device, command, ground.Table.Words);
				if (ground.Rows == nullptr)
					ENGINE_WARN("terrain: no room for the rivers far off: {}", SDL_GetError());
				ground.Table.Words = {};
			}
		}
		const auto moved = [&] {
			const std::array<double, 2> off = ground.Window.To(up);
			return std::hypot(off[0], off[1]);
		};
		if (!ground.Asked && (!ground.Any || moved() > FAR_RIVERS_MOVED * reach)) {
			ground.Asked = true;
			water::RoundWater::Ball ball;
			ball.Radius = body.Radius;
			ball.HasSea = body.Land->Planet().HasSea;
			ball.Sea = double(body.Land->Planet().SeaLevel);
			ball.Land = body.Land;
			ground.Scope.Start("lay out far rivers", [&ground, ball, up, reach] {
				ground.NextWindow = water::LayRivers(ball, up, reach, water::RiverDetail::Lines);
				ground.Next = PackTerrainRivers(ground.NextWindow.Points, ground.NextWindow.Stretches);
				ground.NextWindow.Points = {}, ground.NextWindow.Stretches = {};
				ground.Done.store(true, std::memory_order_release);
			});
		}
		Bound bound;
		bound.Arriving = ground.Asked;
		// One that an eye has left behind says nothing of where it is now.
		if (ground.Rows == nullptr || moved() > (1.0 - FAR_RIVERS_FADE) * reach) return bound;
		bound.Rows = ground.Rows;
		bound.FirstEntry = ground.Table.FirstEntry, bound.FirstRow = ground.Table.FirstRow;
		bound.Narrowest = ground.Table.Narrowest;
		bound.Fades = float(FAR_RIVERS_FADE * reach);
		bound.Window = &ground.Window;
		return bound;
	}

	void RoundRiverPaint::Sweep(SDL_GPUDevice *device, uint64_t frame, uint64_t kept) {
		std::erase_if(Grounds, [&](const auto &ground) {
			// One that is being laid out is written to.
			const bool busy = ground->Asked && !ground->Done.load(std::memory_order_acquire);
			if (ground->Seen + kept >= frame || busy) return false;
			if (ground->Rows != nullptr) gpu::ReleaseBuffer(device, ground->Rows);
			return true;
		});
	}

	void RoundRiverPaint::Release(SDL_GPUDevice *device) {
		for (const auto &ground : Grounds)
			if (ground->Rows != nullptr) gpu::ReleaseBuffer(device, ground->Rows);
		Grounds.clear();
	}
}
