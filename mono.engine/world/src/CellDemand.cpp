#include <engine/world/CellDemand.hpp>

#include <algorithm>
#include <cmath>
#include <tuple>

namespace engine::world {

	namespace {
		// Samples along a lookahead path. A path longer than this many half
		// cells is followed more coarsely rather than for longer.
		constexpr int LOOKAHEAD_SAMPLES = 16;

		bool FiniteVector(const core::Vector3 &value) {
			return std::isfinite(value.X) && std::isfinite(value.Y) && std::isfinite(value.Z);
		}

		bool UsableRange(float value) {
			return std::isfinite(value) && value >= 0.0f && value <= cell_limits::RANGE;
		}

		bool Usable(const InterestSource &source, uint64_t tick) {
			return source.ExpiryTick >= tick && FiniteVector(source.Position) &&
				   FiniteVector(source.HalfExtent) && source.HalfExtent.X >= 0.0f &&
				   source.HalfExtent.Y >= 0.0f && source.HalfExtent.Z >= 0.0f &&
				   source.HalfExtent.X <= cell_limits::RANGE && source.HalfExtent.Y <= cell_limits::RANGE &&
				   source.HalfExtent.Z <= cell_limits::RANGE && FiniteVector(source.Velocity) &&
				   UsableRange(source.HorizonSeconds) && UsableRange(source.NearRange) &&
				   UsableRange(source.EnterRange) && UsableRange(source.LeaveRange) &&
				   FiniteVector(source.Forward) && std::isfinite(source.ConeCosine);
		}

		// Distance from a box to the source's volume when that is moved to `at`.
		float DistanceFrom(const core::AABB &bounds, const core::Vector3 &at, const core::Vector3 &half) {
			const core::AABB grown{bounds.Minimum - half, bounds.Maximum + half};
			return std::sqrt(DistanceSquaredTo(grown, at));
		}

		// Whether any part of a box's bounding sphere is inside the view cone.
		bool InCone(const core::AABB &bounds, const InterestSource &source) {
			if (source.ConeCosine <= -1.0f) return true;
			const core::Vector3 offset = bounds.Centre() - source.Position;
			const float distance = offset.Magnitude();
			const float radius = (bounds.Size() * 0.5f).Magnitude();
			if (distance <= radius) return true;
			const float cosine = std::clamp(offset.Dot(source.Forward) / distance, -1.0f, 1.0f);
			const float slack = std::asin(std::clamp(radius / distance, 0.0f, 1.0f));
			return std::acos(cosine) <= std::acos(std::clamp(source.ConeCosine, -1.0f, 1.0f)) + slack;
		}
	}

	const char *Describe(CellPolicy policy) {
		switch (policy) {
		case CellPolicy::Streamed:
			return "streamed";
		case CellPolicy::AlwaysLoaded:
			return "always loaded";
		case CellPolicy::PresentationOnly:
			return "presentation only";
		}
		return "?";
	}

	const char *Describe(CellSimulation simulation) {
		switch (simulation) {
		case CellSimulation::Automatic:
			return "automatic";
		case CellSimulation::AlwaysSimulate:
			return "always simulate";
		case CellSimulation::SuspendWhenEmpty:
			return "suspend when empty";
		case CellSimulation::PersistAndUnload:
			return "persist and unload";
		case CellSimulation::OfflineAdvance:
			return "offline advance";
		}
		return "?";
	}

	const char *Describe(InterestKind kind) {
		switch (kind) {
		case InterestKind::AlwaysLoaded:
			return "always loaded";
		case InterestKind::Character:
			return "character";
		case InterestKind::Travel:
			return "travel";
		case InterestKind::Portal:
			return "portal";
		case InterestKind::Script:
			return "script";
		case InterestKind::Camera:
			return "camera";
		case InterestKind::Audio:
			return "audio";
		case InterestKind::StudioPreview:
			return "studio preview";
		}
		return "?";
	}

	const char *Describe(CellPriority priority) {
		switch (priority) {
		case CellPriority::JoinCritical:
			return "join critical";
		case CellPriority::Gameplay:
			return "gameplay";
		case CellPriority::Travel:
			return "travel";
		case CellPriority::NearSafety:
			return "near safety";
		case CellPriority::PortalView:
			return "portal view";
		case CellPriority::CameraVisible:
			return "camera visible";
		case CellPriority::Audible:
			return "audible";
		case CellPriority::Speculative:
			return "speculative";
		}
		return "?";
	}

