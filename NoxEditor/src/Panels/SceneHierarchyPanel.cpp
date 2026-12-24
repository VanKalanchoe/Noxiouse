#include "SceneHierarchyPanel.h"

#include <algorithm>
#include <cctype>
#include <cstdio>

#include "Entities2D.h"
#include "NoxCore/Asset/AssetManager.h"
#include "NoxCore/Project/Project.h"
#include "NoxCore/Scene/Components.h"
#include <NoxUI/Core/UIBuilder.h>
#include <NoxUI/Core/UIContext.h>
#include <NoxUI/Rendering/UISvgIcons.h>
#include <NoxUI/Widgets/UIMenu.h>
#include <NoxUI/Widgets/UISearchBar.h>
#include <NoxUI/Widgets/UITreeView.h>

namespace Nox
{
    namespace
    {
        std::string ToLower(std::string text)
        {
            std::transform(text.begin(), text.end(), text.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return text;
        }

        std::string FolderLeaf(const std::string& path)
        {
            const size_t slash = path.rfind('/');
            return slash == std::string::npos ? path : path.substr(slash + 1);
        }

        std::string UniqueFolderPath(const std::set<std::string>& existing, const std::string& parent, const std::string& base)
        {
            const std::string prefix = parent.empty() ? std::string() : parent + "/";
            std::string candidate = prefix + base;
            for (int suffix = 2; existing.contains(candidate); ++suffix)
                candidate = prefix + base + " " + std::to_string(suffix);
            return candidate;
        }

        uint64_t Mix64(uint64_t h, uint64_t v)
        {
            h ^= v + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2);
            return h;
        }

        uint64_t HashString(std::string_view s)
        {
            uint64_t h = 0xcbf29ce484222325ull;
            for (unsigned char c : s)
            {
                h ^= c;
                h *= 0x100000001b3ull;
            }
            return h;
        }

        // The Lucide icon in front of an entity's name: what it is, by the component that says most about it.
        const char* EntityIcon(Entity entity)
        {
            if (entity.HasComponent<PrefabInstanceComponent>())
                return "lucide:package";
            if (entity.HasComponent<CameraComponent>())
                return "lucide:camera";
            if (entity.HasComponent<DirectionalLightComponent>())
                return "lucide:sun";
            if (entity.HasComponent<SpotLightComponent>())
                return "lucide:flashlight";
            if (entity.HasComponent<RectLightComponent>())
                return "lucide:rectangle-horizontal";
            if (entity.HasComponent<DiscLightComponent>())
                return "lucide:circle-dot";
            if (entity.HasComponent<EnvironmentLightComponent>())
                return "lucide:cloud-sun";
            if (entity.HasComponent<PointLightComponent>())
                return "lucide:lightbulb";
            if (entity.HasComponent<AudioListenerComponent>())
                return "lucide:ear";
            if (entity.HasComponent<AudioSourceComponent>())
                return "lucide:volume-2";
            if (entity.HasComponent<VoxelWorldComponent>())
                return "lucide:blocks";
            if (entity.HasComponent<VoxelPieceComponent>())
                return "lucide:cuboid";
            if (entity.HasComponent<ParticleEmitterComponent>() || entity.HasComponent<VfxComponent>())
                return "lucide:sparkles";
            if (entity.HasComponent<AnimatorComponent>())
                return "lucide:person-standing";
            if (entity.HasComponent<ModelInstanceComponent>())
                return "lucide:boxes";
            if (entity.HasComponent<MeshComponent>())
                return "lucide:box";
            if (entity.HasComponent<TextComponent>())
                return "lucide:type";
            if (const char* icon = Entities2D::Icon(entity))
                return icon;
            if (entity.HasComponent<SpriteRendererComponent>() || entity.HasComponent<CircleRendererComponent>())
                return "lucide:image";
            if (entity.HasComponent<UIDocumentComponent>())
                return "lucide:app-window";
            if (entity.HasComponent<DecalComponent>())
                return "lucide:sticker";
            if (entity.HasComponent<PostProcessVolumeComponent>())
                return "lucide:aperture";
            if (entity.HasComponent<LocalFogVolumeComponent>())
                return "lucide:cloud-fog";
            if (entity.HasComponent<WaterComponent>())
                return "lucide:waves";
            if (entity.HasComponent<ReflectionProbeComponent>())
                return "lucide:globe";
            if (entity.HasComponent<IrradianceVolumeComponent>())
                return "lucide:grid-3x3";
            if (entity.HasComponent<AudioVolumeComponent>() || entity.HasComponent<AcousticProbeVolumeComponent>())
                return "lucide:audio-lines";
            if (entity.HasComponent<LevelStreamingVolumeComponent>())
                return "lucide:map";
            if (entity.HasComponent<WorldStreamingSourceComponent>())
                return "lucide:map-pin";
            if (entity.HasComponent<NavAgentComponent>())
                return "lucide:bot";
            if (entity.HasComponent<NavBoundsComponent>())
                return "lucide:scan-line";
            if (entity.HasComponent<SplineGraphComponent>())
                return "lucide:waypoints";
            if (entity.HasComponent<SplineComponent>())
                return "lucide:spline";
            if (entity.HasComponent<TrailRendererComponent>() || entity.HasComponent<BeamRendererComponent>())
                return "lucide:spline";
            if (entity.HasComponent<TimelinePlayerComponent>())
                return "lucide:clapperboard";
            if (entity.HasComponent<ScriptComponent>())
                return "lucide:file-code";
            return "lucide:square-dashed"; // (an entity with only a transform)
        }
    }

    SceneHierarchyPanel::SceneHierarchyPanel() = default;

    SceneHierarchyPanel::SceneHierarchyPanel(const Ref<Scene>& context)
    {
        SetContext(context);
    }

