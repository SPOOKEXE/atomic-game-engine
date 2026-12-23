#include <engine/core/FindName.hpp>
#include <engine/core/Name.hpp>

#include <array>
#include <atomic>
#include <bit>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <unordered_map>

namespace engine::core {

	namespace {

		// Where an id's text is stored, in fixed pages so a reader takes no lock:
		// a page never moves, an entry is written once, and nothing is removed.
		constexpr uint32_t PAGE_BITS = 16;
		constexpr uint32_t PAGE_SIZE = 1u << PAGE_BITS;
		using TextPage = std::array<std::atomic<const std::string *>, PAGE_SIZE>;
		constinit std::array<std::atomic<TextPage *>, PAGE_SIZE> Pages{};

		// The stored text of an id, or null for an id nothing has.
		const std::string *StoredText(uint32_t id) {
			const TextPage *const page = Pages[id >> PAGE_BITS].load(std::memory_order_acquire);
			return page == nullptr ? nullptr : (*page)[id & (PAGE_SIZE - 1)].load(std::memory_order_acquire);
		}

		struct NameTable {
			// Guards `Texts`, `Ids` and `NextId`. Shared for the lookups by text,
			// which happen continuously; `Text()` and `FromId()` read `Pages` and
			// take no lock at all.
			std::shared_mutex Guard;

			// A deque, not a vector: references into it stay valid when it
			// grows, which is what lets Text() hand out a string_view that
			// outlives the next registration. A vector would reallocate and
			// dangle every view already given out.
			std::deque<std::string> Texts;

			// Keyed by a view into Texts, so the key costs nothing beyond the
			// string already stored. Safe for the same reason.
			std::unordered_map<std::string_view, uint32_t> Ids;

			// Owns what `Pages` points at.
			std::deque<std::unique_ptr<TextPage>> Storage;

			uint32_t NextId = 0;
		};

		NameTable &Names() {
			static NameTable registry;
			return registry;
		}

		// Caller holds the lock exclusively.
		void Bind(NameTable &registry, uint32_t id, const std::string &text) {
			std::atomic<TextPage *> &entry = Pages[id >> PAGE_BITS];
			TextPage *page = entry.load(std::memory_order_relaxed);
			if (page == nullptr) {
				page = registry.Storage.emplace_back(std::make_unique<TextPage>()).get();
				entry.store(page, std::memory_order_release);
			}
			(*page)[id & (PAGE_SIZE - 1)].store(&text, std::memory_order_release);
		}

		// The next free id, skipping anything Reserve has pinned.
		//
		// Deliberately does *not* jump past a high pin. Reserving 500'000 and
		// then setting the counter to 500'001 would make every later name take
		// a huge id - the ids stop being dense, which was the reason for having
		// a counter at all, and any further pin below the new high-water mark
		// gets consumed by ordinary interning. Skipping instead keeps both
		// properties, at the cost of a walk that only ever advances.
		uint32_t AllocateId(NameTable &registry) {
			while (StoredText(registry.NextId) != nullptr) {
				registry.NextId++;
			}
			return registry.NextId++;
		}

		// The last id each thread interned from a text at a given address, so
		// the same literal named again skips the hash and the shared lock.
		//
		// **A hit is checked against the stored text, never trusted by address.**
		// A reused buffer can hold other text at the same address, and the
		// comparison is what makes the answer the registry's: a text maps to
		// one id for the life of the process, so equal text is that id.
		struct RecentName {
			const char *Data = nullptr;
			size_t Size = 0;
			uint32_t Id = Name::INVALID;
		};
		constexpr size_t RECENT_NAMES = 256;
		constinit thread_local std::array<RecentName, RECENT_NAMES> Recent{};

		RecentName &RecentSlot(std::string_view text) {
			const auto address = std::bit_cast<uintptr_t>(text.data());
			return Recent[((address >> 3) ^ (address >> 11) ^ text.size()) % RECENT_NAMES];
		}

