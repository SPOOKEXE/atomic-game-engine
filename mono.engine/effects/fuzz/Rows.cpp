#include <engine/core/Bytes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/effects/Registration.hpp>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <new>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Rows of scene and effect components, as a server or a file hands them over.
//
// The first two bytes choose the component and which of its two forms follows.
// Components whose reader copies the struct as it stands are left out: they have
// no reader of their own to test.
namespace {
	using engine::core::ByteReader;
	using engine::core::ByteWriter;
	using engine::ecs::TypeDescriptor;

	void Require(bool condition, const TypeDescriptor &type, const char *what) {
		if (condition) return;
		std::cerr << type.Name.Text() << ": " << what << '\n';
		std::abort();
	}

	// One default value of a component the fuzzer only knows by its descriptor.
	class Row {
	  public:
		explicit Row(const TypeDescriptor &type)
			: Type(type),
			  Value(::operator new(std::max<size_t>(type.Size, 1), std::align_val_t(type.Alignment))) {
			Type.DefaultConstruct(Value, 1);
		}
		~Row() {
			Type.Destruct(Value, 1);
			::operator delete(Value, std::align_val_t(Type.Alignment));
		}
		Row(const Row &) = delete;
		Row &operator=(const Row &) = delete;

		void *Get() {
			return Value;
		}

		std::vector<std::byte> Written() const {
			ByteWriter writer;
			Type.Write(writer, Value, 1);
			return {writer.Bytes().begin(), writer.Bytes().end()};
		}

	  private:
		const TypeDescriptor &Type;
		void *Value;
	};

	// Sorted by name, so a saved input keeps its component between runs.
	const std::vector<const TypeDescriptor *> &Types() {
		static const std::vector<const TypeDescriptor *> types = [] {
			engine::effects::RegisterEffectComponents();
			std::vector<const TypeDescriptor *> out;
			for (size_t id = 0; id < engine::ecs::Components::Count(); ++id) {
				const TypeDescriptor &type =
					engine::ecs::Components::Describe(static_cast<engine::ecs::ComponentId>(id));
				if (type.Serialisable && !type.RawSerialisation && type.DefaultConstruct != nullptr)
					out.push_back(&type);
			}
			std::ranges::sort(out, {}, [](const TypeDescriptor *type) { return type->Name.Text(); });
			return out;
		}();
		return types;
	}
}

extern "C" int LLVMFuzzerInitialize(int *count, char ***arguments) {
	const auto &types = Types();
	if (types.empty() || types.size() > 256) {
		std::cerr << types.size() << " components do not fit the byte that chooses one\n";
		std::abort();
	}
	if (*count != 3 || std::string_view((*arguments)[1]) != "--write-seeds") return 0;
	const std::filesystem::path directory((*arguments)[2]);
	std::filesystem::create_directories(directory);
	size_t seeds = 0;
	for (size_t index = 0; index < types.size(); ++index) {
		const TypeDescriptor &type = *types[index];
		Row row(type);
		for (const bool wire : {false, true}) {
			if (wire && !type.Wire.Present()) continue;
			ByteWriter writer;
			writer.WriteUInt8(static_cast<uint8_t>(index));
			writer.WriteUInt8(wire ? 1 : 0);
			(wire ? type.Wire.Write : type.Write)(writer, row.Get(), 1);
			std::ofstream file(
				directory / (std::string(type.Name.Text()) + (wire ? ".wire" : ".row")), std::ios::binary
			);
			const auto bytes = writer.Bytes();
			file.write(
				reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size())
			);
			Require(file.good(), type, "its seed was not written");
			++seeds;
		}
	}
	std::cout << "wrote " << seeds << " rows of " << types.size() << " components\n";
	std::exit(0);
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *input, size_t size) {
	if (size < 2) return 0;
	const auto &types = Types();
	const TypeDescriptor &type = *types[input[0] % types.size()];
	const bool wire = (input[1] & 1) != 0 && type.Wire.Present();
	ByteReader reader(std::as_bytes(std::span(input + 2, size - 2)));
	Row row(type);
	(wire ? type.Wire.Read : type.Read)(reader, row.Get(), 1);

	// A refused row is still a value somebody destroys, and may write.
	const std::vector<std::byte> written = row.Written();
	if (reader.Failed()) return 0;

	// What a reader accepted it accepts again, and holds it to the same limits.
	Row again(type);
	ByteReader second(written);
	type.Read(second, again.Get(), 1);
	Require(!second.Failed(), type, "refuses what it accepted");
	Require(second.AtEnd(), type, "leaves bytes it wrote");
	Require(again.Written() == written, type, "reads back as something else");
	return 0;
}