    SceneHierarchyPanel::~SceneHierarchyPanel() = default;

    const Ref<NoxUI::UIElement>& SceneHierarchyPanel::BuildUI()
    {
        auto addBtn = NoxUI::Button("+").Tooltip("Create entity or folder");
        addBtn->IconReplacesText = true;
        addBtn->StyleClasses = { "RowIcon" }; // (a square of the row's height)
        addBtn->VAlign = NoxUI::UIAlignment::Center;
        NoxUI::UIButton* addBtnPtr = addBtn.Get().get();
        addBtn->OnClick = [this, addBtnPtr]()
        {
            const NoxUI::UIRect& bounds = addBtnPtr->GetBounds();
            ShowAddMenu({ bounds.Min.x, bounds.Max.y + 2.0f });
        };

        m_SearchBar = NoxUI::MakeUI<NoxUI::UISearchBar>("Search entities & folders");
        m_SearchBar->OnSearchChanged = [this](const std::string& q)
        {
            m_SearchFilter = q;
            m_Dirty = true;
        };

        auto topBar = NoxUI::HStack(0.0f, { m_SearchBar, addBtn }).FillWidth();
        topBar->StyleClass = "FieldRow";
        topBar->HeightMode = NoxUI::UISizeMode::Auto;

        m_TreeView = NoxUI::MakeUI<NoxUI::UITreeView>();
        m_TreeView->WidthMode = NoxUI::UISizeMode::Fill;
        m_TreeView->HeightMode = NoxUI::UISizeMode::Fill;
        m_TreeView->RowHeight = 30.0f;
        m_TreeView->IndentWidth = 16.0f;
        m_TreeView->ShowTagDots = false;
        // The eye (Unity's): on the row under the pointer, always on a hidden one.
        m_TreeView->EyeOnHover = true;
        m_TreeView->EyeTooltipShown = "Shown. Click to hide it in the editor's view (not saved; the game still shows it).";
        m_TreeView->EyeTooltipHidden = "Hidden in the editor's view. Click to show it.";
        m_TreeView->EmptyText = "No matching entities or folders.";

        m_TreeView->OnRowClick = [this](uint64_t id, bool ctrl, bool shift)
        {
            auto it = m_NodeMap.find(id);
            if (it == m_NodeMap.end())
                return;

            if (it->second.Kind == NodeKind::Folder)
            {
                if (!ctrl && !shift)
                {
                    ClearSelection();
                    m_TreeView->SetSelectedIds({ id }, id);
                }
                return;
            }

            Entity entity = m_Context ? m_Context->GetEntityByUUID(it->second.EntityId) : Entity{};
            if (!entity)
                return;

            if (shift)
                SelectRangeTo(entity);
            else if (ctrl)
                ToggleSelectedEntity(entity);
            else
                SetSelectedEntity(entity);
        };

        m_TreeView->OnClearSelection = [this]() { ClearSelection(); };

        m_TreeView->OnDoubleClick = [this](uint64_t id)
        {
            auto it = m_NodeMap.find(id);
            if (it == m_NodeMap.end() || !m_Context)
                return;

            if (it->second.Kind == NodeKind::Folder)
            {
                const std::string& path = it->second.FolderPath;
                m_Context->SetFolderCollapsed(path, !m_Context->IsFolderCollapsed(path));
                m_Dirty = true;
                return;
            }

            if (Entity entity = m_Context->GetEntityByUUID(it->second.EntityId); entity && m_FocusEntity)
                m_FocusEntity(entity);
        };

        m_TreeView->OnToggleExpand = [this](uint64_t id, bool expanded)
        {
            auto it = m_NodeMap.find(id);
            if (it == m_NodeMap.end() || !m_Context)
                return;
            if (it->second.Kind == NodeKind::Folder)
                m_Context->SetFolderCollapsed(it->second.FolderPath, !expanded);
            else if (expanded)
                m_OpenRows.insert(it->second.EntityId);
            else
                m_OpenRows.erase(it->second.EntityId);
        };

        m_TreeView->OnToggleVisibility = [this](uint64_t id, bool makeVisible)
        {
            // The eye hides in the editor's view only (Unity's scene visibility): not a change of the scene (no undo step, nothing
            // to save); the Inspector's switch is what switches an entity off.
            auto it = m_NodeMap.find(id);
            if (it == m_NodeMap.end() || !m_Context || m_Context->IsRunning())
                return;
            if (it->second.Kind == NodeKind::Folder)
                SetFolderContentsHidden(it->second.FolderPath, !makeVisible);
            else if (Entity entity = m_Context->GetEntityByUUID(it->second.EntityId))
                SetHiddenInEditor(entity, !makeVisible);
            m_Dirty = true;
        };

        m_TreeView->OnContextMenu = [this](uint64_t id, const NoxUI::UIVec2& screenPos)
        {
            if (id == 0)
                ShowBlankContextMenu(screenPos);
            else
                ShowContextMenuForNode(id, screenPos);
        };

        m_TreeView->OnRename = [this](uint64_t id, const std::string& newName)
        {
            auto it = m_NodeMap.find(id);
            if (it == m_NodeMap.end() || !m_Context || newName.empty())
                return;

            if (it->second.Kind == NodeKind::Folder)
            {
                if (newName.find('/') != std::string::npos)
                    return;
                const std::string& oldPath = it->second.FolderPath;
                const size_t slash = oldPath.rfind('/');
                const std::string parent = (slash == std::string::npos) ? std::string() : oldPath.substr(0, slash + 1);
                m_Context->RenameFolder(oldPath, parent + newName);
            }
            else if (Entity entity = m_Context->GetEntityByUUID(it->second.EntityId))
            {
                if (!m_Context->IsEntityLocked(entity))
                    entity.GetComponent<TagComponent>().Tag = newName;
            }
            m_Dirty = true;
            if (m_OnSceneMutated)
                m_OnSceneMutated();
        };

        m_TreeView->OnBuildDragPayload = [this](uint64_t draggedId) -> std::optional<NoxUI::UIDragPayload>
        {
            auto it = m_NodeMap.find(draggedId);
            if (it == m_NodeMap.end() || !m_Context)
                return std::nullopt;

            if (it->second.Kind == NodeKind::Folder)
            {
                return NoxUI::UIDragPayload{ "SCENE_HIERARCHY_FOLDER", FolderLeaf(it->second.FolderPath), draggedId };
            }

            Entity entity = m_Context->GetEntityByUUID(it->second.EntityId);
            if (!entity || entity.HasComponent<PrefabNodeComponent>())
                return std::nullopt;

            const size_t count = IsSelected(entity) ? Sel().Count() : 1;
            const std::string text = count > 1
                ? std::to_string(count) + " entities"
                : entity.GetComponent<TagComponent>().Tag;
            return NoxUI::UIDragPayload{ "SCENE_HIERARCHY_ENTITY", text, draggedId };
        };

        m_TreeView->OnDropNode = [this](uint64_t draggedId, uint64_t targetId)
        {
            if (!m_Context)
                return;
            auto dragIt = m_NodeMap.find(draggedId);
            if (dragIt == m_NodeMap.end())
                return;

            if (dragIt->second.Kind == NodeKind::Folder)
            {
                std::string targetParent;
                if (targetId != 0)
                {
                    auto tgtIt = m_NodeMap.find(targetId);
                    if (tgtIt == m_NodeMap.end() || tgtIt->second.Kind != NodeKind::Folder)
                        return;
                    targetParent = tgtIt->second.FolderPath;
                }
                if (MoveFolder(dragIt->second.FolderPath, targetParent))
                {
                    m_Dirty = true;
                    if (m_OnSceneMutated)
                        m_OnSceneMutated();
                }
                return;
            }

            Entity draggedEntity = m_Context->GetEntityByUUID(dragIt->second.EntityId);
            if (!draggedEntity)
                return;

            std::vector<Entity> moved;
            if (IsSelected(draggedEntity))
                moved = Sel().GetEntities();
            else
                moved.push_back(draggedEntity);

            if (targetId == 0)
            {
                ReparentEntities(moved, Entity{});
                FileEntities(moved, std::string());
            }
            else
            {
                auto tgtIt = m_NodeMap.find(targetId);
                if (tgtIt == m_NodeMap.end())
                    return;

                if (tgtIt->second.Kind == NodeKind::Folder)
                {
                    FileEntities(moved, tgtIt->second.FolderPath);
                }
                else if (Entity targetEntity = m_Context->GetEntityByUUID(tgtIt->second.EntityId))
                {
                    ReparentEntities(moved, targetEntity);
                    m_OpenRows.insert(targetEntity.GetUUID());
                }
            }

            m_Dirty = true;
            if (m_OnSceneMutated)
                m_OnSceneMutated();
        };

        m_TreeView->OnDeleteRequested = [this]() { DeleteSelection(); };
        m_TreeView->OnFocusRequested = [this]()
        {
            if (m_FocusEntity && Sel().GetPrimary())
                m_FocusEntity(Sel().GetPrimary());
        };

        m_CountLabel = NoxUI::Label("0 entities");
        m_CountLabel->StyleClass = "PanelStatus"; // (its size and colour)

        auto footer = NoxUI::HStack(0.0f, { m_CountLabel }).FillWidth();
        footer->HeightMode = NoxUI::UISizeMode::Auto;

        // The panel's padding and gaps from the theme (PanelRoot); panel sizes even outside a dock.
        m_Root = NoxUI::VStack(0.0f, { topBar, m_TreeView, footer }).Fill();
        m_Root->StyleClass = "PanelRoot";
        m_Root->StyleClasses = { "HierarchyPanel" }; // (its least width when docked)
        m_Root->PaddingFromStyle = true;
        m_Root->ChildStyleVariant = "panel";

        RebuildTree();
        return m_Root;
    }

