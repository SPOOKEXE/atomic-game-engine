#include <engine/core/Log.hpp>
#include <engine/inputactions/ProfileKeeper.hpp>

#include <fstream>
#include <random>
#include <system_error>
#include <utility>
#include <vector>

namespace engine::inputactions {

	namespace {
		// A slider being dragged changes a profile every frame, and is one write.
		constexpr double WRITE_DELAY_SECONDS = 0.5;

		// Enough of a name to know the file by in a folder.
		constexpr size_t READABLE_BYTES = 40;

		enum class ReadResult : uint8_t { Missing, Failed, Read };

		ReadResult ReadText(const std::filesystem::path &path, std::string &text) {
			std::error_code failure;
			if (!std::filesystem::exists(path, failure))
				return failure ? ReadResult::Failed : ReadResult::Missing;
			std::ifstream input(path, std::ios::binary);
			if (!input) return ReadResult::Failed;
			// One byte over the limit is enough for the parser to refuse it.
			text.resize(MAXIMUM_MAP_BYTES + 1);
			input.read(text.data(), static_cast<std::streamsize>(text.size()));
			if (input.bad()) return ReadResult::Failed;
			text.resize(static_cast<size_t>(input.gcount()));
			return ReadResult::Read;
		}

		// Whole or not at all: a client that dies halfway leaves the old file.
		bool ReplaceText(const std::filesystem::path &path, const std::string &text) {
			std::error_code failure;
			std::filesystem::create_directories(path.parent_path(), failure);
			if (failure) return false;
			// Two clients of one person may write at once, each its own file.
			std::filesystem::path temporary = path;
			temporary += "." + std::to_string(std::random_device{}()) + ".tmp";
			{
				std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
				output << text;
				output.close();
				if (!output) failure = std::make_error_code(std::errc::io_error);
			}
			if (!failure) std::filesystem::rename(temporary, path, failure);
			if (!failure) return true;
			std::error_code ignored;
			std::filesystem::remove(temporary, ignored);
			return false;
		}

		// Out of the way of a new file, with what this build did not take from it.
		void PutAside(const std::filesystem::path &path) {
			std::filesystem::path aside = path;
			aside += ".bak";
			std::error_code failure;
			std::filesystem::rename(path, aside, failure);
		}
	}

	std::string ProfileFileName(std::string_view map, uint8_t slot) {
		std::string name;
		uint64_t hash = 0xcbf29ce484222325ull;
		for (const char character : map) {
			const auto byte = static_cast<uint8_t>(character);
			hash = (hash ^ byte) * 0x100000001b3ull;
			const bool plain =
				(byte >= 'a' && byte <= 'z') || (byte >= 'A' && byte <= 'Z') || (byte >= '0' && byte <= '9');
			if (name.size() < READABLE_BYTES) name += plain ? character : '_';
		}
		// The hash tells apart names that differ in case or in what a file name may
		// not hold, and keeps a name a system reserves from being the whole of it.
		constexpr std::string_view DIGITS = "0123456789abcdef";
		name += '-';
		for (int shift = 60; shift >= 0; shift -= 4)
			name += DIGITS[(hash >> shift) & 0xf];
		if (slot != 0) name += "-player" + std::to_string(slot + 1);
		return name + ".json";
	}

	void ProfileKeeper::Report(std::string problem) {
		// Said once, since a folder that cannot be written stays that way. The path
		// is a person's and stays out of the log.
		if (problem != Trouble) ENGINE_WARN("input profile: {}", problem);
		Trouble = std::move(problem);
	}

	void ProfileKeeper::Load(uint8_t slot, InputActions &actions, bool renamed) {
		Player &player = Players[slot];
		player = {};
		player.Loaded = true;

		std::string text;
		const ReadResult read = ReadText(Folder / ProfileFileName(Map, slot), text);
		std::optional<InputProfile> profile;
		if (read == ReadResult::Failed) {
			player.KeepOld = true;
			Report("the file for map '" + Map + "' cannot be read");
		}
		if (read == ReadResult::Read) {
			std::vector<MapIssue> issues;
			profile = ParseProfile(text, issues);
			player.KeepOld = !issues.empty();
			if (!issues.empty())
				Report(
					std::string(profile ? "part of" : "all of") + " the file for map '" + Map +
					"' is left out: " + issues.front().Where + " " + issues.front().Message
				);
		}
		// Whatever a script had already set for a person with no file is theirs, and
		// is written below. What belonged to another map is not.
		if (!profile && !renamed) return;
		(void)actions.SetProfile(slot, profile ? std::move(*profile) : InputProfile{});
		player.Revision = actions.Slot(slot)->ProfileRevision;
	}

