#include "portal/PortalPlayerIdentity.hpp"

#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/render/portal/PortalGeometryDraw.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/cameras/CameraContinuation.hpp>
#include <engine/scene/cameras/SurfaceCameras.hpp>
#include <engine/scene/portals/PortalCrossing.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <functional>
#include <limits>

namespace engine::render {
	namespace {
		constexpr std::array<std::string_view, 4> ALPHA{"overlay", "transparency", "tint-mask", "opaque"};
		constexpr std::array<std::string_view, 2> RESAMPLE{"default", "pixelated"};
		PortalGeometryPose Pose(const core::CFrame &frame) {
			const auto rotation = frame.Rotation();
			return {
				frame.Position.X,
				frame.Position.Y,
				frame.Position.Z,
				rotation.x,
				rotation.y,
				rotation.z,
				rotation.w
			};
		}
		core::CFrame Pose(const PortalGeometryPose &pose) {
			return {core::Vector3{pose[0], pose[1], pose[2]}, glm::quat(pose[6], pose[3], pose[4], pose[5])};
		}
		std::array<float, 3> Vector(const core::Vector3 &value) {
			return {value.X, value.Y, value.Z};
		}
		std::array<float, 3> Colour(const core::Color3 &value) {
			return {value.R, value.G, value.B};
		}
	}
	bool EncodePortalDraws(
		ecs::Store &source,
		std::span<const scene::DrawInstance> rows,
		std::span<const core::CFrame> joints,
		std::vector<std::byte> &out,
		std::string &error
	) {
		error = "invalid source portal geometry";
		if (rows.size() > MAX_PORTAL_GEOMETRY_ROWS) {
			return false;
		}
		PortalGeometry geometry;
		geometry.PresentationSeconds = source.Time().Elapsed;
		for (const auto &draw : rows) {
			if (draw.SkinFirst > joints.size() || draw.SkinCount > joints.size() - draw.SkinFirst ||
				draw.SkinCount > MAX_PORTAL_GEOMETRY_JOINTS - geometry.Joints.size() ||
				static_cast<size_t>(draw.Alpha) >= ALPHA.size() ||
				static_cast<size_t>(draw.Resample) >= RESAMPLE.size()) {
				return false;
			}
			PortalGeometryRow row;
			if (!draw.SourceWorld.IsValid() || draw.SourceWorld.Text() == source.Name()) {
				if (source.Alive(ecs::Entity(draw.Source)))
					row.Name = source.GetFullName(ecs::Entity(draw.Source));
				const ecs::Entity root(draw.Rig);
				auto player = scene::PlayerOf(source, source.ParentOf(root));
				if (const auto *held = source.Resource<scene::CameraCharacterHold>();
					held && held->Active && root != ecs::NULL_ENTITY && root == held->SourceRoot)
					player = held->Player;
				if (const auto *identity = source.Get<scene::PlayerIdentity>(player))
					row.Player = std::to_string(identity->UserId);
				row.BodyKeyHigh = draw.BodyKeyHigh;
				row.BodyKeyLow = draw.BodyKeyLow;
				row.BodyGeneration = draw.BodyGeneration;
				if (row.BodyKeyHigh == 0 && row.BodyKeyLow == 0) {
					const ecs::Entity body(draw.Rig != 0 ? draw.Rig : draw.Source);
					if (const auto *identity = source.Get<scene::BodyIdentity>(body)) {
						row.BodyKeyHigh = identity->Key.High;
						row.BodyKeyLow = identity->Key.Low;
						row.BodyGeneration = identity->Generation;
					}
				}
			}
			const std::array names{
				draw.Mesh,
				draw.Texture,
				draw.NormalMap,
				draw.RoughnessMap,
				draw.OcclusionMap,
				draw.HeightMap,
				draw.MetalnessMap,
				draw.EmissiveMap,
				draw.PackedPbrMap,
				draw.Shader
			};
			for (size_t index = 0; index < names.size(); ++index) {
				row.Assets[index] = names[index].Text();
			}
			row.Pose = Pose(draw.Frame);
			row.PackedPbrChannels = {
				draw.RoughnessChannel, draw.OcclusionChannel, draw.HeightChannel, draw.MetalnessChannel
			};
			row.HalfExtent = Vector(draw.HalfExtent);
			row.Tint = Colour(draw.Tint);
			row.SurfaceColour = Colour(draw.SurfaceColour);
			row.EmissiveTint = Colour(draw.EmissiveTint);
			row.EmissiveStrength = draw.EmissiveStrength;
			row.Transparency = draw.Transparency;
			row.AlphaCutoff = draw.AlphaCutoff;
			row.SeamPlane = {draw.SeamNormal.X, draw.SeamNormal.Y, draw.SeamNormal.Z, draw.SeamOffset};
			row.SeamFirst = Vector(draw.SeamFirst);
			row.SeamSecond = Vector(draw.SeamSecond);
			row.SeamCentre = Vector(draw.SeamCentre);
			row.SeamMask = draw.SeamMask;
			row.SeamLight = Vector(draw.SeamLight);
			row.Alpha = ALPHA[static_cast<size_t>(draw.Alpha)];
			row.Resample = RESAMPLE[static_cast<size_t>(draw.Resample)];
			row.CastShadow = draw.CastShadow;
			row.EffectCount = draw.Effects.Count;
			for (size_t index = 0; index < row.EffectCount; ++index) {
				const auto &sourceEffect = draw.Effects.Attachments[index];
				auto &effect = row.Effects[index];
				effect.Node = sourceEffect.Node.Text();
				effect.SelectionMask = sourceEffect.SelectionMask;
				effect.Order = sourceEffect.Order;
				effect.Revision = sourceEffect.Revision;
				effect.Stage = static_cast<uint8_t>(sourceEffect.Stage);
				effect.Enabled = sourceEffect.Enabled;
			}
			if (draw.SkinCount != 0) {
				row.FirstJoint = static_cast<uint32_t>(geometry.Joints.size());
				row.JointCount = draw.SkinCount;
				for (const auto &joint : joints.subspan(draw.SkinFirst, draw.SkinCount)) {
					geometry.Joints.push_back(Pose(joint));
				}
			}
			geometry.Rows.push_back(std::move(row));
		}
		return EncodePortalGeometry(geometry, out, error);
	}
	bool RemoveRetainedPortalBody(
		const ecs::Store &store,
		std::string_view player,
		std::vector<scene::DrawInstance> &rows,
		std::span<const uint32_t> importedRows,
		std::vector<uint32_t> &eyeHidden,
		std::string &error
	) {
		if (player.empty() || !ValidPortalPlayerIdentity(player) ||
			!std::is_sorted(importedRows.begin(), importedRows.end()) ||
			!std::is_sorted(eyeHidden.begin(), eyeHidden.end()) ||
			std::adjacent_find(eyeHidden.begin(), eyeHidden.end()) != eyeHidden.end() ||
			(!importedRows.empty() && importedRows.back() >= rows.size()) ||
			(!eyeHidden.empty() && eyeHidden.back() >= rows.size())) {
			error = "invalid retained body selection";
			return false;
		}
		int64_t account = 0;
		std::from_chars(player.data(), player.data() + player.size(), account);
		const auto *held = store.Resource<scene::CameraCharacterHold>();
		size_t kept = 0, hiddenKept = 0, hiddenAt = 0;
		for (size_t index = 0; index < rows.size(); ++index) {
			const auto &row = rows[index];
			bool remove = std::binary_search(importedRows.begin(), importedRows.end(), index);
			if (row.Rig != 0 && (!row.SourceWorld.IsValid() || row.SourceWorld.Text() == store.Name())) {
				auto owner = scene::PlayerOf(store, store.ParentOf(ecs::Entity(row.Rig)));
				if (held && held->Active && row.Rig == held->SourceRoot.Id) owner = held->Player;
				const auto *identity = store.Get<scene::PlayerIdentity>(owner);
				remove |= identity && identity->UserId == account;
			}
			const bool hidden = hiddenAt < eyeHidden.size() && eyeHidden[hiddenAt] == index;
			if (hidden) ++hiddenAt;
			if (remove) continue;
			if (hidden) eyeHidden[hiddenKept++] = static_cast<uint32_t>(kept);
			if (kept != index) rows[kept] = row;
			++kept;
		}
		rows.resize(kept);
		eyeHidden.resize(hiddenKept);
		error.clear();
		return true;
	}