    void SceneHierarchyPanel::SetContext(const Ref<Scene>& context)
    {
        m_Context = context;
        // The editor's selection follows its scene itself (the editor sets both); a selection of the panel's own follows here.
        if (!m_Selection)
            m_OwnSelection.SetScene(context);
        m_SelectionAnchor = {};
        m_LastSignature = 0;
        m_Dirty = true;
    }

    void SceneHierarchyPanel::Update()
    {
        if (!m_Context || !m_TreeView)
            return;

        const uint64_t sig = ComputeSceneSignature();
        if (m_Dirty || sig != m_LastSignature)
        {
            m_LastSignature = sig;
            m_Dirty = false;
            RebuildTree();
        }
        // Selected elsewhere (the viewport, the inspector, a shortcut): the rows follow.
        else if (Sel().GetVersion() != m_SeenSelectionVersion)
            SyncTreeSelection();
    }

    void SceneHierarchyPanel::UpdateCountLabel()
    {
        if (!m_CountLabel)
            return;
        char buf[96];
        if (m_Filtering)
            std::snprintf(buf, sizeof(buf), "%zu / %zu matching", m_MatchedEntities, m_TotalEntities);
        else if (!Sel().IsEmpty())
            std::snprintf(buf, sizeof(buf), "%zu entities  ·  %zu selected", m_TotalEntities, Sel().Count());
        else
            std::snprintf(buf, sizeof(buf), "%zu entities", m_TotalEntities);
        m_CountLabel->Text = buf;
    }

