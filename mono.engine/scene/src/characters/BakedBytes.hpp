#pragma once

// What the components holding one baked block of bytes share: their snapshot
// codec, their saved text and their size, each a `Data` and a `Revision`. Also
// the small reading helpers of the character components.

#include "../editable/SavedBlob.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Property.hpp>
#include <engine/ecs/Store.hpp>

#include <algorithm>
#include <cmath>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace engine::scene::detail {

	// The lowest and highest value a property takes, for its setter and its
	// reader both.
	struct FloatRange {
		float Low = 0.0f, High = 0.0f;
	};

	// Reads what `ClampedProperty` would have stored, so a row off the wire holds
	// nothing a script could not set.
	// @return `false`, with `value` as it was, for what is no number.
	inline bool ReadClamped(core::ByteReader &reader, float &value, const FloatRange &range) {
		const float read = reader.ReadFloat();
		if (reader.Failed() || std::isnan(read)) return false;
		value = std::clamp(read, range.Low, range.High);
		return true;
	}

	template <class T> void RegisterBakedBytes(const char *name) {
		ecs::Components::Register<T>(
			name,
			[](core::ByteWriter &writer, const void *source, size_t count) {
				const auto *rows = static_cast<const T *>(source);
				for (size_t index = 0; index < count; index++) {
					writer.WriteUInt32(static_cast<uint32_t>(rows[index].Data.size()));
					writer.WriteRaw(rows[index].Data.data(), rows[index].Data.size());
					writer.WriteUInt32(rows[index].Revision);
				}
			},
			[](core::ByteReader &reader, void *destination, size_t count) {
				auto *rows = static_cast<T *>(destination);
				for (size_t index = 0; index < count; index++) {
					T &row = rows[index];
					row = {};
					const uint32_t bytes = reader.ReadUInt32();
					if (bytes > T::MAXIMUM_BYTES || reader.Remaining() < sizeof(uint32_t) ||
						bytes > reader.Remaining() - sizeof(uint32_t)) {
						reader.Fail();
						return;
					}
					row.Data.resize(bytes);
					reader.ReadRaw(row.Data.data(), row.Data.size());
					// 0 is what a user holds before its first decode, so bytes never
					// carry it: they would be decoded again on every tick.
					row.Revision = reader.ReadUInt32();
					if (!row.Data.empty()) row.Revision = std::max(row.Revision, 1u);
				}
			}
		);
	}

	// Replaces the bytes and moves the revision, unless they are the same bytes.
	template <class T>
	bool SetBakedBytes(ecs::Store &store, ecs::Entity instance, std::span<const std::byte> bytes) {
		T *row = store.GetMutable<T>(instance);
		if (row == nullptr || bytes.size() > T::MAXIMUM_BYTES) return false;
		if (std::ranges::equal(row->Data, bytes)) return true;
		row->Data.assign(bytes.begin(), bytes.end());
		row->Revision = std::max(row->Revision + 1u, 1u);
		return true;
	}

	// The bytes as text, for documents. Hidden from scripts, which bake instead.
	template <class T, const std::string_view &Raw, const std::string_view &Packed>
	ecs::PropertyDescriptor BakedTextProperty(std::string_view name) {
		ecs::PropertyDescriptor property;
		property.Name = core::Name(name);
		property.Type = ecs::PropertyType::String;
		property.Size = sizeof(std::string);
		property.Scriptable = false;
		property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<T>()});
		property.Writes = property.Reads;
		property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
			const T *row = store.Get<T>(instance);
			if (row == nullptr) return false;
			*static_cast<std::string *>(out) =
				row->Data.empty() ? std::string() : EncodeSavedBlob(Packed, row->Data);
			return true;
		};
		property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
			const auto &text = *static_cast<const std::string *>(value);
			std::vector<std::byte> bytes;
			if (!text.empty() && !DecodeSavedBlob(text, Raw, Packed, T::MAXIMUM_BYTES, bytes)) return false;
			return SetBakedBytes<T>(store, instance, bytes);
		};
		return property;
	}

	template <class T> ecs::PropertyDescriptor BakedSizeProperty() {
		ecs::PropertyDescriptor property;
		property.Name = core::Name("DataSize");
		property.Type = ecs::PropertyType::Int32;
		property.Size = sizeof(int32_t);
		property.Kind = ecs::PropertyKind::Computed;
		property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<T>()});
		property.Writes = &ecs::ComponentSet::Intern({});
		property.Writable = false;
		property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
			const T *row = store.Get<T>(instance);
			if (row == nullptr) return false;
			*static_cast<int32_t *>(out) = static_cast<int32_t>(row->Data.size());
			return true;
		};
		return property;
	}

	// A component a running world holds and a save leaves empty.
	template <class T> void RegisterUnsavedRow(const char *name) {
		ecs::Components::Register<T>(
			name,
			[](core::ByteWriter &, const void *, size_t) {},
			[](core::ByteReader &, void *destination, size_t count) {
				auto *rows = static_cast<T *>(destination);
				for (size_t index = 0; index < count; index++)
					rows[index] = T{};
			}
		);
	}
}
