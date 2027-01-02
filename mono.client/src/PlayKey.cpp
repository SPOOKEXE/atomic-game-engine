#include "PlayKey.hpp"

#include <engine/assets/ContentHash.hpp>
#include <engine/core/Log.hpp>

#include <fstream>
#include <network/SessionKey.hpp>
#include <string>
#include <system_error>

namespace client {
	namespace {
		namespace fs = std::filesystem;

		// The seed as text, in the 64 characters `--play-key` takes.
		std::string TextOf(const PlayKey &key) {
			engine::assets::ContentHash bytes;
			static_assert(sizeof(bytes.Digest) == sizeof(key.Seed));
			for (size_t at = 0; at < key.Seed.size(); at++)
				bytes.Digest[at] = std::to_integer<uint8_t>(key.Seed[at]);
			return bytes.ToHex();
		}

		bool Read(const fs::path &file, PlayKey &key) {
			std::ifstream in(file);
			std::string text;
			if (!(in >> text)) return false;
			const auto bytes = engine::assets::ContentHash::FromHex(text);
			if (!bytes) return false;
			for (size_t at = 0; at < key.Seed.size(); at++)
				key.Seed[at] = std::byte{bytes->Digest[at]};
			return true;
		}

		// Writes beside the file and renames, so a run that dies half way leaves no
		// half a key. Nobody else may read it from the moment it exists.
		bool Write(const fs::path &file, const PlayKey &key) {
			const fs::path fresh = file.string() + ".new";
			std::error_code failed;
			fs::remove(fresh, failed);
			std::ofstream(fresh).close();
			fs::permissions(fresh, fs::perms::owner_read | fs::perms::owner_write, failed);
			if (failed) return false;
			std::ofstream out(fresh);
			out << TextOf(key) << '\n';
			out.close();
			if (!out) return false;
			fs::rename(fresh, file, failed);
			return !failed;
		}
	}

	bool TakePlayKey(const fs::path &folder, PlayKey &out) {
		const auto drawn = network::SessionKey::Draw();
		if (!drawn) return false;
		out.Seed = drawn->Tag({});
		out.Seat.reset();
		if (folder.empty()) return true;

		std::error_code failed;
		fs::create_directories(folder, failed);
		for (int seat = 1; seat <= PLAY_KEY_SEATS && !failed; seat++) {
			const fs::path file = folder / ("play-key-" + std::to_string(seat));
			auto lock = engine::parallel::FileLock::Take(file.string() + ".lock");
			if (!lock) continue;
			if (!Read(file, out)) {
				// A file that is there and says nothing is kept for whoever can mend it.
				if (fs::exists(file, failed)) {
					ENGINE_ERROR("client: {} holds no key; starting as somebody new", file.string());
					fs::rename(file, file.string() + ".damaged", failed);
				}
				if (failed || !Write(file, out)) break;
			}
			out.Seat = std::move(lock);
			return true;
		}
		ENGINE_WARN(
			"client: no key can be kept in {}; servers will not know this player again", folder.string()
		);
		return true;
	}
}