    uint64_t SceneHierarchyPanel::ComputeSceneSignature() const
    {
        if (!m_Context)
            return 0;

        uint64_t h = 0x517cc1b727220a95ull;
        const auto& folders = m_Context->GetFolders();
        h = Mix64(h, folders.size());
        for (const std::string& f : folders)
        {
            h = Mix64(h, HashString(f));
            h = Mix64(h, m_Context->IsFolderCollapsed(f) ? 1ull : 0ull);
        }

        const auto& subLevels = m_Context->GetSubLevels();
        h = Mix64(h, subLevels.size());

        auto view = m_Context->GetRegistry().view<IDComponent, TagComponent>();
        h = Mix64(h, view.size_hint());
        for (auto handle : view)
        {
            Entity entity(handle, m_Context.get());
            h = Mix64(h, static_cast<uint64_t>(view.get<IDComponent>(handle).ID));
            h = Mix64(h, HashString(view.get<TagComponent>(handle).Tag));
            if (entity.HasComponent<RelationshipComponent>())
                h = Mix64(h, static_cast<uint64_t>(entity.GetComponent<RelationshipComponent>().Parent));
            if (entity.HasComponent<FolderComponent>())
                h = Mix64(h, HashString(entity.GetComponent<FolderComponent>().Path));
            if (entity.HasComponent<InactiveComponent>())
                h = Mix64(h, 0xA11CEu);
        }
        return h;
    }

    bool SceneHierarchyPanel::IsSelected(Entity entity) const
    {
        return Sel().Contains(entity);
    }

    void SceneHierarchyPanel::SetSelectedEntity(Entity entity)
    {
        Sel().Select(entity);
        m_SelectionAnchor = Sel().IsEmpty() ? Entity{} : entity;
        SyncTreeSelection();
    }

    void SceneHierarchyPanel::ToggleSelectedEntity(Entity entity)
    {
        if (entity && m_Context && m_Context->IsEntityLocked(entity))
            return;
        Sel().Toggle(entity);
        m_SelectionAnchor = entity;
        SyncTreeSelection();
    }

    void SceneHierarchyPanel::SelectRangeTo(Entity targetEntity)
    {
        if (!m_SelectionAnchor || !m_Context || !m_TreeView)
        {
            SetSelectedEntity(targetEntity);
            return;
        }

        const uint64_t anchorId = NodeIdForEntity(m_SelectionAnchor.GetUUID());
        const uint64_t targetId = NodeIdForEntity(targetEntity.GetUUID());
        const std::vector<uint64_t> visible = m_TreeView->GetVisibleIdsInOrder();
        auto itA = std::find(visible.begin(), visible.end(), anchorId);
        auto itT = std::find(visible.begin(), visible.end(), targetId);
        if (itA == visible.end() || itT == visible.end())
        {
            SetSelectedEntity(targetEntity);
            return;
        }

        const size_t i0 = static_cast<size_t>(std::distance(visible.begin(), itA));
        const size_t i1 = static_cast<size_t>(std::distance(visible.begin(), itT));
        const size_t lo = std::min(i0, i1);
        const size_t hi = std::max(i0, i1);

        std::vector<Entity> range;
        for (size_t i = lo; i <= hi; ++i)
        {
            auto mapIt = m_NodeMap.find(visible[i]);
            if (mapIt == m_NodeMap.end() || mapIt->second.Kind != NodeKind::Entity)
                continue;
            if (Entity e = m_Context->GetEntityByUUID(mapIt->second.EntityId))
                range.push_back(e);
        }
        Sel().Set(range);
        SyncTreeSelection();
    }

    void SceneHierarchyPanel::ClearSelection()
    {
        Sel().Clear();
        m_SelectionAnchor = {};
        SyncTreeSelection();
    }

    void SceneHierarchyPanel::FocusSearch()
    {
        if (m_SearchBar)
        {
            if (NoxUI::UIContext* ctx = NoxUI::UIContext::GetCurrent())
                ctx->SetFocus(m_SearchBar.get());
        }
    }

    void SceneHierarchyPanel::DeleteSelection()
    {
        if (!m_Context || Sel().IsEmpty())
            return;
        std::vector<UUID> toDelete;
        toDelete.reserve(Sel().Count());
        for (Entity e : Sel().GetEntities())
        {
            if (e && !m_Context->IsEntityLocked(e))
                toDelete.push_back(e.GetUUID());
        }
        ClearSelection();
        for (UUID id : toDelete)
        {
            if (Entity entity = m_Context->GetEntityByUUID(id))
                m_Context->DestroyEntity(entity);
        }
        m_Dirty = true;
        if (m_OnSceneMutated)
            m_OnSceneMutated();
    }

    void SceneHierarchyPanel::DuplicateSelection()
    {
        if (!m_Context || Sel().IsEmpty())
            return;
        std::vector<Entity> copies;
        const std::vector<Entity> originals = Sel().GetEntities();
        for (Entity e : originals)
        {
            if (e && !m_Context->IsEntityLocked(e))
                copies.push_back(m_Context->DuplicateEntity(e));
        }
        if (!copies.empty())
        {
            Sel().Set(copies);
            m_SelectionAnchor = copies.back();
            m_Dirty = true;
            if (m_OnSceneMutated)
                m_OnSceneMutated();
        }
    }

    std::set<std::string> SceneHierarchyPanel::CollectFolderPaths() const
    {
        std::set<std::string> folders;
        if (!m_Context)
            return folders;
        for (const std::string& f : m_Context->GetFolders())
            folders.insert(f);
        for (auto handle : m_Context->GetRegistry().view<FolderComponent>())
            folders.insert(m_Context->GetRegistry().get<FolderComponent>(handle).Path);
        for (const std::string& path : std::set<std::string>(folders))
        {
            for (size_t slash = path.find('/'); slash != std::string::npos; slash = path.find('/', slash + 1))
                folders.insert(path.substr(0, slash));
        }
        folders.erase(std::string());
        return folders;
    }

