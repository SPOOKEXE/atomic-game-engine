// `GltfService`: binary glTF (`.glb`) bytes to and from a scene table, in
// both languages. The codec and the scene's shape are `GltfCodec.hpp`'s.
//
//   GltfService:Encode(scene) -> buffer
//   GltfService:Decode(glb, scale?) -> scene
//   GltfService:ReadDocument(glb) -> { Document = table, Binary = buffer }
//   GltfService:ReadAccessor(glb, accessor) -> { number }
//
// Malformed scenes and bytes raise with the codec's reason.

#include <engine/script/GltfCodec.hpp>
#include <engine/script/ScriptCall.hpp>
#include <engine/script/ServiceCatalogue.hpp>
#include <engine/script/ServiceSurface.hpp>

#include <array>
#include <cmath>
#include <string>

namespace engine::script {

	namespace {
		// The largest `.glb` a script may hand in.
		constexpr size_t MAXIMUM_GLB_BYTES = size_t(512) << 20;

		gltf::Parts SplitArgument(ScriptCall &call, const char *method) {
			const std::vector<std::byte> bytes = call.AsBytes(0, MAXIMUM_GLB_BYTES);
			gltf::Parts parts;
			std::string failure;
			if (!gltf::Split(bytes, parts, failure))
				call.Raise((std::string(method) + ": " + failure).c_str());
			return parts;
		}

		void Encode(ScriptCall &call) {
			ScriptValue scene;
			CodecStatus why = CodecStatus::Ok;
			if (!call.ReadValue(0, scene, why)) call.Raise((std::string("Encode: ") + Describe(why)).c_str());
			std::vector<std::byte> glb;
			std::string failure;
			if (!gltf::Encode(scene, glb, failure)) call.Raise(("Encode: " + failure).c_str());
			call.ReturnBytes(glb);
		}

		void Decode(ScriptCall &call) {
			const gltf::Parts parts = SplitArgument(call, "Decode");
			const double scale = call.IsNil(1) ? 1.0 : call.AsNumber(1);
			ScriptValue scene;
			std::string failure;
			if (!gltf::DecodeScene(parts, scale, scene, failure)) call.Raise(("Decode: " + failure).c_str());
			call.ReturnValue(scene);
		}

		void ReadDocument(ScriptCall &call) {
			const gltf::Parts parts = SplitArgument(call, "ReadDocument");
			ScriptValue record(ValueTag::Map);
			record.Entries.emplace_back("Document", parts.Document);
			const std::array<ScriptCall::NamedBytes, 1> buffers{{{"Binary", parts.Binary}}};
			call.ReturnRecord(record, buffers);
		}

		void ReadAccessor(ScriptCall &call) {
			const gltf::Parts parts = SplitArgument(call, "ReadAccessor");
			const double index = call.AsNumber(1);
			if (!(index >= 0) || index != std::floor(index))
				call.Raise("ReadAccessor: the accessor is a whole number from 0");
			std::vector<double> values;
			std::string failure;
			if (!gltf::ReadAccessor(parts, size_t(index), values, failure))
				call.Raise(("ReadAccessor: " + failure).c_str());
			ScriptValue out(ValueTag::Array);
			out.Items.reserve(values.size());
			for (double value : values) {
				ScriptValue number(ValueTag::Number);
				number.Number = value;
				out.Items.push_back(std::move(number));
			}
			call.ReturnValue(out);
		}

		constexpr std::array<ServiceMethod, 4> GLTF_METHODS{{
			{"Encode", Encode},
			{"Decode", Decode},
			{"ReadDocument", ReadDocument},
			{"ReadAccessor", ReadAccessor},
		}};
	}

	const ServiceSurface &GltfServiceSurface() {
		static const ServiceSurface SURFACE = [] {
			ServiceSurface surface;
			surface.Name = "GltfService";
			surface.Methods = GLTF_METHODS;
			return surface;
		}();
		return SURFACE;
	}
}