	CellDemand &CellDemandResolver::RowFor(
		uint32_t cell, std::span<const DeclaredCell> cells, std::vector<CellDemand> &out
	) {
		Slot &slot = Slots[cell];
		if (slot.Epoch != Epoch) {
			slot = {Epoch, static_cast<uint32_t>(out.size())};
			CellDemand row;
			row.Cell = cell;
			row.Distance = std::numeric_limits<float>::max();
			row.PriorityBias = cells[cell].PriorityBias;
			out.push_back(row);
		}
		return out[slot.Row];
	}

	DemandReport CellDemandResolver::Resolve(
		const CellGrid &grid,
		const CellIndex &index,
		std::span<const DeclaredCell> cells,
		std::span<const InterestSource> sources,
		std::span<const DirectDemand> direct,
		std::span<const uint8_t> wanted,
		uint64_t tick,
		std::vector<CellDemand> &out
	) {
		DemandReport report;
		out.clear();
		if (cells.empty() || !grid.IsValid()) return report;
		if (Slots.size() < cells.size()) Slots.resize(cells.size());
		if (++Epoch == 0) {
			std::fill(Slots.begin(), Slots.end(), Slot{});
			Epoch = 1;
		}

		const auto add =
			[&](uint32_t cell, InterestKind kind, CellNeed needs, CellPriority priority, float distance) {
				CellDemand &row = RowFor(cell, cells, out);
				row.Needs = row.Needs | needs;
				row.Reasons |= 1u << static_cast<uint32_t>(kind);
				if (row.Sources < std::numeric_limits<uint16_t>::max()) row.Sources++;
				if (priority < row.Class) {
					row.Class = priority;
					row.Distance = distance;
				} else if (priority == row.Class) {
					row.Distance = std::min(row.Distance, distance);
				}
			};

		for (const DirectDemand &demand : direct)
			if (demand.Cell < cells.size())
				add(demand.Cell, demand.Kind, demand.Needs, demand.Class, demand.Distance);

		// The most urgent sources survive the limit, and the name settles a tie,
		// so which ones are refused does not depend on the order they came in.
		SourceOrder.clear();
		for (uint32_t position = 0; position < sources.size(); ++position) {
			if (Usable(sources[position], tick))
				SourceOrder.push_back(position);
			else
				report.RefusedSources++;
		}
		if (SourceOrder.size() > cell_limits::INTEREST_SOURCES) {
			std::sort(SourceOrder.begin(), SourceOrder.end(), [&](uint32_t left, uint32_t right) {
				const InterestSource &first = sources[left];
				const InterestSource &second = sources[right];
				if (first.Class != second.Class) return first.Class < second.Class;
				return first.Name.Text() < second.Name.Text();
			});
			report.RefusedSources +=
				static_cast<uint32_t>(SourceOrder.size() - cell_limits::INTEREST_SOURCES);
			SourceOrder.resize(cell_limits::INTEREST_SOURCES);
		}

		for (const uint32_t position : SourceOrder) {
			const InterestSource &source = sources[position];
			core::Vector3 ahead = source.Velocity * source.HorizonSeconds;
			const float length = ahead.Magnitude();
			if (!std::isfinite(length)) {
				report.RefusedSources++;
				continue;
			}
			if (length > cell_limits::RANGE) ahead = ahead * (cell_limits::RANGE / length);
			const float edge = std::min({grid.Size.X, grid.Size.Y, grid.Size.Z});
			const int samples =
				length <= 0.0f
					? 0
					: std::clamp(
						  static_cast<int>(std::ceil(std::min(length, cell_limits::RANGE) / (edge * 0.5f))),
						  1,
						  LOOKAHEAD_SAMPLES
					  );

			float reach = std::max({source.NearRange, source.EnterRange, source.LeaveRange});
			const auto spanAt = [&](float range) {
				const core::Vector3 margin{range, range, range};
				core::AABB box{
					source.Position - source.HalfExtent - margin, source.Position + source.HalfExtent + margin
				};
				if (samples > 0) {
					box.Minimum.X += std::min(ahead.X, 0.0f);
					box.Minimum.Y += std::min(ahead.Y, 0.0f);
					box.Minimum.Z += std::min(ahead.Z, 0.0f);
					box.Maximum.X += std::max(ahead.X, 0.0f);
					box.Maximum.Y += std::max(ahead.Y, 0.0f);
					box.Maximum.Z += std::max(ahead.Z, 0.0f);
				}
				return grid.ClampedSpanOf(box);
			};

			// A range over too many cells is shortened, not cut off in
			// coordinate order, so what is dropped is always the far edge.
			Candidates.clear();
			bool clipped = false;
			while (!index.Query(spanAt(reach), Candidates, cell_limits::CELLS_PER_SOURCE)) {
				Candidates.clear();
				clipped = true;
				reach *= 0.75f;
				if (reach < edge) break;
			}
			if (clipped) report.ClippedSources++;

			for (const uint32_t cell : Candidates) {
				if (cell >= cells.size()) continue;
				const core::AABB bounds = grid.BoundsOf(cells[cell].Coordinate);
				const float here = DistanceFrom(bounds, source.Position, source.HalfExtent);
				const bool held = cell < wanted.size() && wanted[cell] != 0;
				const float range = std::min(
					reach, held ? std::max(source.EnterRange, source.LeaveRange) : source.EnterRange
				);

				if (here <= source.NearRange) {
					add(cell,
						source.Kind,
						source.Needs,
						std::min(CellPriority::NearSafety, source.Class),
						here);
					continue;
				}
				if (here <= range) {
					add(cell,
						source.Kind,
						source.Needs,
						InCone(bounds, source) ? source.Class : CellPriority::Speculative,
						here);
					continue;
				}
				float future = std::numeric_limits<float>::max();
				for (int sample = 1; sample <= samples; ++sample) {
					const float part = static_cast<float>(sample) / static_cast<float>(samples);
					future = std::min(
						future, DistanceFrom(bounds, source.Position + ahead * part, source.HalfExtent)
					);
				}
				if (future <= source.NearRange)
					add(cell, source.Kind, source.Needs, CellPriority::NearSafety, here);
				else if (future <= range)
					add(cell, source.Kind, source.Needs, CellPriority::Speculative, here);
			}
		}

		std::sort(out.begin(), out.end(), [](const CellDemand &left, const CellDemand &right) {
			return std::tuple(left.Class, left.Distance, -left.PriorityBias, left.Cell) <
				   std::tuple(right.Class, right.Distance, -right.PriorityBias, right.Cell);
		});
		return report;
	}