		// The id of a text already interned, or INVALID.
		uint32_t LookUp(std::string_view text) {
			RecentName &recent = RecentSlot(text);
			if (recent.Data == text.data() && recent.Size == text.size()) {
				const std::string *const stored = StoredText(recent.Id);
				if (stored != nullptr && stored->size() == text.size() &&
					std::memcmp(stored->data(), text.data(), text.size()) == 0) {
					return recent.Id;
				}
			}

			auto &registry = Names();

			// **The hit is a read, and it is almost every call.** A process interns
			// each distinct name once and then constructs from that text for the
			// life of the run - a component name, a property name, a service name -
			// so the miss below happens a few thousand times at load and the lookup
			// here happens continuously.
			//
			// Taking the registry exclusively for that lookup is what the `Guard`
			// was made a `shared_mutex` to avoid, and it was still happening:
			// `engine.core.bench.names` measured the same total work at 23 ns a
			// lookup on one thread and 136 on eight, which is worse than serial and
			// is what full exclusion looks like.
			{
				std::shared_lock lock(registry.Guard);

				const auto existing = registry.Ids.find(text);
				if (existing != registry.Ids.end()) {
					recent = {text.data(), text.size(), existing->second};
					return existing->second;
				}
			}
			return Name::INVALID;
		}
	}

	Name::Name(std::string_view text) {
		if (text.empty()) {
			return;
		}
		Identifier = LookUp(text);
		if (IsValid()) {
			return;
		}

		// A miss. `shared_mutex` cannot upgrade, so the shared lock is dropped
		// and an exclusive one taken - which means another thread may have
		// interned this very text in between, and the lookup has to happen
		// again. **Without the re-check two threads that both missed would both
		// insert, and one text would have two ids** - which is precisely the
		// thing `Name` exists to make impossible.
		auto &registry = Names();
		std::lock_guard lock(registry.Guard);

		const auto existing = registry.Ids.find(text);
		if (existing != registry.Ids.end()) {
			Identifier = existing->second;
			return;
		}

		registry.Texts.emplace_back(text);
		Identifier = AllocateId(registry);

		// The key views the stored copy, not the caller's argument, which may
		// be a temporary.
		registry.Ids.emplace(std::string_view(registry.Texts.back()), Identifier);
		Bind(registry, Identifier, registry.Texts.back());
	}

	Name Name::Reserve(std::string_view text, uint32_t id) {
		if (text.empty() || id == INVALID) {
			return {};
		}

		auto &registry = Names();
		std::lock_guard lock(registry.Guard);

		const auto existing = registry.Ids.find(text);
		if (existing != registry.Ids.end()) {
			// Already interned. Agreeing is fine and idempotent; disagreeing is
			// two different pins for one name, which is a startup error.
			return existing->second == id ? Name(id) : Name();
		}

		if (StoredText(id) != nullptr) {
			// The id is taken by another name. Pinning it anyway would make two
			// names compare equal.
			return {};
		}

		registry.Texts.emplace_back(text);
		registry.Ids.emplace(std::string_view(registry.Texts.back()), id);
		Bind(registry, id, registry.Texts.back());

		return Name(id);
	}

	Name Name::FromId(uint32_t id) {
		return id != INVALID && StoredText(id) != nullptr ? Name(id) : Name();
	}

	Name FindName(std::string_view text) {
		return text.empty() ? Name() : Name::FromId(LookUp(text));
	}

	bool Name::Exists(std::string_view text) {
		auto &registry = Names();

		// Shared, and the header already promises it: "Whether `text` has been
		// interned, **without interning it**." A method that cannot write has no
		// business excluding the ones that only read.
		std::shared_lock lock(registry.Guard);
		return registry.Ids.find(text) != registry.Ids.end();
	}

	size_t Name::Count() {
		auto &registry = Names();
		std::shared_lock lock(registry.Guard);
		return registry.Texts.size();
	}

	std::string_view Name::Text() const {
		const std::string *const text = IsValid() ? StoredText(Identifier) : nullptr;
		return text != nullptr ? std::string_view(*text) : std::string_view();
	}
}