    std::vector<Entity> SceneHierarchyPanel::CollectFolderContents(const std::string& path) const
    {
        std::vector<Entity> contents;
        if (!m_Context)
            return contents;
        const std::string prefix = path + "/";
        for (auto handle : m_Context->GetRegistry().view<FolderComponent>())
        {
            Entity entity(handle, m_Context.get());
            const std::string& filed = entity.GetComponent<FolderComponent>().Path;
            const bool hasParent = entity.HasComponent<RelationshipComponent>() && entity.GetComponent<RelationshipComponent>().Parent != 0;
            if (!hasParent && (filed == path || filed.rfind(prefix, 0) == 0))
                contents.push_back(entity);
        }
        return contents;
    }

    void SceneHierarchyPanel::SetHiddenInEditor(Entity entity, bool hidden)
    {
        if (!m_Context || !entity || m_Context->IsRunning())
            return;
        m_Context->SetHiddenInEditor(entity, hidden);
        if (hidden)
            m_HiddenInEditor.insert(entity.GetUUID());
        else
            m_HiddenInEditor.erase(entity.GetUUID());
    }

    void SceneHierarchyPanel::SetFolderContentsHidden(const std::string& path, bool hidden)
    {
        if (!m_Context)
            return;
        for (Entity entity : CollectFolderContents(path))
            SetHiddenInEditor(entity, hidden);
    }

    void SceneHierarchyPanel::ApplyHiddenInEditor()
    {
        // (A scene loaded from its text again -- undo, redo -- has none of it; Play's copy never gets it.)
        if (!m_Context || m_Context->IsRunning())
            return;
        for (UUID id : m_HiddenInEditor)
        {
            if (Entity entity = m_Context->GetEntityByUUID(id); entity && !m_Context->IsHiddenInEditor(entity))
                m_Context->SetHiddenInEditor(entity, true);
        }
    }

    void SceneHierarchyPanel::FileEntities(const std::vector<Entity>& entities, const std::string& folderPath)
    {
        for (Entity entity : entities)
        {
            if (!entity || entity.HasComponent<PrefabNodeComponent>())
                continue;
            if (entity.HasComponent<RelationshipComponent>() && entity.GetComponent<RelationshipComponent>().Parent != 0)
                entity.SetParent({});
            if (folderPath.empty())
            {
                if (entity.HasComponent<FolderComponent>())
                    entity.RemoveComponent<FolderComponent>();
            }
            else if (entity.HasComponent<FolderComponent>())
            {
                entity.GetComponent<FolderComponent>().Path = folderPath;
            }
            else
            {
                entity.AddComponent<FolderComponent>(folderPath);
            }
        }
    }

    void SceneHierarchyPanel::ReparentEntities(const std::vector<Entity>& entities, Entity parent)
    {
        for (Entity entity : entities)
        {
            if (!entity || entity == parent || entity.HasComponent<PrefabNodeComponent>())
                continue;

            bool isDescendant = false;
            Entity check = parent;
            while (check)
            {
                if (check == entity)
                {
                    isDescendant = true;
                    break;
                }
                check = check.GetParent();
            }
            if (!isDescendant)
                entity.SetParent(parent);
        }
    }

    bool SceneHierarchyPanel::MoveFolder(const std::string& sourcePath, const std::string& targetParentFolder)
    {
        if (!m_Context || sourcePath.empty())
            return false;
        if (!targetParentFolder.empty() &&
            (targetParentFolder == sourcePath || targetParentFolder.rfind(sourcePath + "/", 0) == 0))
            return false;
        const std::string leaf = FolderLeaf(sourcePath);
        const std::string destPath = targetParentFolder.empty() ? leaf : (targetParentFolder + "/" + leaf);
        if (destPath == sourcePath)
            return false;
        m_Context->RenameFolder(sourcePath, destPath);
        return true;
    }

    uint64_t SceneHierarchyPanel::NodeIdForEntity(UUID uuid) const
    {
        const uint64_t id = static_cast<uint64_t>(uuid);
        return id == 0 ? 1 : id;
    }

    uint64_t SceneHierarchyPanel::NodeIdForFolder(const std::string& path)
    {
        if (auto it = m_FolderIdCache.find(path); it != m_FolderIdCache.end())
            return it->second;
        uint64_t id = HashString(path) | (1ull << 63);
        while (id == 0 || m_NodeMap.contains(id))
            ++id;
        m_FolderIdCache[path] = id;
        return id;
    }

    void SceneHierarchyPanel::SyncTreeSelection()
    {
        if (!m_TreeView)
            return;
        m_SeenSelectionVersion = Sel().GetVersion();
        UpdateCountLabel();
        std::unordered_set<uint64_t> ids;
        ids.reserve(Sel().Count());
        uint64_t primary = 0;
        for (Entity e : Sel().GetEntities())
        {
            if (e)
            {
                const uint64_t id = NodeIdForEntity(e.GetUUID());
                ids.insert(id);
                primary = id;
            }
        }
        m_TreeView->SetSelectedIds(std::move(ids), primary);
    }