	void AppendReachDemand(
		const CellGrid &grid,
		std::span<const CellReach> reaches,
		std::span<const InterestSource> sources,
		std::span<const uint8_t> wanted,
		uint64_t tick,
		std::vector<DirectDemand> &out
	) {
		if (reaches.empty() || !grid.IsValid()) return;
		for (const InterestSource &source :
			 sources.first(std::min(sources.size(), cell_limits::INTEREST_SOURCES))) {
			if (!Usable(source, tick)) continue;
			for (const CellReach &reach : reaches) {
				const core::AABB first = grid.BoundsOf(reach.Span.Minimum);
				const core::AABB last = grid.BoundsOf(reach.Span.Maximum);
				const float distance =
					DistanceFrom({first.Minimum, last.Maximum}, source.Position, source.HalfExtent);
				const bool held = reach.Cell < wanted.size() && wanted[reach.Cell] != 0;
				const float range = held ? std::max(source.EnterRange, source.LeaveRange) : source.EnterRange;
				if (distance > std::max(range, source.NearRange)) continue;
				out.push_back(
					{reach.Cell,
					 source.Kind,
					 source.Needs,
					 distance <= source.NearRange ? std::min(CellPriority::NearSafety, source.Class)
												  : source.Class,
					 distance}
				);
			}
		}
	}

	void SortEvictions(std::span<EvictionCandidate> candidates) {
		std::sort(
			candidates.begin(),
			candidates.end(),
			[](const EvictionCandidate &left, const EvictionCandidate &right) {
				// Most bytes first: one large cell ends the pressure where many
				// small ones would each have to be loaded again.
				return std::tuple(
						   left.Class, left.LastDemandedTick, left.RebuildBytes, right.Bytes, left.Cell
					   ) <
					   std::tuple(
						   right.Class, right.LastDemandedTick, right.RebuildBytes, left.Bytes, right.Cell
					   );
			}
		);
	}
}
