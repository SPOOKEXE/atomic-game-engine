#pragma once

// What jobs work out of a chunk and other jobs need as well: each patch is made by the first who
// asks for it and read by all.

#include "Squares.hpp"

#include <cstddef>
#include <cstdint>
#include <list>
#include <map>
#include <memory>
#include <mutex>
#include <span>
#include <utility>
#include <vector>

namespace engine::vegetation {

	// @tparam Content What a patch holds, with a `size_t Weight() const`.
	//
	// Every method is threadsafe.
	template <class Content> class KeptPatches {
	  public:
		using Patch = std::shared_ptr<const Content>;

		// @param most The weight that is kept. Past it go those nobody has asked for the longest.
		explicit KeptPatches(size_t most) : Most(most) {}

		// The patches of some chunks, in the order of `keys`. One that somebody else is at is waited for
		// last, so that two who want the same ones share the work.
		//
		// @param level What sort of patch. Making one may take patches of lower levels alone, or two
		//              who wait for each other would wait for ever.
		// @param make  `void(ChunkKey key, Content &out)`. What it makes follows from level and key.
		template <class Make>
		std::vector<Patch> Take(uint32_t level, std::span<const ChunkKey> keys, const Make &make) {
			std::vector<std::shared_ptr<Row>> rows;
			rows.reserve(keys.size());
			{
				const std::scoped_lock lock(Guard);
				for (const ChunkKey &key : keys)
					rows.push_back(Find({level, key}));
			}
			std::vector<Patch> out(keys.size());
			for (const bool wait : {false, true})
				for (size_t at = 0; at < keys.size(); ++at) {
					if (out[at] != nullptr) continue;
					std::unique_lock own(rows[at]->Guard, std::defer_lock);
					if (wait)
						own.lock();
					else if (!own.try_lock())
						continue;
					if (rows[at]->Made == nullptr) {
						auto made = std::make_shared<Content>();
						make(keys[at], *made);
						rows[at]->Made = std::move(made);
						Weigh({level, keys[at]}, rows[at]);
					}
					out[at] = rows[at]->Made;
				}
			return out;
		}

		// Lets go of all of them. Who has taken one keeps it.
		void Clear() {
			const std::scoped_lock lock(Guard);
			Rows.clear();
			Order.clear();
			Held = 0;
		}
		size_t Weight() const {
			const std::scoped_lock lock(Guard);
			return Held;
		}

	  private:
		using Name = std::pair<uint32_t, ChunkKey>;
		struct Row {
			std::mutex Guard;
			Patch Made;
		};
		struct Place {
			std::shared_ptr<Row> Of;
			std::list<Name>::iterator At;
			size_t Weight = 0;
		};

		// Under `Guard`.
		std::shared_ptr<Row> Find(const Name &name) {
			const auto [place, added] = Rows.try_emplace(name);
			if (added) {
				place->second = {std::make_shared<Row>(), Order.insert(Order.begin(), name)};
			} else {
				Order.splice(Order.begin(), Order, place->second.At);
			}
			return place->second.Of;
		}
		void Weigh(const Name &name, const std::shared_ptr<Row> &row) {
			const std::scoped_lock lock(Guard);
			const auto place = Rows.find(name);
			if (place == Rows.end() || place->second.Of != row) return;
			Held += place->second.Weight = row->Made->Weight();
			while (Held > Most && Order.back() != name) {
				const auto last = Rows.find(Order.back());
				Held -= last->second.Weight;
				Rows.erase(last);
				Order.pop_back();
			}
		}

		const size_t Most;
		mutable std::mutex Guard;
		std::map<Name, Place> Rows;
		// The last that was asked for first.
		std::list<Name> Order;
		size_t Held = 0;
	};
}