    void SceneHierarchyPanel::RebuildTree()
    {
        if (!m_TreeView)
            return;

        m_NodeMap.clear();
        m_FolderIdCache.clear();

        if (!m_Context)
        {
            m_TreeView->SetNodes({});
            if (m_CountLabel)
                m_CountLabel->Text = "No active scene";
            return;
        }

        ApplyHiddenInEditor();
        Sel().Prune(); // (entities deleted since: not selected)
        if (!m_SelectionAnchor)
            m_SelectionAnchor = {};

        const std::string needle = ToLower(m_SearchFilter);
        const bool filtering = !needle.empty();

        const bool hasSubLevels = !m_Context->GetSubLevels().empty();
        size_t totalEntities = 0;
        size_t matchedEntities = 0;

        auto buildEntityNode = [&](auto& self, Entity entity, bool& outMatches) -> NoxUI::UITreeNode
        {
            ++totalEntities;
            const auto& tag = entity.GetComponent<TagComponent>().Tag;
            const UUID uuid = entity.GetUUID();
            const uint64_t nodeId = NodeIdForEntity(uuid);
            m_NodeMap[nodeId] = { NodeKind::Entity, uuid, {} };

            const bool prefabRoot = entity.HasComponent<PrefabInstanceComponent>();
            const bool prefabNode = entity.HasComponent<PrefabNodeComponent>();
            const bool locked = m_Context->IsEntityLocked(entity);
            const bool activeInHierarchy = m_Context->IsActiveInHierarchy(entity);

            NoxUI::UITreeNode node;
            node.Id = nodeId;
            node.Label = tag;
            node.IsFolder = false;
            // The eye: hidden in the editor's view (by itself, or faint when one above is); none in Play.
            node.HasVisibilityToggle = !m_Context->IsRunning();
            node.IsVisible = !m_Context->IsHiddenInEditor(entity);
            node.IsVisibleInHierarchy = !entity.HasComponent<EditorHiddenInHierarchyComponent>();
            node.IsDimmed = locked || !activeInHierarchy;
            node.Draggable = !prefabNode && !locked;
            // Names in the text colour with a grey icon of what the entity is; only prefabs (and what is inside one) keep their colour
            // ("EntityPrefab"), on the name and the icon.
            if (prefabRoot || prefabNode)
            {
                NoxUI::UIColor prefabCol = NoxUI::ThemeColor("EntityPrefab", { 0.48f, 0.74f, 1.00f, 1.0f });
                if (prefabNode && !prefabRoot)
                    prefabCol.a = 0.72f;
                node.TagColor = prefabCol;
                node.LabelColor = prefabCol;
            }
            else
            {
                node.TagColor = { 0.0f, 0.0f, 0.0f, 0.0f }; // (no colour: the tree draws the icon in TextMuted and the name in the text colour)
                node.LabelColor = { 0.0f, 0.0f, 0.0f, 0.0f };
            }
            node.OnPaintIcon = [icon = EntityIcon(entity)](NoxUI::UIDrawList& d, NoxUI::UIVec2 center, float size, NoxUI::UIColor color)
            {
                const float half = size * 0.5f;
                NoxUI::UISvgIcons::Get().Draw(d, icon, { center.x - half, center.y - half }, { center.x + half, center.y + half }, color);
            };

            if (hasSubLevels && !entity.GetParent())
            {
                if (const AssetHandle level = m_Context->GetEntityLevel(entity); level != 0 && AssetManager::IsAssetHandleValid(level))
                    node.Badge = AssetManager::GetMetadata(level).FilePath.stem().string() + (locked ? " (locked)" : "");
                else if (locked)
                    node.Badge = "locked";
            }
            else if (locked)
            {
                node.Badge = "locked";
            }

            bool selfMatches = !filtering || (ToLower(tag).find(needle) != std::string::npos);
            bool anyChildMatches = false;

            if (entity.HasComponent<RelationshipComponent>())
            {
                const auto& children = entity.GetComponent<RelationshipComponent>().Children;
                for (UUID childId : children)
                {
                    if (Entity child = m_Context->GetEntityByUUID(childId))
                    {
                        bool childMatch = false;
                        NoxUI::UITreeNode childNode = self(self, child, childMatch);
                        if (!filtering || childMatch)
                        {
                            node.Children.push_back(std::move(childNode));
                            if (childMatch)
                                anyChildMatches = true;
                        }
                    }
                }
            }

            outMatches = selfMatches || anyChildMatches;
            if (selfMatches && filtering)
                ++matchedEntities;

            node.Expanded = filtering ? anyChildMatches : m_OpenRows.contains(uuid);
            return node;
        };

        const std::set<std::string> folders = CollectFolderPaths();

        auto buildFolderNode = [&](auto& self, const std::string& path, bool& outMatches) -> NoxUI::UITreeNode
        {
            const uint64_t nodeId = NodeIdForFolder(path);
            m_NodeMap[nodeId] = { NodeKind::Folder, 0, path };

            const std::vector<Entity> contents = CollectFolderContents(path);
            bool anyVisible = false;
            for (Entity e : contents)
                anyVisible |= !m_Context->IsHiddenInEditor(e);

            NoxUI::UITreeNode node;
            node.Id = nodeId;
            node.Label = FolderLeaf(path);
            node.IsFolder = true;
            node.HasVisibilityToggle = !m_Context->IsRunning();
            node.IsVisible = anyVisible || contents.empty();
            node.IsVisibleInHierarchy = node.IsVisible;
            node.IsDimmed = contents.empty();
            node.Draggable = true;
            // A folder's icon is one colour like every entity icon (TextMuted), not a coloured folder shape.
            node.TagColor = { 0.0f, 0.0f, 0.0f, 0.0f };
            node.OnPaintIcon = [](NoxUI::UIDrawList& d, NoxUI::UIVec2 center, float size, NoxUI::UIColor color)
            {
                const float half = size * 0.5f;
                NoxUI::UISvgIcons::Get().Draw(d, "lucide:folder", { center.x - half, center.y - half }, { center.x + half, center.y + half }, color);
            };

            const bool selfMatches = !filtering || (ToLower(node.Label).find(needle) != std::string::npos);
            bool anyChildMatches = false;

            for (const std::string& other : folders)
            {
                if (other.size() > path.size() + 1 && other.rfind(path + "/", 0) == 0 && other.find('/', path.size() + 1) == std::string::npos)
                {
                    bool subMatch = false;
                    NoxUI::UITreeNode subFolder = self(self, other, subMatch);
                    if (!filtering || subMatch)
                    {
                        node.Children.push_back(std::move(subFolder));
                        if (subMatch)
                            anyChildMatches = true;
                    }
                }
            }

            std::vector<Entity> inside;
            for (auto handle : m_Context->GetRegistry().view<FolderComponent>())
            {
                Entity entity(handle, m_Context.get());
                const bool hasParent = entity.HasComponent<RelationshipComponent>() && entity.GetComponent<RelationshipComponent>().Parent != 0;
                if (!hasParent && entity.GetComponent<FolderComponent>().Path == path)
                    inside.push_back(entity);
            }
            std::sort(inside.begin(), inside.end(), [](Entity a, Entity b)
            {
                return a.GetComponent<TagComponent>().Tag < b.GetComponent<TagComponent>().Tag;
            });

            for (Entity entity : inside)
            {
                bool childMatch = false;
                NoxUI::UITreeNode childNode = buildEntityNode(buildEntityNode, entity, childMatch);
                if (!filtering || childMatch)
                {
                    node.Children.push_back(std::move(childNode));
                    if (childMatch)
                        anyChildMatches = true;
                }
            }

            outMatches = selfMatches || anyChildMatches;
            node.Expanded = filtering ? anyChildMatches : !m_Context->IsFolderCollapsed(path);
            return node;
        };

        std::vector<NoxUI::UITreeNode> roots;
        for (const std::string& path : folders)
        {
            if (path.find('/') == std::string::npos)
            {
                bool folderMatch = false;
                NoxUI::UITreeNode folderNode = buildFolderNode(buildFolderNode, path, folderMatch);
                if (!filtering || folderMatch)
                    roots.push_back(std::move(folderNode));
            }
        }

        m_Context->GetRegistry().view<TagComponent>().each([&](auto entityHandle, TagComponent&)
        {
            Entity entity(entityHandle, m_Context.get());
            if (entity.HasComponent<RelationshipComponent>() && entity.GetComponent<RelationshipComponent>().Parent != 0)
                return;
            if (entity.HasComponent<FolderComponent>() && !entity.GetComponent<FolderComponent>().Path.empty())
                return;
            bool match = false;
            NoxUI::UITreeNode node = buildEntityNode(buildEntityNode, entity, match);
            if (!filtering || match)
                roots.push_back(std::move(node));
        });

        m_TreeView->SetNodes(std::move(roots));
        m_TotalEntities = totalEntities;
        m_MatchedEntities = matchedEntities;
        m_Filtering = filtering;
        SyncTreeSelection(); // (and the count line)
    }