	void ProfileKeeper::Write(uint8_t slot) {
		Player &player = Players[slot];
		if (!player.Waiting) return;
		const std::filesystem::path path = Folder / ProfileFileName(player.Waiting->MapName, slot);
		if (player.KeepOld) {
			PutAside(path);
			player.KeepOld = false;
		}
		if (ReplaceText(path, WriteProfile(*player.Waiting)))
			Trouble.clear();
		else
			Report("the changes for map '" + player.Waiting->MapName + "' cannot be saved");
		player.Waiting.reset();
	}

	void ProfileKeeper::WriteDevices() {
		if (!Devices.Waiting) return;
		Devices.Waiting = false;
		const std::filesystem::path path = Folder / KNOWN_DEVICES_FILE;
		if (std::exchange(Devices.KeepOld, false)) PutAside(path);
		if (ReplaceText(path, WriteKnownDevices(Devices.Known)))
			Trouble.clear();
		else
			Report("what is known of the devices cannot be saved");
	}

	void ProfileKeeper::LoadDevices() {
		if (std::exchange(Devices.Loaded, true)) return;
		std::string text;
		const ReadResult read = ReadText(Folder / KNOWN_DEVICES_FILE, text);
		Devices.KeepOld = read == ReadResult::Failed;
		if (read == ReadResult::Failed) Report("the file of known devices cannot be read");
		if (read == ReadResult::Read) {
			std::vector<MapIssue> issues;
			if (auto known = ParseKnownDevices(text, issues)) Devices.Known = std::move(*known);
			Devices.KeepOld = !issues.empty();
			if (!issues.empty())
				Report(
					"part of the file of known devices is left out: " + issues.front().Where + " " +
					issues.front().Message
				);
		}
		// Not worth a file by itself. It is written with the first thing that is.
		std::random_device entropy;
		while (Devices.Known.Salt == 0)
			Devices.Known.Salt = (static_cast<uint64_t>(entropy()) << 32) | entropy();
	}

	uint64_t ProfileKeeper::Salt() {
		LoadDevices();
		return Devices.Known.Salt;
	}

	void ProfileKeeper::FollowDevices(InputActions &actions, bool moved, double nowSeconds) {
		LoadDevices();
		if (moved) {
			actions.SetCalibrations(Devices.Known.Calibrations);
			actions.SetSeats(Devices.Known.Seats);
			Devices.Revision = actions.CalibrationRevision();
			Devices.Seats = actions.SeatRevision();
		}
		if (actions.CalibrationRevision() != Devices.Revision || actions.SeatRevision() != Devices.Seats) {
			Devices.Revision = actions.CalibrationRevision();
			Devices.Seats = actions.SeatRevision();
			Devices.Known.Calibrations = actions.Calibrations();
			Devices.Known.Seats = actions.Seats();
			Devices.Waiting = true;
			Devices.WriteAt = nowSeconds + WRITE_DELAY_SECONDS;
		}
		if (Devices.Waiting && nowSeconds >= Devices.WriteAt) WriteDevices();
	}

	void ProfileKeeper::Flush() {
		WriteDevices();
		for (uint8_t slot = 0; slot < MAXIMUM_SLOTS; slot++)
			Write(slot);
	}

	void ProfileKeeper::Follow(uint64_t world, InputActions &actions, double nowSeconds) {
		const bool moved = world != World;
		FollowDevices(actions, moved, nowSeconds);
		// The name too: a world that took the place of another counts its revisions
		// afresh.
		const bool renamed = actions.Map().Name != Map;
		if (moved || renamed || actions.MapRevision() != MapRevision) {
			if (moved || renamed) {
				Flush();
				Map = actions.Map().Name;
				for (uint8_t slot = 0; slot < MAXIMUM_SLOTS; slot++) {
					Players[slot] = {};
					if (actions.Slot(slot) != nullptr) Load(slot, actions, !moved);
				}
			}
			World = world;
			MapRevision = actions.MapRevision();
			Signature.clear();
		}
		for (uint8_t slot = 0; slot < MAXIMUM_SLOTS; slot++) {
			Player &player = Players[slot];
			const SlotState *state = actions.Slot(slot);
			if (state == nullptr) {
				if (!player.Loaded) continue;
				Write(slot);
				player = {};
				continue;
			}
			// A revision that went back is another player who took the place between
			// two calls.
			if (!player.Loaded || state->ProfileRevision < player.Revision) {
				Write(slot);
				Load(slot, actions, false);
			}
			if (state->ProfileRevision != player.Revision) {
				player.Revision = state->ProfileRevision;
				player.Waiting = state->Profile;
				player.Waiting->MapName = Map;
				if (Signature.empty()) Signature = SignatureOf(actions.Map());
				player.Waiting->Signature = Signature;
				player.WriteAt = nowSeconds + WRITE_DELAY_SECONDS;
			}
			if (player.Waiting && nowSeconds >= player.WriteAt) Write(slot);
		}
	}
}
