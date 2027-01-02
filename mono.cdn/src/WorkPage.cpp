#include <array>
#include <cdn/WorkPage.hpp>
#include <charconv>
#include <cstdint>
#include <span>

namespace cdn {

	namespace {
		using engine::assets::OpenWork;
		using engine::assets::WorkLog;
		using engine::assets::WorkMemory;
		using engine::assets::WorkPage;
		using engine::assets::WorkSample;

		constexpr std::string_view HEADER = "work 1";

		void Put(std::string &out, std::string_view key, std::initializer_list<uint64_t> numbers) {
			out += key;
			for (const uint64_t number : numbers) {
				out += ' ';
				out += std::to_string(number);
			}
		}

		// The stage and the name, which end a line: a name may hold anything but
		// a line break. A piece with no name is still a cost.
		void PutNamed(std::string &out, engine::assets::WorkStage stage, std::string_view name) {
			out += ' ';
			out += engine::assets::Describe(stage);
			out += ' ';
			if (name.empty()) out += '?';
			for (const char letter : name)
				out += letter == '\n' || letter == '\r' ? '?' : letter;
			out += '\n';
		}

		// Takes the next word off the front of a line.
		std::string_view Word(std::string_view &line) {
			const size_t space = line.find(' ');
			const std::string_view word = line.substr(0, space);
			line.remove_prefix(space == std::string_view::npos ? line.size() : space + 1);
			return word;
		}

		bool Number(std::string_view text, uint64_t &out, int base = 10) {
			const char *const end = text.data() + text.size();
			const auto [stopped, error] = std::from_chars(text.data(), end, out, base);
			return !text.empty() && error == std::errc{} && stopped == end;
		}

		// Reads as many numbers as there are places for them.
		bool Numbers(std::string_view &line, std::span<uint64_t> out) {
			for (uint64_t &number : out)
				if (!Number(Word(line), number)) return false;
			return true;
		}

		bool Named(std::string_view line, engine::assets::WorkStage &stage, std::string &name) {
			stage = engine::assets::WorkStageOf(Word(line));
			if (line.empty() || line.size() > WorkLog::NAME_BYTES) return false;
			name = line;
			return true;
		}
	}

	std::string WriteWorkPage(const WorkPage &page) {
		std::string out(HEADER);
		std::array<char, 16> run{};
		const auto [end, error] = std::to_chars(run.data(), run.data() + run.size(), page.Run, 16);
		out += "\nrun ";
		out.append(run.data(), error == std::errc{} ? end : run.data());
		out += '\n';
		Put(out, "now", {page.NowNanoseconds});
		out += '\n';
		Put(out, "from", {page.CompleteFrom});
		out += '\n';
		Put(out, "next", {page.Next});
		out += '\n';
		if (page.More) out += "more\n";
		for (const OpenWork &work : page.Open) {
			Put(out, "open", {work.StartNanoseconds});
			PutNamed(out, work.Stage, work.Asset);
		}
		for (const WorkMemory &reading : page.Memory) {
			Put(out, "memory", {reading.Sequence, reading.AtNanoseconds, reading.Bytes});
			out += '\n';
		}
		for (const WorkSample &piece : page.Samples) {
			Put(out,
				"piece",
				{piece.Sequence,
				 piece.StartNanoseconds,
				 piece.EndNanoseconds,
				 piece.CpuNanoseconds,
				 piece.GpuNanoseconds,
				 piece.BytesIn,
				 piece.BytesOut});
			PutNamed(out, piece.Stage, piece.Asset);
		}
		return out;
	}

	std::optional<WorkPage> ReadWorkPage(std::string_view text) {
		const auto line = [&text] {
			const size_t end = text.find('\n');
			const std::string_view taken = text.substr(0, end);
			text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
			return taken;
		};
		if (line() != HEADER) return std::nullopt;

		WorkPage page;
		bool whole = false;
		while (!text.empty()) {
			std::string_view rest = line();
			const std::string_view key = Word(rest);
			if (key == "run") {
				if (!Number(rest, page.Run, 16)) return std::nullopt;
			} else if (key == "now") {
				if (!Number(rest, page.NowNanoseconds)) return std::nullopt;
			} else if (key == "from") {
				if (!Number(rest, page.CompleteFrom)) return std::nullopt;
			} else if (key == "next") {
				if (!Number(rest, page.Next)) return std::nullopt;
				whole = true;
			} else if (key == "more") {
				page.More = true;
			} else if (key == "open") {
				OpenWork work;
				if (page.Open.size() == WorkLog::OPEN || !Numbers(rest, {&work.StartNanoseconds, 1}) ||
					!Named(rest, work.Stage, work.Asset))
					return std::nullopt;
				page.Open.push_back(std::move(work));
			} else if (key == "memory" || key == "piece") {
				if (page.Memory.size() + page.Samples.size() == WORK_PAGE_ENTRIES) return std::nullopt;
				if (key == "memory") {
					std::array<uint64_t, 3> read{};
					if (!Numbers(rest, read)) return std::nullopt;
					if (!page.Memory.empty() && read[0] <= page.Memory.back().Sequence) return std::nullopt;
					page.Memory.push_back({read[0], read[1], read[2]});
					continue;
				}
				std::array<uint64_t, 7> read{};
				WorkSample piece;
				if (!Numbers(rest, read) || !Named(rest, piece.Stage, piece.Asset)) return std::nullopt;
				piece.Sequence = read[0];
				piece.StartNanoseconds = read[1];
				piece.EndNanoseconds = read[2];
				piece.CpuNanoseconds = read[3];
				piece.GpuNanoseconds = read[4];
				piece.BytesIn = read[5];
				piece.BytesOut = read[6];
				if (piece.EndNanoseconds < piece.StartNanoseconds) return std::nullopt;
				if (!page.Samples.empty() && piece.Sequence <= page.Samples.back().Sequence)
					return std::nullopt;
				page.Samples.push_back(std::move(piece));
			}
			// Anything else was added by a newer origin.
		}
		// A page cut short in transit has no cursor to go on from.
		if (!whole || page.Run == 0) return std::nullopt;
		return page;
	}
}
