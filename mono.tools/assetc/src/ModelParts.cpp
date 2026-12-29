#include "ModelParts.hpp"

#include <engine/assets/Resample.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <set>

namespace assetc {

	namespace {
		using engine::assets::MaterialData;
		using engine::assets::TextureData;
		using engine::assets::TextureFormat;
		using engine::bake::ImportedMap;
		using engine::bake::ImportedMaterial;
		using engine::bake::ImportSeverity;

		constexpr std::string_view TEXTURE = ".atex";
		// The same image read as numbers instead of colour.
		constexpr std::string_view LINEAR_TEXTURE = ".linear.atex";

		// Side of a texture that holds one value: one block, so it compresses.
		constexpr uint32_t CONSTANT_SIDE = 4;

		std::byte ToByte(double value) {
			return static_cast<std::byte>(std::lround(std::clamp(value, 0.0, 1.0) * 255.0));
		}

		double FromSRGB(double value) {
			return value <= 0.04045 ? value / 12.92 : std::pow((value + 0.055) / 1.055, 2.4);
		}

		double ToSRGB(double value) {
			return value <= 0.0031308 ? value * 12.92 : 1.055 * std::pow(value, 1.0 / 2.4) - 0.055;
		}

		TextureData Blank(uint32_t width, uint32_t height, TextureFormat format) {
			TextureData out;
			out.Width = width;
			out.Height = height;
			out.Format = format;
			out.Pixels.resize(static_cast<size_t>(width) * height * 4);
			return out;
		}

		// The pixels alone, four channels, read as numbers or as colour.
		bool Channels(const TextureData &image, bool numeric, TextureData &out) {
			if (image.Format != TextureFormat::RGBA8 && image.Format != TextureFormat::RGBA8_LINEAR)
				return false;
			out = Blank(
				image.Width, image.Height, numeric ? TextureFormat::RGBA8_LINEAR : TextureFormat::RGBA8
			);
			out.Pixels = image.Pixels;
			return true;
		}

		std::string WithoutSuffix(std::string_view path) {
			const size_t dot = path.find_last_of('.');
			if (dot == std::string_view::npos || path.find('/', dot) != std::string_view::npos)
				return std::string(path);
			return std::string(path.substr(0, dot));
		}

		std::string Hex(std::byte value) {
			constexpr char digits[] = "0123456789abcdef";
			const auto number = std::to_integer<unsigned>(value);
			return {digits[number >> 4], digits[number & 15]};
		}

		class Converter {
		  public:
			Converter(
				const std::string &source,
				const ModelImages &images,
				ModelParts &out,
				std::vector<Note> &notes
			)
				: Source(source), Images(images), Out(out), Notes(notes) {}

			// The asset an image becomes, or empty when it cannot be had.
			std::string Colour(const std::string &image, const std::string &material) {
				if (image.empty()) return {};
				const ModelImage found = Images.Find(image, material);
				if (!found.Found || !found.Published.empty()) return found.Published;
				const TextureData *held = Images.Pixels(image, material);
				if (held == nullptr) return {};
				TextureData pixels;
				if (!Channels(*held, false, pixels)) return Unreadable(image, material);
				return Keep(NameOf(found, image, TEXTURE), std::move(pixels));
			}

			std::string Numbers(const std::string &image, const std::string &material) {
				if (image.empty()) return {};
				const ModelImage found = Images.Find(image, material);
				const TextureData *held = found.Found ? Images.Pixels(image, material) : nullptr;
				if (held == nullptr) return {};
				TextureData pixels;
				if (!Channels(*held, true, pixels)) return Unreadable(image, material);
				return Keep(NameOf(found, image, LINEAR_TEXTURE), std::move(pixels));
			}

