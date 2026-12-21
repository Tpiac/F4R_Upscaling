#include "Hooks/WorldTransformFix.hpp"
#include "PCH.hpp"
#include "Hooks/Runtime.hpp"

#include <algorithm>
#include <atomic>
#include <optional>
#include <vector>

#include "REL/Hooks/Vft.hpp"

namespace F4R_Upscaling
{
	namespace WorldTransformFix
	{
		namespace
		{
			using ShaderFlag = RE::BSShaderProperty::ShaderPropertyFlags;

			constexpr std::uint32_t kGetRenderPassesIndex = 0x2B;

			std::atomic<bool> g_sceneSweepPending{ false };
			std::atomic<bool> g_frozenSceneSnap{ false };
			bool g_loadingMenuWasOpen = false;

			constexpr std::uint64_t kPlayerUpdateID_OG = 1318162;
			constexpr std::uint64_t kPlayerUpdateID_NG = 2228929;

			struct PlayerNodeTransform
			{
				RE::NiAVObject* object;
				RE::NiTransform world;
			};

			using PlayerUpdateFunc = void (*)(RE::Main*);
			PlayerUpdateFunc g_originalPlayerUpdate = nullptr;

			[[nodiscard]] std::uintptr_t NodeAddress(const RE::NiAVObject* a_object)
			{
				return reinterpret_cast<std::uintptr_t>(a_object);
			}

			[[nodiscard]] bool IsLoadingMenuOpen()
			{
				auto* ui = RE::UI::GetSingleton();
				if (!ui) {
					return false;
				}

				return ui->IsMenuOpen<RE::LoadingMenu>().value_or(false);
			}

			[[nodiscard]] bool IsFrozenSceneMenuOpen()
			{
				auto* ui = RE::UI::GetSingleton();
				if (!ui) {
					return false;
				}

				return ui->IsMenuOpen<RE::Console>().value_or(false) ||
					   ui->IsMenuOpen<RE::PauseMenu>().value_or(false) ||
					   ui->IsMenuOpen<RE::ContainerMenu>().value_or(false);
			}

			using GetRenderPassesFunc = RE::BSShaderProperty::RenderPassArray* (*)(RE::BSShaderProperty* a_property,
				RE::BSGeometry* a_geometry,
				std::uint32_t a_renderMode,
				RE::BSShaderAccumulator* a_accumulator);
			GetRenderPassesFunc g_originalGetRenderPasses = nullptr;
			std::optional<REL::Hooks::Vft<GetRenderPassesFunc>> g_vftGetRenderPasses;

			RE::BSShaderProperty::RenderPassArray* Hook_GetRenderPasses(
				RE::BSShaderProperty* a_property,
				RE::BSGeometry* a_geometry,
				std::uint32_t a_renderMode,
				RE::BSShaderAccumulator* a_accumulator)
			{
				const bool frozenScene = g_frozenSceneSnap.load(std::memory_order_relaxed);

				if (a_property && a_geometry && (frozenScene || a_property->flags.any(ShaderFlag::LODObjects, ShaderFlag::LODLandscape, ShaderFlag::LODLandBlend, ShaderFlag::MultiTextureLandscape))) {
					a_geometry->previousWorld = a_geometry->world;
				}

				return g_originalGetRenderPasses(a_property, a_geometry, a_renderMode, a_accumulator);
			}

			void SweepObject(RE::NiAVObject* a_object)
			{
				if (!a_object) {
					return;
				}

				if (auto* node = a_object->IsNode()) {
					for (auto& child : node->children) {
						SweepObject(child.get());
					}
				}

				a_object->previousWorld = a_object->world;
			}

			void CaptureWorldTransforms(RE::NiAVObject* a_object, std::vector<PlayerNodeTransform>& a_snapshot)
			{
				if (!a_object) {
					return;
				}

				if (auto* node = a_object->IsNode()) {
					for (auto& child : node->children) {
						CaptureWorldTransforms(child.get(), a_snapshot);
					}
				}

				a_snapshot.push_back({ a_object, a_object->world });
			}

