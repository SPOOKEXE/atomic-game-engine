#include "OccupancyInternal.hpp"

#include <engine/parallel/Occupancy.hpp>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string_view>
#include <typeindex>
#include <typeinfo>
#include <unordered_map>
#include <utility>

#if __has_include(<cxxabi.h>)
#include <cxxabi.h>
#endif

namespace engine::parallel {

	namespace occupancy {
		std::atomic<bool> Tracking{false};

		struct Ledger {
			std::mutex Guard;
			std::unordered_map<std::type_index, DispatchOccupancy> Sites;
			uint64_t Since = core::Clock::Nanoseconds();
		};

		Ledger &Book() {
			static Ledger ledger;
			return ledger;
		}

		std::string Readable(const char *mangled) {
#if __has_include(<cxxabi.h>)
			int status = 0;
			const std::unique_ptr<char, decltype(&std::free)> text(
				abi::__cxa_demangle(mangled, nullptr, nullptr, &status), &std::free
			);
			if (status == 0 && text != nullptr) return text.get();
#endif
			return mangled;
		}

		// The function a lambda's type names, without its arguments. A walk
		// such as `EachBatchEntitiesParallel` has its caller's lambda among its
		// template arguments, and that inner one is the call site.
		std::string SiteOf(const std::type_info &type) {
			std::string text = Readable(type.name());
			for (const std::string_view noise : {"(anonymous namespace)::", "engine::"})
				for (size_t at = text.find(noise); at != std::string::npos; at = text.find(noise, at))
					text.erase(at, noise.size());
			const size_t lambda = text.find("::{lambda");
			if (lambda == std::string::npos) return text;
			// Back over the argument list, then over the name before it.
			size_t end = text.rfind(')', lambda);
			if (end == std::string::npos) return text;
			for (int depth = 0;; end--) {
				depth += text[end] == ')' ? 1 : text[end] == '(' ? -1 : 0;
				if (depth == 0 || end == 0) break;
			}
			const size_t before = end == 0 ? std::string::npos : text.find_last_of(" <,(", end - 1);
			const size_t begin = before == std::string::npos ? 0 : before + 1;
			std::string site = text.substr(begin, end - begin);
			// Which of the function's lambdas it is.
			const size_t close = text.find('}', lambda), number = text.rfind('#', close);
			if (close != std::string::npos && number != std::string::npos && number > lambda)
				site += text.substr(number, close - number);
			return site;
		}

		DispatchOccupancy &RowOf(Ledger &ledger, const std::function<void(size_t, size_t)> &body) {
			const std::type_info &type = body.target_type();
			const auto [row, added] = ledger.Sites.try_emplace(std::type_index(type));
			if (added) row->second.Site = SiteOf(type);
			return row->second;
		}

		void Reading::Add(const Share &share) {
			std::lock_guard lock(Guard);
			Total.Busy += share.Busy;
			Total.Stolen += share.Stolen;
			Longest = std::max(Longest, share.Busy);
			Participants++;
			if (share.LastEnd > Total.LastEnd) {
				Total.LastEnd = share.LastEnd;
				Total.LastStolen = share.LastStolen;
			}
		}

		void Reading::File(const std::function<void(size_t, size_t)> &body, uint64_t wall, uint64_t join) {
			Ledger &ledger = Book();
			std::lock_guard lock(ledger.Guard);
			DispatchOccupancy &row = RowOf(ledger, body);
			row.Pooled++;
			row.WallNanoseconds += wall;
			row.BusyNanoseconds += Total.Busy;
			row.StolenNanoseconds += Total.Stolen;
			row.LongestNanoseconds += Longest;
			row.JoinNanoseconds += join;
			row.StallNanoseconds += std::min(join, Total.LastStolen);
			row.Participants += Participants;
		}

		void FileInline(const std::function<void(size_t, size_t)> &body, uint64_t nanoseconds) {
			Ledger &ledger = Book();
			std::lock_guard lock(ledger.Guard);
			DispatchOccupancy &row = RowOf(ledger, body);
			row.Inline++;
			row.InlineNanoseconds += nanoseconds;
		}
	}

	void SetOccupancyTracking(bool enabled) {
		if (enabled && !occupancy::On()) ResetOccupancy();
		occupancy::Tracking.store(enabled, std::memory_order_relaxed);
	}