			// Light the material gives off, with its factor in the pixels.
			std::string Emissive(const ImportedMaterial &material) {
				std::array<double, 3> factor{
					material.Emissive[0], material.Emissive[1], material.Emissive[2]
				};
				const double brightest = *std::max_element(factor.begin(), factor.end());
				if (material.EmissiveMap.empty()) {
					if (!(brightest > 0.0)) return {};
				} else if (!(brightest > 0.0)) {
					factor = {1.0, 1.0, 1.0};
				}
				if (brightest > 1.0) {
					Warn(material.Name, "its light is brighter than 1, and the emissive map stops at 1");
					for (double &channel : factor)
						channel /= brightest;
				}
				if (material.EmissiveMap.empty()) {
					TextureData flat = Blank(CONSTANT_SIDE, CONSTANT_SIDE, TextureFormat::RGBA8);
					const std::array<std::byte, 4> pixel{
						ToByte(ToSRGB(factor[0])),
						ToByte(ToSRGB(factor[1])),
						ToByte(ToSRGB(factor[2])),
						std::byte{255},
					};
					Fill(flat, pixel);
					return Keep(
						ModelPartName(
							Source, "emissive-" + Hex(pixel[0]) + Hex(pixel[1]) + Hex(pixel[2]), TEXTURE
						),
						std::move(flat)
					);
				}
				if (factor == std::array<double, 3>{1.0, 1.0, 1.0})
					return Colour(material.EmissiveMap, material.Name);
				const TextureData *held = PixelsOf(material.EmissiveMap, material.Name);
				if (held == nullptr) return {};
				TextureData pixels;
				if (!Channels(*held, false, pixels)) return Unreadable(material.EmissiveMap, material.Name);
				// One table a channel: light is multiplied in linear light.
				for (size_t channel = 0; channel < 3; channel++) {
					std::array<std::byte, 256> table;
					for (size_t value = 0; value < table.size(); value++)
						table[value] =
							ToByte(ToSRGB(FromSRGB(static_cast<double>(value) / 255.0) * factor[channel]));
					for (size_t at = channel; at < pixels.Pixels.size(); at += 4)
						pixels.Pixels[at] = table[std::to_integer<size_t>(pixels.Pixels[at])];
				}
				return Keep(ModelPartName(Source, material.Name + "-emissive", TEXTURE), std::move(pixels));
			}

