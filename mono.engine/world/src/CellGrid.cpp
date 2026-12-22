#include <engine/world/CellGrid.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <limits>

namespace engine::world {

	namespace {
		constexpr std::string_view CELL_SEGMENT = "/cell/";
		constexpr std::string_view GROUP_SEGMENT = "/group/";

		bool Finite(const core::Vector3 &value) {
			return std::isfinite(value.X) && std::isfinite(value.Y) && std::isfinite(value.Z);
		}

		// The face between cell `index - 1` and cell `index`. Every comparison
		// goes through this one expression, so a position and a box agree about
		// which side of a face they are on.
		// `origin` is where positions are measured from, so the face is
		// relative to it.
		float FaceAt(int32_t index, float edge, double origin) {
			return static_cast<float>(static_cast<double>(index) * static_cast<double>(edge) - origin);
		}

		int32_t AxisOf(float position, float edge, double origin) {
			double index = std::floor((static_cast<double>(position) + origin) / static_cast<double>(edge));
			const double limit = static_cast<double>(cell_limits::COORDINATE) + 1.0;
			index = std::clamp(index, -limit, limit);
			int32_t cell = static_cast<int32_t>(index);
			// A face is stored rounded to float, so the division alone can land
			// one cell off at it.
			while (cell > -cell_limits::COORDINATE - 1 && position < FaceAt(cell, edge, origin))
				cell--;
			while (cell < cell_limits::COORDINATE + 1 && position >= FaceAt(cell + 1, edge, origin))
				cell++;
			return cell;
		}

		bool ReadAxis(std::string_view text, int32_t &out) {
			const char *last = text.data() + text.size();
			const auto parsed = std::from_chars(text.data(), last, out);
			if (text.empty() || parsed.ec != std::errc{} || parsed.ptr != last) return false;
			// Only the spelling the writer produces, so one cell has one name.
			std::array<char, 12> canonical{};
			const auto written = std::to_chars(canonical.data(), canonical.data() + canonical.size(), out);
			return text == std::string_view(canonical.data(), written.ptr);
		}
	}

	bool IsValid(const CellCoordinate &coordinate) {
		const auto inside = [](int32_t axis) {
			return axis >= -cell_limits::COORDINATE && axis <= cell_limits::COORDINATE;
		};
		return IsGroup(coordinate) || (inside(coordinate.X) && inside(coordinate.Y) && inside(coordinate.Z));
	}

	uint64_t CellSpan::Count() const {
		const auto length = [](int32_t low, int32_t high) -> uint64_t {
			return high < low ? 0 : static_cast<uint64_t>(static_cast<int64_t>(high) - low) + 1;
		};
		const uint64_t x = length(Minimum.X, Maximum.X);
		const uint64_t y = length(Minimum.Y, Maximum.Y);
		const uint64_t z = length(Minimum.Z, Maximum.Z);
		if (x == 0 || y == 0 || z == 0) return 0;
		constexpr uint64_t LARGEST = std::numeric_limits<uint64_t>::max();
		if (x > LARGEST / y || x * y > LARGEST / z) return LARGEST;
		return x * y * z;
	}

	bool CellGrid::IsValid() const {
		const auto edge = [](float value) {
			return std::isfinite(value) && value >= cell_limits::MINIMUM_EDGE &&
				   value <= cell_limits::MAXIMUM_EDGE;
		};
		return edge(Size.X) && edge(Size.Y) && edge(Size.Z) && std::isfinite(Origin[0]) &&
			   std::isfinite(Origin[1]) && std::isfinite(Origin[2]);
	}

	std::optional<CellCoordinate> CellGrid::CoordinateOf(const core::Vector3 &position) const {
		if (!IsValid() || !Finite(position)) return std::nullopt;
		const CellCoordinate coordinate{
			AxisOf(position.X, Size.X, Origin[0]),
			AxisOf(position.Y, Size.Y, Origin[1]),
			AxisOf(position.Z, Size.Z, Origin[2])
		};
		if (!world::IsValid(coordinate)) return std::nullopt;
		return coordinate;
	}

	core::AABB CellGrid::BoundsOf(const CellCoordinate &coordinate) const {
		return {
			{FaceAt(coordinate.X, Size.X, Origin[0]),
			 FaceAt(coordinate.Y, Size.Y, Origin[1]),
			 FaceAt(coordinate.Z, Size.Z, Origin[2])},
			{FaceAt(coordinate.X + 1, Size.X, Origin[0]),
			 FaceAt(coordinate.Y + 1, Size.Y, Origin[1]),
			 FaceAt(coordinate.Z + 1, Size.Z, Origin[2])}
		};
	}