	void ResetOccupancy() {
		occupancy::Ledger &ledger = occupancy::Book();
		std::lock_guard lock(ledger.Guard);
		ledger.Sites.clear();
		ledger.Since = core::Clock::Nanoseconds();
	}

	std::vector<DispatchOccupancy> Occupancies() {
		std::vector<DispatchOccupancy> rows;
		{
			occupancy::Ledger &ledger = occupancy::Book();
			std::lock_guard lock(ledger.Guard);
			rows.reserve(ledger.Sites.size());
			for (const auto &[type, row] : ledger.Sites)
				rows.push_back(row);
		}
		std::sort(rows.begin(), rows.end(), [](const DispatchOccupancy &a, const DispatchOccupancy &b) {
			const uint64_t costA = a.WallNanoseconds + a.InlineNanoseconds;
			const uint64_t costB = b.WallNanoseconds + b.InlineNanoseconds;
			return costA != costB ? costA > costB : a.Site < b.Site;
		});
		return rows;
	}

	std::string OccupancyTable(size_t sites, double divisor) {
		const std::vector<DispatchOccupancy> rows = Occupancies();
		uint64_t since = 0;
		{
			occupancy::Ledger &ledger = occupancy::Book();
			std::lock_guard lock(ledger.Guard);
			since = ledger.Since;
		}
		const double scale = divisor > 0.0 ? 1e-6 / divisor : 1e-6;
		const auto ms = [scale](uint64_t nanoseconds) { return static_cast<double>(nanoseconds) * scale; };
		std::string text;
		char line[512];
		const auto add = [&](const DispatchOccupancy &row) {
			const double threads =
				row.Pooled == 0 ? 0.0
								: static_cast<double>(row.Participants) / static_cast<double>(row.Pooled);
			const double used = row.WallNanoseconds == 0 ? 0.0
														 : static_cast<double>(row.BusyNanoseconds) /
															   static_cast<double>(row.WallNanoseconds);
			std::snprintf(
				line,
				sizeof(line),
				"%9.3f %9.3f %9.3f %9.3f %9.3f %9.3f %7.1f %7.1f %8llu %8llu %9.3f  %s\n",
				ms(row.WallNanoseconds),
				ms(row.BusyNanoseconds),
				ms(row.StolenNanoseconds),
				ms(row.LongestNanoseconds),
				ms(row.JoinNanoseconds),
				ms(row.StallNanoseconds),
				threads,
				used,
				static_cast<unsigned long long>(row.Pooled),
				static_cast<unsigned long long>(row.Inline),
				ms(row.InlineNanoseconds),
				row.Site.c_str()
			);
			text += line;
		};
		std::snprintf(
			line,
			sizeof(line),
			"%9s %9s %9s %9s %9s %9s %7s %7s %8s %8s %9s  %s\n",
			"wall ms",
			"busy",
			"stolen",
			"longest",
			"join",
			"stall",
			"threads",
			"used",
			"pooled",
			"inline",
			"inline ms",
			"call site"
		);
		text += line;
		DispatchOccupancy total;
		for (size_t at = 0; at < rows.size(); at++) {
			const DispatchOccupancy &row = rows[at];
			if (at < sites) add(row);
			total.Pooled += row.Pooled;
			total.Inline += row.Inline;
			total.InlineNanoseconds += row.InlineNanoseconds;
			total.WallNanoseconds += row.WallNanoseconds;
			total.BusyNanoseconds += row.BusyNanoseconds;
			total.StolenNanoseconds += row.StolenNanoseconds;
			total.LongestNanoseconds += row.LongestNanoseconds;
			total.JoinNanoseconds += row.JoinNanoseconds;
			total.StallNanoseconds += row.StallNanoseconds;
			total.Participants += row.Participants;
		}
		total.Site = "(all)";
		add(total);
		const uint64_t elapsed = core::Clock::Nanoseconds() - since;
		const uint64_t outside = elapsed > total.WallNanoseconds ? elapsed - total.WallNanoseconds : 0;
		std::snprintf(
			line,
			sizeof(line),
			"elapsed %.3f ms, %.3f ms of it in no pooled dispatch\n",
			ms(elapsed),
			ms(outside)
		);
		text += line;
		return text;
	}
}