			// Occlusion, roughness, metalness and height, as one packed texture.
			void Surface(const ImportedMaterial &material, MaterialData &into) {
				struct Slot {
					const ImportedMap *Map;
					// Multiplies the map, and stands alone without one.
					double Factor;
					// What the engine uses when nothing says otherwise.
					double Default;
					// Where the packed texture holds it.
					uint8_t Channel;
					uint8_t *Selector;
				};
				std::array<Slot, 4> slots{{
					{&material.Occlusion, 1.0, 1.0, 0, &into.OcclusionChannel},
					{&material.Roughness, material.RoughnessFactor, 2.0, 1, &into.RoughnessChannel},
					{&material.Metalness, material.MetalnessFactor, 0.0, 2, &into.MetalnessChannel},
					{&material.Height, 1.0, 1.0, 3, &into.HeightChannel},
				}};

				// As it stands: one image holds every mapped value, no factor
				// changes one, and what has no map is what the engine assumes.
				const std::string *only = nullptr;
				bool plain = true;
				for (const Slot &slot : slots) {
					if (slot.Map->Image.empty()) {
						plain = plain && slot.Factor == slot.Default;
						continue;
					}
					plain = plain && slot.Factor == 1.0 && (only == nullptr || *only == slot.Map->Image);
					only = &slot.Map->Image;
				}
				if (plain && only != nullptr) {
					into.PackedPbrMap = Numbers(*only, material.Name);
					if (into.PackedPbrMap.empty()) return;
					for (const Slot &slot : slots)
						if (!slot.Map->Image.empty()) *slot.Selector = slot.Map->Channel;
					return;
				}

				std::array<const TextureData *, 4> found{};
				uint32_t width = CONSTANT_SIDE;
				uint32_t height = CONSTANT_SIDE;
				for (size_t index = 0; index < slots.size(); index++) {
					if (slots[index].Map->Image.empty()) continue;
					found[index] = PixelsOf(slots[index].Map->Image, material.Name);
					if (found[index] == nullptr) continue;
					width = std::max(width, found[index]->Width);
					height = std::max(height, found[index]->Height);
				}

				TextureData packed = Blank(width, height, TextureFormat::RGBA8_LINEAR);
				bool mapped = false;
				std::string values;
				for (size_t index = 0; index < slots.size(); index++) {
					const Slot &slot = slots[index];
					TextureData sized;
					const TextureData *from = found[index];
					if (from != nullptr) {
						TextureData numbers;
						if (!Channels(*from, true, numbers)) {
							Unreadable(slot.Map->Image, material.Name);
							from = nullptr;
						} else if (numbers.Width == width && numbers.Height == height) {
							sized = std::move(numbers);
						} else if (!engine::assets::ResizeImage(numbers, width, height, sized)) {
							Unreadable(slot.Map->Image, material.Name);
							from = nullptr;
						}
					}
					// Height has no scalar, so without a map it is not claimed.
					if (from != nullptr || index != 3) *slot.Selector = slot.Channel;
					const std::byte flat = ToByte(slot.Factor);
					values += Hex(flat);
					for (size_t pixel = 0; pixel < packed.Pixels.size(); pixel += 4) {
						packed.Pixels[pixel + slot.Channel] =
							from == nullptr
								? flat
								: ToByte(
									  std::to_integer<int>(sized.Pixels[pixel + slot.Map->Channel]) / 255.0 *
									  slot.Factor
								  );
					}
					mapped = mapped || from != nullptr;
				}
				into.PackedPbrMap = Keep(
					mapped ? ModelPartName(Source, material.Name + "-surface", TEXTURE)
						   : ModelPartName(Source, "surface-" + values, TEXTURE),
					std::move(packed)
				);
			}

			// Light that comes through, as `Scattering` and its map. The grains stay as strong as
			// `Sparkle` says, for whoever turns them on.
			void Scatter(const ImportedMaterial &material, MaterialData &into) {
				into.Scattering = std::clamp(material.DiffuseTransmission, 0.0f, 1.0f);
				const ImportedMap &map = material.DiffuseTransmissionMap;
				if (into.Scattering <= 0.0f || map.Image.empty()) return;
				const TextureData *held = PixelsOf(map.Image, material.Name);
				if (held == nullptr) return;
				TextureData pixels;
				if (!Channels(*held, true, pixels)) {
					Unreadable(map.Image, material.Name);
					return;
				}
				for (size_t at = 0; at < pixels.Pixels.size(); at += 4) {
					const std::byte share = pixels.Pixels[at + map.Channel];
					pixels.Pixels[at] = std::byte{255};
					pixels.Pixels[at + 1] = share;
					pixels.Pixels[at + 2] = std::byte{0};
					pixels.Pixels[at + 3] = std::byte{255};
				}
				into.ScatterMap =
					Keep(ModelPartName(Source, material.Name + "-scatter", TEXTURE), std::move(pixels));
			}

			void Warn(const std::string &node, std::string reason) {
				Notes.push_back({ImportSeverity::Warning, Source, node, std::move(reason)});
			}

		  private:
			const TextureData *PixelsOf(const std::string &image, const std::string &material) {
				return Images.Find(image, material).Found ? Images.Pixels(image, material) : nullptr;
			}

			static void Fill(TextureData &image, const std::array<std::byte, 4> &pixel) {
				for (size_t at = 0; at < image.Pixels.size(); at += 4)
					std::copy(pixel.begin(), pixel.end(), image.Pixels.begin() + static_cast<ptrdiff_t>(at));
			}

