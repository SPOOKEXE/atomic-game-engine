#include <engine/world/CellState.hpp>

#include <algorithm>
#include <array>

namespace engine::world {

	namespace {
		constexpr uint16_t Bit(CellState state) {
			return static_cast<uint16_t>(1u << static_cast<uint8_t>(state));
		}

		// What each state may become, in `CellState` order.
		constexpr std::array<uint16_t, 8> CELL_EDGES{
			// Absent.
			Bit(CellState::Requested),
			// Requested: cancelled, arrived or failed.
			Bit(CellState::Absent) | Bit(CellState::Preparing) | Bit(CellState::Failed),
			// Preparing: cancelled, checked or refused.
			Bit(CellState::Absent) | Bit(CellState::Staged) | Bit(CellState::Failed),
			// Staged: dropped, stale and fetched again, published or refused.
			Bit(CellState::Absent) | Bit(CellState::Requested) | Bit(CellState::Active) |
				Bit(CellState::Failed),
			// Active: demand ended.
			Bit(CellState::Cooling),
			// Cooling: wanted again, or let go.
			Bit(CellState::Active) | Bit(CellState::Evicting),
			// Evicting: done, or something still pins it.
			Bit(CellState::Absent) | Bit(CellState::Cooling),
			// Failed: tried again, or no longer wanted.
			Bit(CellState::Absent) | Bit(CellState::Requested),
		};
	}

	const char *Describe(CellState state) {
		switch (state) {
		case CellState::Absent:
			return "absent";
		case CellState::Requested:
			return "requested";
		case CellState::Preparing:
			return "preparing";
		case CellState::Staged:
			return "staged";
		case CellState::Active:
			return "active";
		case CellState::Cooling:
			return "cooling";
		case CellState::Evicting:
			return "evicting";
		case CellState::Failed:
			return "failed";
		}
		return "?";
	}

	bool CanAdvance(CellState from, CellState to) {
		const auto row = static_cast<size_t>(from);
		return row < CELL_EDGES.size() && (CELL_EDGES[row] & Bit(to)) != 0;
	}

	bool CellLifecycle::Advance(CellState to) {
		if (!CanAdvance(State, to)) return false;
		State = to;
		Revision++;
		return true;
	}

	const char *Describe(CellFailure failure) {
		switch (failure) {
		case CellFailure::None:
			return "none";
		case CellFailure::SourceFailed:
			return "source failed";
		case CellFailure::Cancelled:
			return "cancelled";
		case CellFailure::OverBudget:
			return "over budget";
		case CellFailure::DependencyPending:
			return "dependency pending";
		case CellFailure::UnknownContent:
			return "unknown content";
		case CellFailure::RootMismatch:
			return "content root mismatch";
		case CellFailure::Malformed:
			return "malformed bundle";
		case CellFailure::UnsupportedVersion:
			return "unsupported version";
		case CellFailure::WrongCell:
			return "bundle names another cell";
		case CellFailure::OverLimit:
			return "over a hard limit";
		case CellFailure::DependencyFailed:
			return "dependency failed";
		case CellFailure::PublicationRefused:
			return "publication refused";
		}
		return "?";
	}

	bool IsTransient(CellFailure failure) {
		switch (failure) {
		case CellFailure::SourceFailed:
		case CellFailure::Cancelled:
		case CellFailure::OverBudget:
		case CellFailure::DependencyPending:
			return true;
		case CellFailure::None:
		case CellFailure::UnknownContent:
		case CellFailure::RootMismatch:
		case CellFailure::Malformed:
		case CellFailure::UnsupportedVersion:
		case CellFailure::WrongCell:
		case CellFailure::OverLimit:
		case CellFailure::DependencyFailed:
		case CellFailure::PublicationRefused:
			return false;
		}
		return false;
	}

	uint64_t RetryDelayTicks(const CellRetryPolicy &policy, std::string_view cellName, uint32_t attempts) {
		if (attempts == 0 || attempts >= policy.MaximumAttempts) return 0;
		const uint64_t base = std::max<uint64_t>(policy.BaseTicks, 1);
		const uint64_t ceiling = std::max<uint64_t>(policy.MaximumTicks, base);
		const uint64_t doubled = attempts > 32 ? ceiling : std::min(ceiling, base << (attempts - 1));

		// FNV-1a over the name, then the attempt, so one cell waits differently
		// each time and the same cell always waits the same.
		uint64_t hash = 14'695'981'039'346'656'037ull;
		const auto mix = [&hash](uint8_t byte) { hash = (hash ^ byte) * 1'099'511'628'211ull; };
		for (const char character : cellName)
			mix(static_cast<uint8_t>(character));
		mix(static_cast<uint8_t>(attempts));
		return doubled + hash % base;
	}
}