			void ApplyPreviousWorldTransforms(RE::NiAVObject* a_object, const std::vector<PlayerNodeTransform>& a_snapshot)
			{
				if (!a_object) {
					return;
				}

				if (auto* node = a_object->IsNode()) {
					for (auto& child : node->children) {
						ApplyPreviousWorldTransforms(child.get(), a_snapshot);
					}
				}

				const auto it = std::lower_bound(
					a_snapshot.begin(),
					a_snapshot.end(),
					NodeAddress(a_object),
					[](const PlayerNodeTransform& a_entry, std::uintptr_t a_address) {
						return NodeAddress(a_entry.object) < a_address;
					});

				if (it != a_snapshot.end() && it->object == a_object) {
					a_object->previousWorld = it->world;
				}
			}

			void Hook_PlayerUpdate(RE::Main* a_this)
			{
				thread_local std::vector<PlayerNodeTransform> snapshot;

				RE::NiAVObject* player3D = nullptr;
				if (auto* player = RE::PlayerCharacter::GetSingleton()) {
					player3D = player->Get3D(false);
				}

				const bool tracked = player3D && !IsLoadingMenuOpen();

				if (tracked) {
					snapshot.clear();
					snapshot.reserve(512);
					CaptureWorldTransforms(player3D, snapshot);
					std::sort(
						snapshot.begin(),
						snapshot.end(),
						[](const PlayerNodeTransform& a_lhs, const PlayerNodeTransform& a_rhs) {
							return NodeAddress(a_lhs.object) < NodeAddress(a_rhs.object);
						});
				}

				g_originalPlayerUpdate(a_this);

				if (tracked) {
					RE::NiAVObject* player3DAfter = nullptr;
					if (auto* player = RE::PlayerCharacter::GetSingleton()) {
						player3DAfter = player->Get3D(false);
					}

					if (player3DAfter == player3D) {
						ApplyPreviousWorldTransforms(player3D, snapshot);
					}

					snapshot.clear();
				}
			}
		}

		void InstallHooks()
		{
			if (!g_vftGetRenderPasses) {
				g_vftGetRenderPasses.emplace(
					"BSLightingShaderProperty",
					RE::VTABLE::BSLightingShaderProperty[0],
					kGetRenderPassesIndex,
					&Hook_GetRenderPasses,
					F4R_Upscaling::g_logger);
				g_vftGetRenderPasses->Setup(**F4SE::GetTrampoline());
				g_vftGetRenderPasses->Enable();
				g_originalGetRenderPasses = g_vftGetRenderPasses->get();
				if (!g_vftGetRenderPasses->GetIsEnabled()) {
					F4R_Upscaling::g_logger->LogWarning("WorldTransformFix: GetRenderPasses hook FAILED");
				}
			}

			if (!g_originalPlayerUpdate) {
				const auto addr = IsOG() ? REL::Relocation{ REL::Id<>{ kPlayerUpdateID_OG } }.GetAddress() : REL::Relocation{ REL::Id<>{ kPlayerUpdateID_NG } }.GetAddress();
				g_originalPlayerUpdate = reinterpret_cast<PlayerUpdateFunc>(addr);
				InstallDetour(
					reinterpret_cast<void**>(&g_originalPlayerUpdate),
					reinterpret_cast<void*>(&Hook_PlayerUpdate),
					"PlayerUpdate");
			}
		}

		void Update()
		{
			const bool loadingMenuOpen = IsLoadingMenuOpen();
			g_frozenSceneSnap.store(!loadingMenuOpen && IsFrozenSceneMenuOpen(), std::memory_order_relaxed);

			if (g_loadingMenuWasOpen && !loadingMenuOpen) {
				RequestSceneSweep();
			}
			g_loadingMenuWasOpen = loadingMenuOpen;

			if (!g_sceneSweepPending.load(std::memory_order_relaxed)) {
				return;
			}
			if (loadingMenuOpen) {
				return;
			}

			g_sceneSweepPending.store(false, std::memory_order_relaxed);

			auto& root = RE::Main::GetWorldRootNode();
			SweepObject(root.get());
		}

		void RequestSceneSweep()
		{
			g_sceneSweepPending.store(true, std::memory_order_relaxed);
		}
	}
}
