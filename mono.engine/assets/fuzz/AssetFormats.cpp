// The binary asset readers that take bytes from a store or a wire: clips, plain
// and compressed, pose libraries, meshes, plain and packed, and textures.
//
// Every input goes to every reader. Each has a magic number of its own, so the
// others turn it away at once.

#include <engine/assets/AnimationPose.hpp>
#include <engine/assets/CompressedAnimation.hpp>
#include <engine/assets/LocomotionSet.hpp>
#include <engine/assets/Mesh.hpp>
#include <engine/assets/PoseDatabase.hpp>
#include <engine/assets/TextureBlocks.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/core/Random.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace {
	using namespace engine;

	void Require(bool condition) {
		if (!condition) std::abort();
	}

	template <class Writes> std::vector<std::byte> Bytes(Writes &&writes) {
		core::ByteWriter writer;
		Require(writes(writer));
		return writer.TakeBytes();
	}

	// What a reader accepted is written, and what was written reads back to the
	// same bytes.
	template <class Data, class Read, class Write>
	void Settles(const Data &data, const Read &read, const Write &write) {
		const std::vector<std::byte> bytes =
			Bytes([&](core::ByteWriter &writer) { return write(writer, data); });
		core::ByteReader reader(bytes);
		Data back;
		Require(read(reader, back) && reader.AtEnd());
		Require(Bytes([&](core::ByteWriter &writer) { return write(writer, back); }) == bytes);
	}

	bool Turned(const core::CFrame &frame) {
		const float square = frame.QuaternionX * frame.QuaternionX + frame.QuaternionY * frame.QuaternionY +
							 frame.QuaternionZ * frame.QuaternionZ + frame.QuaternionW * frame.QuaternionW;
		return std::abs(square - 1.0f) < 0.05f && std::isfinite(frame.Position.X) &&
			   std::isfinite(frame.Position.Y) && std::isfinite(frame.Position.Z);
	}

	void CheckClip(std::span<const std::byte> bytes) {
		core::ByteReader first(bytes), second(bytes);
		assets::AnimationData keys;
		assets::PlayableClip clip;
		const bool read = assets::Animation::Read(first, keys);
		// A tool that expands a clip and a game that plays it judge it alike.
		Require(assets::PlayableClip::Read(second, clip) == read);
		if (!read) return;
		Require(keys.IsValid());
		Settles(keys, assets::Animation::Read, assets::Animation::Write);
		Require(clip.Duration() == keys.Duration);
		for (const assets::AnimationChannel &channel : keys.Channels)
			for (const float part : {-1.0f, 0.0f, 0.1f, 0.5f, 0.99f, 1.0f, 2.0f}) {
				core::CFrame played;
				Require(clip.SampleJoint(channel.Joint, keys.Duration * part, played));
				Require(Turned(played));
				(void)assets::SampleChannel(channel, keys.Duration * part);
			}
		for (const assets::AnimationCurve &curve : keys.Curves)
			(void)assets::SampleCurve(curve, keys.Duration * 0.3f);
	}

	void CheckLibrary(std::span<const std::byte> bytes) {
		core::ByteReader reader(bytes);
		assets::PoseDatabase library;
		if (!assets::PoseDatabase::Read(reader, library)) return;
		Settles(library, assets::PoseDatabase::Read, [](core::ByteWriter &writer, const auto &data) {
			return data.Write(writer);
		});
		const std::span<const assets::PoseDatabaseClip> clips = library.Clips();
		for (uint32_t index = 0; index < clips.size(); index++) {
			const assets::PoseDatabaseClip &clip = clips[index];
			for (const float time :
				 {-1.0f, 0.0f, clip.Duration * 0.5f, clip.Duration, std::numeric_limits<float>::max(), NAN}) {
				const uint32_t frame = library.FrameAt(index, time);
				Require(frame < library.FrameCount() && library.ClipOf(frame) == index);
				Require(library.TimeOf(frame) <= clip.Duration * 1.01f);
			}
		}
		const uint32_t frame = library.FrameCount() / 2;
		assets::PoseTrajectory ahead;
		ahead.Position[2] = {1.0f, 0.0f, -2.0f};
		ahead.Facing[2] = {0.0f, 0.0f, -1.0f};
		const assets::PoseDatabase::Row query = library.Query(frame, ahead);
		const assets::PoseMatch quick = library.Search(query), every = library.SearchEveryRow(query);
		Require(quick.Frame == every.Frame && quick.Cost == every.Cost);
	}

	void CheckMesh(std::span<const std::byte> bytes) {
		core::ByteReader reader(bytes);
		assets::MeshData mesh;
		if (!assets::Mesh::Read(reader, mesh)) return;
		Require(mesh.IsValid());
		Settles(mesh, assets::Mesh::Read, assets::Mesh::Write);
		// Packed once it rounds, so only that it still reads is promised.
		const std::vector<std::byte> packed =
			Bytes([&](core::ByteWriter &writer) { return assets::Mesh::WritePacked(writer, mesh); });
		core::ByteReader again(packed);
		assets::MeshData back;
		Require(assets::Mesh::Read(again, back) && again.AtEnd());
		Require(back.Indices == mesh.Indices && back.Morphs.size() == mesh.Morphs.size());
	}

	void CheckTexture(std::span<const std::byte> bytes) {
		core::ByteReader reader(bytes);
		assets::TextureData texture;
		if (!assets::Texture::Read(reader, texture)) return;
		Require(texture.IsValid());
		Settles(texture, assets::Texture::Read, assets::Texture::Write);
		assets::TextureData pixels;
		if (!assets::DecodeBlocks(texture, pixels)) return;
		Require(pixels.IsValid() && pixels.LevelCount() == texture.LevelCount());
	}

	void Check(std::span<const std::byte> bytes) {
		CheckClip(bytes);
		CheckLibrary(bytes);
		CheckMesh(bytes);
		CheckTexture(bytes);
	}

	// Two triangles on a rig of two joints, with two shapes.
	assets::MeshData Flag() {
		assets::MeshData mesh;
		mesh.JointCount = 2;
		mesh.Skeleton.resize(2);
		mesh.Skeleton[0].Name = "Pole";
		mesh.Skeleton[1].Name = "Tip";
		mesh.Skeleton[1].Parent = 0;
		for (uint32_t at = 0; at < 4; at++) {
			assets::MeshVertex vertex{};
			vertex.Position[0] = static_cast<float>(at % 2);
			vertex.Position[1] = static_cast<float>(at / 2);
			vertex.Normal[2] = 1.0f;
			vertex.TexCoord[0] = vertex.Position[0];
			vertex.Joints[1] = 1;
			vertex.Weights[0] = static_cast<uint16_t>(20'000 * at);
			vertex.Weights[1] = static_cast<uint16_t>(65'535 - vertex.Weights[0]);
			mesh.Vertices.push_back(vertex);
		}
		mesh.Indices = {0, 1, 2, 2, 1, 3};
		mesh.Submeshes.push_back({});
		mesh.Submeshes[0].IndexCount = 3;
		mesh.Submeshes[0].Material = "Cloth";
		mesh.Submeshes.push_back(mesh.Submeshes[0]);
		mesh.Submeshes[1].FirstIndex = 3;
		for (const char *name : {"Wave", "Furl"}) {
			assets::MorphTarget morph;
			morph.Name = name;
			morph.DefaultWeight = 0.25f;
			for (const uint32_t vertex : {1u, 3u}) {
				assets::MorphDelta delta{};
				delta.Vertex = vertex;
				delta.Position[2] = 0.5f;
				morph.Deltas.push_back(delta);
			}
			mesh.Morphs.push_back(std::move(morph));
		}
		mesh.ComputeBounds();
		return mesh;
	}

	// Noise whose blocks all say they are of the kind the decoder reads.
	assets::TextureData Blocks(assets::TextureFormat format) {
		assets::TextureData texture;
		texture.Format = format;
		texture.Width = texture.Height = 8;
		uint32_t drawn = 0;
		const auto level = [&](uint32_t side) {
			std::vector<std::byte> bytes(static_cast<size_t>(assets::LevelBytes(format, side, side)));
			for (std::byte &value : bytes)
				value = static_cast<std::byte>(core::Random::Bits(drawn++, 0xB10C));
			for (size_t at = 0; at + 16 <= bytes.size(); at += 16) {
				if (format == assets::TextureFormat::BC7_SRGB || format == assets::TextureFormat::BC7_UNORM)
					bytes[at] = std::byte{0x40};
				if (format != assets::TextureFormat::ASTC4X4_SRGB &&
					format != assets::TextureFormat::ASTC4X4_UNORM)
					continue;
				const bool alpha = at % 32 == 0;
				bytes[at] = alpha ? std::byte{0x42} : std::byte{0x53};
				bytes[at + 1] = alpha ? std::byte{0x80} : std::byte{0};
				bytes[at + 2] = std::byte{1};
				// The first colour is the darker one, here black.
				bytes[at + 3] &= std::byte{0xFE};
				for (const size_t byte : {4u, 6u}) {
					bytes[at + byte] &= std::byte{1};
					bytes[at + byte + 1] &= std::byte{0xFE};
				}
			}
			return bytes;
		};
		texture.Pixels = level(8);
		for (const uint32_t side : {4u, 2u, 1u})
			texture.Mips.push_back(level(side));
		return texture;
	}

	void WriteSeeds(const std::filesystem::path &directory) {
		std::filesystem::create_directories(directory);
		const auto seed = [&](const std::string &name, const std::vector<std::byte> &bytes) {
			// A seed no reader takes would leave its format to luck.
			Check(bytes);
			std::ofstream file(directory / name, std::ios::binary);
			file.write(
				reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size())
			);
			Require(file.good());
		};
		const std::vector<assets::MeshJoint> rig = assets::LocomotionRig();
		const std::vector<assets::LocomotionClip> clips = assets::MakeLocomotionSet();
		std::vector<assets::PoseDatabaseSource> sources;
		std::string error;
		for (const assets::LocomotionClip &clip : clips) {
			if (clip.Name != "Run" && clip.Name != "PivotLeft") continue;
			sources.push_back({clip.Name, &clip.Clip, clip.Looped});
			if (clip.Looped)
				seed("keys-" + clip.Name, Bytes([&](core::ByteWriter &writer) {
						 return assets::Animation::Write(writer, clip.Clip);
					 }));
			for (const float bound : {0.05f, 0.005f}) {
				assets::CompressionSettings settings;
				settings.MaximumError = bound;
				assets::CompressedAnimation packed;
				Require(assets::CompressAnimation(rig, clip.Clip, settings, packed, error));
				seed(
					"packed-" + clip.Name + (bound > 0.01f ? "-loose" : "-close"),
					Bytes([&](core::ByteWriter &writer) { return packed.Write(writer); })
				);
			}
		}
		Require(sources.size() == 2);
		assets::PoseDatabaseSettings settings;
		settings.SampleRate = 10.0f;
		assets::PoseDatabase library;
		Require(assets::BuildPoseDatabase(rig, sources, settings, library, error));
		seed("poses", Bytes([&](core::ByteWriter &writer) { return library.Write(writer); }));

		const assets::MeshData flag = Flag();
		seed("mesh", Bytes([&](core::ByteWriter &writer) { return assets::Mesh::Write(writer, flag); }));
		seed("mesh-packed", Bytes([&](core::ByteWriter &writer) {
				 return assets::Mesh::WritePacked(writer, flag);
			 }));

		for (auto format = assets::TextureFormat::BC1_SRGB; format <= assets::LAST_TEXTURE_FORMAT;
			 format = static_cast<assets::TextureFormat>(static_cast<uint8_t>(format) + 1)) {
			const assets::TextureData texture = Blocks(format);
			assets::TextureData decoded;
			Require(assets::DecodeBlocks(texture, decoded));
			seed("blocks-" + std::to_string(static_cast<int>(format)), Bytes([&](core::ByteWriter &writer) {
					 return assets::Texture::Write(writer, texture);
				 }));
		}
		assets::TextureData sheet;
		sheet.Width = sheet.Height = 4;
		sheet.Pixels.assign(64, std::byte{0x7F});
		sheet.FlipbookSide = 2;
		sheet.FlipbookFrames = 3;
		sheet.FlipbookFrameDurations = {0.1f, 0.2f, 0.3f};
		seed("flipbook", Bytes([&](core::ByteWriter &writer) {
				 return assets::Texture::Write(writer, sheet);
			 }));
	}
}

extern "C" int LLVMFuzzerInitialize(int *count, char ***arguments) {
	if (*count != 3 || std::string_view((*arguments)[1]) != "--write-seeds") return 0;
	WriteSeeds((*arguments)[2]);
	std::exit(0);
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *input, size_t size) {
	Check(std::as_bytes(std::span(input, size)));
	return 0;
}