	CellSpan CellGrid::ClampedSpanOf(const core::AABB &bounds) const {
		const auto clamped = [](int32_t axis) {
			return std::clamp(axis, -cell_limits::COORDINATE, cell_limits::COORDINATE);
		};
		// A maximum sitting exactly on a face touches no volume beyond it. A flat
		// box keeps the cell its minimum is in.
		const auto last = [&](float minimum, float maximum, float edge, double origin) {
			const int32_t low = AxisOf(minimum, edge, origin);
			const int32_t high = AxisOf(maximum, edge, origin);
			return high > low && maximum == FaceAt(high, edge, origin) ? high - 1 : high;
		};
		return {
			{clamped(AxisOf(bounds.Minimum.X, Size.X, Origin[0])),
			 clamped(AxisOf(bounds.Minimum.Y, Size.Y, Origin[1])),
			 clamped(AxisOf(bounds.Minimum.Z, Size.Z, Origin[2]))},
			{clamped(last(bounds.Minimum.X, bounds.Maximum.X, Size.X, Origin[0])),
			 clamped(last(bounds.Minimum.Y, bounds.Maximum.Y, Size.Y, Origin[1])),
			 clamped(last(bounds.Minimum.Z, bounds.Maximum.Z, Size.Z, Origin[2]))}
		};
	}

	std::optional<CellSpan> CellGrid::SpanOf(const core::AABB &bounds) const {
		if (!Finite(bounds.Minimum) || !Finite(bounds.Maximum) || bounds.Minimum.X > bounds.Maximum.X ||
			bounds.Minimum.Y > bounds.Maximum.Y || bounds.Minimum.Z > bounds.Maximum.Z)
			return std::nullopt;
		if (!CoordinateOf(bounds.Minimum) || !CoordinateOf(bounds.Maximum)) return std::nullopt;
		return ClampedSpanOf(bounds);
	}

	float DistanceSquaredTo(const core::AABB &bounds, const core::Vector3 &point) {
		const auto gap = [](float value, float low, float high) {
			return value < low ? low - value : (value > high ? value - high : 0.0f);
		};
		const float x = gap(point.X, bounds.Minimum.X, bounds.Maximum.X);
		const float y = gap(point.Y, bounds.Minimum.Y, bounds.Maximum.Y);
		const float z = gap(point.Z, bounds.Minimum.Z, bounds.Maximum.Z);
		return x * x + y * y + z * z;
	}

	std::string CellNameOf(std::string_view world, const CellCoordinate &coordinate) {
		if (world.empty() || !IsValid(coordinate)) return {};
		std::string name;
		name.reserve(world.size() + CELL_SEGMENT.size() + 3 * 9);
		name.append(world);
		if (IsGroup(coordinate)) {
			name.append(GROUP_SEGMENT).append(std::to_string(coordinate.Y));
		} else {
			name.append(CELL_SEGMENT).append(std::to_string(coordinate.X));
			name.append("/").append(std::to_string(coordinate.Y));
			name.append("/").append(std::to_string(coordinate.Z));
		}
		if (name.size() > cell_limits::NAME_BYTES) return {};
		return name;
	}

	std::optional<ParsedCellName> ParseCellName(std::string_view text) {
		if (text.size() > cell_limits::NAME_BYTES) return std::nullopt;
		// From the right, because a world's own name may hold any of this text.
		if (const size_t group = text.rfind(GROUP_SEGMENT); group != std::string_view::npos && group != 0) {
			CellCoordinate coordinate = GroupCell(1);
			if (ReadAxis(text.substr(group + GROUP_SEGMENT.size()), coordinate.Y) && IsGroup(coordinate))
				return ParsedCellName{text.substr(0, group), coordinate};
		}
		const size_t marker = text.rfind(CELL_SEGMENT);
		if (marker == std::string_view::npos || marker == 0) return std::nullopt;
		const std::string_view axes = text.substr(marker + CELL_SEGMENT.size());
		const size_t first = axes.find('/');
		if (first == std::string_view::npos) return std::nullopt;
		const size_t second = axes.find('/', first + 1);
		if (second == std::string_view::npos) return std::nullopt;

		ParsedCellName parsed;
		parsed.World = text.substr(0, marker);
		if (!ReadAxis(axes.substr(0, first), parsed.Coordinate.X) ||
			!ReadAxis(axes.substr(first + 1, second - first - 1), parsed.Coordinate.Y) ||
			!ReadAxis(axes.substr(second + 1), parsed.Coordinate.Z) || IsGroup(parsed.Coordinate) ||
			!IsValid(parsed.Coordinate))
			return std::nullopt;
		return parsed;
	}