    void SceneHierarchyPanel::ShowContextMenuForNode(uint64_t nodeId, const NoxUI::UIVec2& screenPos)
    {
        NoxUI::UIContext* ctx = NoxUI::UIContext::GetCurrent();
        if (!ctx || !m_Context)
            return;

        auto it = m_NodeMap.find(nodeId);
        if (it == m_NodeMap.end())
            return;

        std::vector<NoxUI::UIMenuItem> items;

        if (it->second.Kind == NodeKind::Folder)
        {
            const std::string path = it->second.FolderPath;
            const std::set<std::string> allFolders = CollectFolderPaths();

            items.push_back({"New Subfolder", "", [this, allFolders, path]()
            {
                m_Context->AddFolder(UniqueFolderPath(allFolders, path, "New Folder"));
                m_Context->SetFolderCollapsed(path, false);
                m_Dirty = true;
                if (m_OnSceneMutated)
                    m_OnSceneMutated();
            }});
            items.push_back({"Rename", "F2", [this, nodeId]()
            {
                if (m_TreeView)
                    m_TreeView->BeginRename(nodeId);
            }});
            items.push_back({"Select Contents", "", [this, path]()
            {
                Sel().Set(CollectFolderContents(path)); // (locked ones are left out)
                m_SelectionAnchor = Sel().GetPrimary();
                SyncTreeSelection();
                m_Dirty = true;
            }});
            items.push_back({"Hide Contents", "", [this, path]()
            {
                SetFolderContentsHidden(path, true);
                m_Dirty = true;
            }});
            items.push_back({"Show Contents", "", [this, path]()
            {
                SetFolderContentsHidden(path, false);
                m_Dirty = true;
            }});

            if (m_CreateShape)
            {
                std::vector<NoxUI::UIMenuItem> shapeItems;
                for (uint8_t idx = 0; idx < static_cast<uint8_t>(PrimitiveShape::Count); ++idx)
                {
                    const PrimitiveShape shape = static_cast<PrimitiveShape>(idx);
                    shapeItems.push_back({PrimitiveShapes::GetName(shape), "", [this, shape, path]() { m_CreateShape(shape, path); }});
                }
                items.push_back({"Shapes", "", {}, false, true, false, false, "", std::move(shapeItems)});
            }

            items.push_back({"", "", {}, true});
            items.push_back({"Delete Folder", "", [this, path]()
            {
                m_Context->RemoveFolder(path);
                m_Dirty = true;
                if (m_OnSceneMutated)
                    m_OnSceneMutated();
            }});

            NoxUI::UIMenuPopup::ShowContextMenu(*ctx, screenPos, std::move(items));
            return;
        }

        Entity entity = m_Context->GetEntityByUUID(it->second.EntityId);
        if (!entity)
            return;
        if (!IsSelected(entity))
            SetSelectedEntity(entity);

        const bool locked = m_Context->IsEntityLocked(entity);

        if (m_FocusEntity)
        {
            items.push_back({"Focus", "F", [this, entity]() { m_FocusEntity(entity); }});
        }
        items.push_back({"Rename", "F2", [this, nodeId]()
        {
            if (m_TreeView)
                m_TreeView->BeginRename(nodeId);
        }, false, !locked});
        items.push_back({"Duplicate", "Ctrl+D", [this]() { DuplicateSelection(); }, false, !locked});
        items.push_back({"Create Child Entity", "", [this, entity, parentId = entity.GetUUID()]() mutable
        {
            Entity child = m_Context->CreateEntity("Empty Entity");
            child.SetParent(entity);
            m_OpenRows.insert(parentId);
            SetSelectedEntity(child);
            m_Dirty = true;
            if (m_OnSceneMutated)
                m_OnSceneMutated();
        }, false, !locked});

        if (m_CreatePrefab)
        {
            items.push_back({"Create Prefab", "", [this, uuid = entity.GetUUID()]() { m_CreatePrefab(uuid); }});
        }

        if (!m_Context->GetSubLevels().empty() && !m_Context->IsRunning())
        {
            const std::vector<Entity> moved = Sel().GetEntities();
            const AssetHandle from = m_Context->GetEntityLevel(entity);
            std::vector<NoxUI::UIMenuItem> levelItems;
            levelItems.push_back({"Persistent Level", "", [this, moved]()
            {
                m_Context->MoveToLevel(moved, 0);
                m_Dirty = true;
                if (m_OnSceneMutated)
                    m_OnSceneMutated();
            }, false, true, from == 0});

            for (const Scene::SubLevel& subLevel : m_Context->GetSubLevels())
            {
                const std::string name = AssetManager::IsAssetHandleValid(subLevel.Level)
                    ? AssetManager::GetMetadata(subLevel.Level).FilePath.stem().string()
                    : std::string("(missing scene)");
                const bool enabled = subLevel.Loaded && subLevel.Visible && !subLevel.Locked;
                levelItems.push_back({name, "", [this, moved, level = subLevel.Level]()
                {
                    m_Context->MoveToLevel(moved, level);
                    m_Dirty = true;
                    if (m_OnSceneMutated)
                        m_OnSceneMutated();
                }, false, enabled, from == subLevel.Level});
            }
            items.push_back({"Move to Level", "", {}, false, true, false, false, "", std::move(levelItems)});
        }

        if (entity.GetParent())
        {
            items.push_back({"Unparent", "", [this]()
            {
                const std::vector<Entity> selected = Sel().GetEntities();
                ReparentEntities(selected, Entity{});
                m_Dirty = true;
                if (m_OnSceneMutated)
                    m_OnSceneMutated();
            }, false, !locked});
        }

        items.push_back({"", "", {}, true});
        items.push_back({"Delete", "Del", [this]() { DeleteSelection(); }, false, !locked});

        NoxUI::UIMenuPopup::ShowContextMenu(*ctx, screenPos, std::move(items));
    }