			// An image beside the model names its copies, so two models that share
			// one share the copy. One inside the model belongs to the model.
			std::string
			NameOf(const ModelImage &found, const std::string &image, std::string_view extension) const {
				return found.Source.empty() ? ModelPartName(Source, image, extension)
											: WithoutSuffix(found.Source) + std::string(extension);
			}

			std::string Unreadable(const std::string &image, const std::string &material) {
				Warn(material, "its map '" + image + "' holds pixels a material map cannot use");
				return {};
			}

			// Two images can shorten to one name. The later one is counted on.
			std::string Keep(const std::string &name, TextureData pixels) {
				std::string free = name;
				for (size_t copy = 2;; copy++) {
					const auto [held, added] = Out.Textures.try_emplace(free, std::move(pixels));
					if (added ||
						(held->second.Width == pixels.Width && held->second.Height == pixels.Height &&
						 held->second.Format == pixels.Format && held->second.Pixels == pixels.Pixels))
						return free;
					const size_t dot = name.size() - TEXTURE.size();
					free = name.substr(0, dot) + "-" + std::to_string(copy) + name.substr(dot);
				}
			}

			const std::string &Source;
			const ModelImages &Images;
			ModelParts &Out;
			std::vector<Note> &Notes;
		};
	}

	std::string ModelPartName(std::string_view model, std::string_view part, std::string_view extension) {
		const size_t slash = part.find_last_of("/\\");
		if (slash != std::string_view::npos) part.remove_prefix(slash + 1);
		// A material may be called `Metal.001`, so only an image's extension goes.
		for (const std::string_view known :
			 {".png",
			  ".jpg",
			  ".jpeg",
			  ".bmp",
			  ".gif",
			  ".psd",
			  ".tga",
			  ".dds",
			  ".webp",
			  ".tif",
			  ".tiff",
			  ".exr"})
			if (part.size() > known.size() && part.ends_with(known)) part.remove_suffix(known.size());

		std::string out = WithoutSuffix(model);
		out += '.';
		if (part.empty()) out += "unnamed";
		for (const char letter : part) {
			const auto byte = static_cast<unsigned char>(letter);
			const bool kept = byte >= 0x80 || (letter >= '0' && letter <= '9') ||
							  (letter >= 'a' && letter <= 'z') || (letter >= 'A' && letter <= 'Z') ||
							  letter == '-' || letter == '_' || letter == '.';
			out += kept ? letter : '_';
		}
		out += extension;
		return out;
	}

	size_t ConvertModelParts(
		engine::bake::ImportedModel &model,
		const std::string &source,
		const ModelImages &images,
		ModelParts &out,
		std::vector<Note> &notes
	) {
		Converter convert(source, images, out, notes);

		std::set<std::string> used;
		size_t missing = 0;
		for (engine::assets::Submesh &submesh : model.Mesh.Submeshes) {
			used.insert(submesh.Material);
			if (submesh.Texture.empty()) continue;
			submesh.Texture = convert.Colour(submesh.Texture, submesh.Material);
			if (submesh.Texture.empty()) missing++;
		}

		for (const ImportedMaterial &material : model.Materials) {
			if (!used.contains(material.Name)) continue;
			MaterialData made;
			made.ColourMap = convert.Colour(material.BaseColourMap, material.Name);
			made.NormalMap = convert.Numbers(material.NormalMap, material.Name);
			made.EmissiveMap = convert.Emissive(material);
			convert.Surface(material, made);
			convert.Scatter(material, made);
			made.TransmissionFactor = std::clamp(material.Transmission, 0.0f, 1.0f);
			made.IndexOfRefraction = std::clamp(material.IndexOfRefraction, 1.0f, 3.0f);

			const std::string name = ModelPartName(source, material.Name, ".amat");
			if (!out.Materials.emplace(name, std::move(made)).second)
				convert.Warn(
					material.Name,
					"another material of this file is also called " + name + ", and the first one keeps it"
				);
		}
		return missing;
	}
}