	bool CellIndex::Build(std::span<const CellCoordinate> coordinates) {
		Ordered.clear();
		if (coordinates.size() > cell_limits::CELLS_PER_WORLD) return false;
		Ordered.reserve(coordinates.size());
		for (size_t position = 0; position < coordinates.size(); ++position)
			Ordered.push_back({coordinates[position], static_cast<uint32_t>(position)});
		std::sort(Ordered.begin(), Ordered.end(), [](const Entry &left, const Entry &right) {
			return left.Coordinate < right.Coordinate;
		});
		for (size_t position = 0; position < Ordered.size(); ++position) {
			if (!IsValid(Ordered[position].Coordinate) ||
				(position > 0 && Ordered[position].Coordinate == Ordered[position - 1].Coordinate)) {
				Ordered.clear();
				return false;
			}
		}
		return true;
	}

	std::vector<CellIndex::Entry>::const_iterator CellIndex::At(const CellCoordinate &coordinate) const {
		return std::lower_bound(
			Ordered.begin(), Ordered.end(), coordinate, [](const Entry &entry, const CellCoordinate &wanted) {
				return entry.Coordinate < wanted;
			}
		);
	}

	bool CellIndex::Insert(const CellCoordinate &coordinate, uint32_t position) {
		if (!IsValid(coordinate) || Ordered.size() >= cell_limits::CELLS_PER_WORLD) return false;
		const auto at = At(coordinate);
		if (at != Ordered.end() && at->Coordinate == coordinate) return false;
		Ordered.insert(at, {coordinate, position});
		return true;
	}

	void CellIndex::Erase(const CellCoordinate &coordinate) {
		const auto at = At(coordinate);
		if (at != Ordered.end() && at->Coordinate == coordinate) Ordered.erase(at);
	}

	std::optional<uint32_t> CellIndex::Find(const CellCoordinate &coordinate) const {
		const auto found = At(coordinate);
		if (found == Ordered.end() || found->Coordinate != coordinate) return std::nullopt;
		return found->Position;
	}

	bool CellIndex::Query(const CellSpan &span, std::vector<uint32_t> &out, size_t maximum) const {
		if (span.Count() == 0 || Ordered.empty()) return true;
		size_t answered = 0;
		const auto take = [&](const Entry &entry) {
			if (answered == maximum) return false;
			answered++;
			out.push_back(entry.Position);
			return true;
		};

		const CellSpan rows{span.Minimum, {span.Maximum.X, span.Maximum.Y, span.Minimum.Z}};
		// Each row is a binary search, so past this many rows the plain walk over
		// what is declared is the shorter one.
		if (rows.Count() > Ordered.size() / 8 + 1) {
			const auto begin = std::lower_bound(
				Ordered.begin(), Ordered.end(), span.Minimum.X, [](const Entry &entry, int32_t x) {
					return entry.Coordinate.X < x;
				}
			);
			for (auto entry = begin; entry != Ordered.end() && entry->Coordinate.X <= span.Maximum.X; ++entry)
				if (span.Contains(entry->Coordinate) && !take(*entry)) return false;
			return true;
		}

		for (int32_t x = span.Minimum.X; x <= span.Maximum.X; ++x) {
			for (int32_t y = span.Minimum.Y; y <= span.Maximum.Y; ++y) {
				auto entry = std::lower_bound(
					Ordered.begin(),
					Ordered.end(),
					CellCoordinate{x, y, span.Minimum.Z},
					[](const Entry &candidate, const CellCoordinate &wanted) {
						return candidate.Coordinate < wanted;
					}
				);
				for (; entry != Ordered.end() && entry->Coordinate.X == x && entry->Coordinate.Y == y &&
					   entry->Coordinate.Z <= span.Maximum.Z;
					 ++entry)
					if (!take(*entry)) return false;
			}
		}
		return true;
	}
}