    void SceneHierarchyPanel::ShowBlankContextMenu(const NoxUI::UIVec2& screenPos)
    {
        ShowAddMenu(screenPos);
    }

    void SceneHierarchyPanel::ShowAddMenu(const NoxUI::UIVec2& screenPos)
    {
        NoxUI::UIContext* ctx = NoxUI::UIContext::GetCurrent();
        if (!ctx || !m_Context)
            return;

        std::vector<NoxUI::UIMenuItem> items;
        items.push_back({"New Folder", "", [this]()
        {
            const std::set<std::string> existing = CollectFolderPaths();
            m_Context->AddFolder(UniqueFolderPath(existing, std::string(), "New Folder"));
            m_Dirty = true;
            if (m_OnSceneMutated)
                m_OnSceneMutated();
        }});
        items.push_back({"Create Empty Entity", "", [this]()
        {
            Entity created = m_Context->CreateEntity("Empty Entity");
            SetSelectedEntity(created);
            m_Dirty = true;
            if (m_OnSceneMutated)
                m_OnSceneMutated();
        }});

        if (m_CreateShape)
        {
            std::vector<NoxUI::UIMenuItem> shapeItems;
            for (uint8_t idx = 0; idx < static_cast<uint8_t>(PrimitiveShape::Count); ++idx)
            {
                const PrimitiveShape shape = static_cast<PrimitiveShape>(idx);
                shapeItems.push_back({PrimitiveShapes::GetName(shape), "", [this, shape]() { m_CreateShape(shape, std::string()); }});
            }
            items.push_back({"Shapes", "", {}, false, true, false, false, "", std::move(shapeItems)});
        }
        items.push_back(Entities2D::Menu(*m_Context, [this](Entities2D::Kind kind)
        {
            SetSelectedEntity(Entities2D::Create(*m_Context, kind, m_PlacePoint2D ? m_PlacePoint2D() : glm::dvec3(0.0)));
            m_Dirty = true;
            if (m_OnSceneMutated)
                m_OnSceneMutated();
        }));

        items.push_back({"", "", {}, true});
        items.push_back({"Expand All", "", [this]()
        {
            for (const std::string& path : CollectFolderPaths())
                m_Context->SetFolderCollapsed(path, false);
            for (auto handle : m_Context->GetRegistry().view<IDComponent, RelationshipComponent>())
            {
                if (!m_Context->GetRegistry().get<RelationshipComponent>(handle).Children.empty())
                    m_OpenRows.insert(m_Context->GetRegistry().get<IDComponent>(handle).ID);
            }
            m_Dirty = true;
        }});
        items.push_back({"Collapse All", "", [this]()
        {
            for (const std::string& path : CollectFolderPaths())
                m_Context->SetFolderCollapsed(path, true);
            m_OpenRows.clear();
            m_Dirty = true;
        }});

        NoxUI::UIMenuPopup::ShowContextMenu(*ctx, screenPos, std::move(items));
    }
}