	bool AppendPortalDraws(
		std::span<const std::byte> bytes,
		core::Name sourceWorld,
		std::vector<scene::DrawInstance> &rows,
		std::vector<core::CFrame> &joints,
		std::string &error,
		PortalDrawSelection *selection,
		const ecs::Store *destination
	) {
		PortalGeometry geometry;
		if (!DecodePortalGeometry(bytes, geometry, error)) {
			return false;
		}
		if (!sourceWorld.IsValid() || rows.size() > UINT32_MAX - geometry.Rows.size() ||
			(selection && (!ValidPortalPlayerIdentity(selection->Player) ||
						   !ValidPortalPlayerIdentity(selection->RetainedBodyPlayer))) ||
			joints.size() > std::numeric_limits<uint32_t>::max() - geometry.Joints.size()) {
			error = "invalid portal draw destination";
			return false;
		}
		const auto previousRows = rows.size();
		if (destination) {
			struct BodyKey {
				uint64_t High, Low, Generation;
				bool operator==(const BodyKey &) const = default;
			};
			std::vector<BodyKey> bodies;
			for (const auto &row : geometry.Rows) {
				if (row.BodyKeyHigh != 0 || row.BodyKeyLow != 0)
					bodies.push_back({row.BodyKeyHigh, row.BodyKeyLow, row.BodyGeneration});
			}
			std::sort(bodies.begin(), bodies.end(), [](const auto &left, const auto &right) {
				return std::tie(left.High, left.Low, left.Generation) <
					   std::tie(right.High, right.Low, right.Generation);
			});
			bodies.erase(std::unique(bodies.begin(), bodies.end()), bodies.end());
			auto localBody = [&](const scene::DrawInstance &row) {
				return row.Rig != 0 && row.Variant == 0 &&
					   (!row.SourceWorld.IsValid() || row.SourceWorld.Text() == destination->Name());
			};
			if (!bodies.empty()) {
				std::erase_if(rows, [&](const auto &row) {
					if (row.Rig == 0 || row.Variant != 0 ||
						(row.SourceWorld.IsValid() && row.SourceWorld.Text() != destination->Name()))
						return false;
					BodyKey key{row.BodyKeyHigh, row.BodyKeyLow, row.BodyGeneration};
					if (key.High == 0 && key.Low == 0) {
						if (const auto *identity =
								destination->Get<scene::BodyIdentity>(ecs::Entity(row.Rig)))
							key = {identity->Key.High, identity->Key.Low, identity->Generation};
					}
					return std::binary_search(
						bodies.begin(), bodies.end(), key, [](const auto &left, const auto &right) {
							return std::tie(left.High, left.Low, left.Generation) <
								   std::tie(right.High, right.Low, right.Generation);
						}
					);
				});
			} else {
				std::vector<std::string_view> players;
				for (const auto &row : geometry.Rows)
					if (!row.Player.empty()) players.push_back(row.Player);
				std::sort(players.begin(), players.end());
				players.erase(std::unique(players.begin(), players.end()), players.end());
				const auto *held = destination->Resource<scene::CameraCharacterHold>();
				std::erase_if(rows, [&](const auto &row) {
					if (!localBody(row)) return false;
					auto owner = scene::PlayerOf(*destination, destination->ParentOf(ecs::Entity(row.Rig)));
					if (held && held->Active && held->SourceRoot.Id == row.Rig) owner = held->Player;
					const auto *identity = destination->Get<scene::PlayerIdentity>(owner);
					return identity && std::binary_search(
										   players.begin(), players.end(), std::to_string(identity->UserId)
									   );
				});
			}
		}
		const auto first = static_cast<uint32_t>(joints.size());
		if (selection) {
			selection->Hidden.clear();
			selection->RetainedBodyRows.clear();
			selection->Appended = geometry.Rows.size();
			selection->Replaced = previousRows - rows.size();
		}
		for (const auto &row : geometry.Rows) {
			scene::DrawInstance draw;
			draw.Frame = Pose(row.Pose);
			draw.HalfExtent = {row.HalfExtent[0], row.HalfExtent[1], row.HalfExtent[2]};
			draw.Tint = {row.Tint[0], row.Tint[1], row.Tint[2]};
			draw.SurfaceColour = {row.SurfaceColour[0], row.SurfaceColour[1], row.SurfaceColour[2]};
			draw.EmissiveTint = {row.EmissiveTint[0], row.EmissiveTint[1], row.EmissiveTint[2]};
			draw.EmissiveStrength = row.EmissiveStrength;
			draw.Transparency = row.Transparency;
			draw.AlphaCutoff = row.AlphaCutoff;
			draw.SeamNormal = {row.SeamPlane[0], row.SeamPlane[1], row.SeamPlane[2]};
			draw.SeamOffset = row.SeamPlane[3];
			draw.SeamFirst = {row.SeamFirst[0], row.SeamFirst[1], row.SeamFirst[2]};
			draw.SeamSecond = {row.SeamSecond[0], row.SeamSecond[1], row.SeamSecond[2]};
			draw.SeamCentre = {row.SeamCentre[0], row.SeamCentre[1], row.SeamCentre[2]};
			draw.SeamMask = row.SeamMask;
			draw.SeamLight = {row.SeamLight[0], row.SeamLight[1], row.SeamLight[2]};
			std::array fields{
				&draw.Mesh,
				&draw.Texture,
				&draw.NormalMap,
				&draw.RoughnessMap,
				&draw.OcclusionMap,
				&draw.HeightMap,
				&draw.MetalnessMap,
				&draw.EmissiveMap,
				&draw.PackedPbrMap,
				&draw.Shader
			};
			for (size_t index = 0; index < fields.size(); ++index) {
				*fields[index] = core::Name(row.Assets[index]);
			}
			draw.RoughnessChannel = row.PackedPbrChannels[0];
			draw.OcclusionChannel = row.PackedPbrChannels[1];
			draw.HeightChannel = row.PackedPbrChannels[2];
			draw.MetalnessChannel = row.PackedPbrChannels[3];
			for (size_t index = 0; index < ALPHA.size(); ++index) {
				if (row.Alpha == ALPHA[index]) {
					draw.Alpha = static_cast<scene::AlphaMode>(index);
				}
			}
			draw.Resample = row.Resample == "pixelated" ? scene::SurfaceResampleMode::Pixelated
														: scene::SurfaceResampleMode::Default;
			draw.Effects.Count = row.EffectCount;
			for (size_t index = 0; index < row.EffectCount; ++index) {
				const auto &sourceEffect = row.Effects[index];
				auto &effect = draw.Effects.Attachments[index];
				effect.Node = core::Name(sourceEffect.Node);
				effect.SelectionMask = sourceEffect.SelectionMask;
				effect.Order = sourceEffect.Order;
				effect.Revision = sourceEffect.Revision;
				effect.Stage = static_cast<scene::RenderEffectStage>(sourceEffect.Stage);
				effect.Enabled = sourceEffect.Enabled;
			}
			draw.CastShadow = row.CastShadow;
			draw.SourceWorld = sourceWorld;
			draw.BodyKeyHigh = row.BodyKeyHigh;
			draw.BodyKeyLow = row.BodyKeyLow;
			draw.BodyGeneration = row.BodyGeneration;
			draw.SkinFirst = row.JointCount != 0 ? first + row.FirstJoint : 0;
			draw.SkinCount = static_cast<uint16_t>(row.JointCount);
			if (selection && !selection->Player.empty() && selection->Player == row.Player)
				selection->Hidden.push_back(static_cast<uint32_t>(rows.size()));
			if (selection && !selection->RetainedBodyPlayer.empty() &&
				selection->RetainedBodyPlayer == row.Player)
				selection->RetainedBodyRows.push_back(static_cast<uint32_t>(rows.size()));
			rows.push_back(draw);
		}
		for (const auto &joint : geometry.Joints) {
			joints.push_back(Pose(joint));
		}
		error.clear();
		return true;
	}
}
