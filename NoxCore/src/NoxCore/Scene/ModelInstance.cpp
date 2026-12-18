#include "ModelInstance.h"

#include "NoxCore/Math/Math.h"

#include <algorithm>
#include <functional>
#include <string>
#include <unordered_map>
#include <unordered_set>

#include "Entity.h"
#include "Scene.h"
#include "NoxCore/Animation/AnimationSequence.h"
#include "NoxCore/Animation/Skeleton.h"
#include "NoxCore/Asset/AssetManager.h"
#include "NoxCore/Core/Log.h"
#include "NoxCore/Renderer/Mesh.h"

namespace Nox
{
    namespace
    {
        // Spawn slots: the glTF nodes, then one per light and one per camera (lights and cameras without a node of
        // their own spawn as extra children of the root; the slots of those on a node stay unused).
        template <typename MeshAsset>
        size_t slotCount(const MeshAsset& mesh)
        {
            return mesh.GetNodes().size() + mesh.GetLights().size() + mesh.GetCameras().size();
        }

        TransformComponent makeTransform(const glm::vec3& translation, const glm::quat& rotation, const glm::vec3& scale)
        {
            TransformComponent transform;
            transform.Translation = glm::dvec3(translation);
            transform.Rotation = glm::eulerAngles(rotation);
            transform.Scale = scale;
            return transform;
        }

        // A slot's entity as the model spawns it: its name and local transform.
        struct SlotDefaults
        {
            std::string Name;
            TransformComponent Transform;
        };

        template <typename MeshAsset>
        SlotDefaults slotDefaults(const MeshAsset& mesh, size_t slot)
        {
            const auto& nodes = mesh.GetNodes();
            if (slot < nodes.size())
            {
                const MeshNodeData& node = nodes[slot];
                return { node.Name.empty() ? "Node " + std::to_string(slot) : node.Name, makeTransform(node.Translation, node.Rotation, node.Scale) };
            }
            slot -= nodes.size();
            if (slot < mesh.GetLights().size())
            {
                const LightNodeData& light = mesh.GetLights()[slot];
                return { light.Name.empty() ? "Light " + std::to_string(slot) : light.Name, makeTransform(light.Translation, light.Rotation, light.Scale) };
            }
            slot -= mesh.GetLights().size();
            const CameraNodeData& camera = mesh.GetCameras()[slot];
            return { camera.Name.empty() ? "Camera " + std::to_string(slot) : camera.Name, makeTransform(camera.Translation, camera.Rotation, camera.Scale) };
        }

        // Calls function with the model's loaded Mesh or StaticMesh; false when it is not loaded (or not a model).
        template <typename Function>
        bool withModel(AssetHandle model, Function&& function)
        {
            const AssetType type = AssetManager::GetAssetType(model);
            if (type == AssetType::StaticMesh)
            {
                if (const StaticMesh* mesh = AssetManager::FindLoadedAsset<StaticMesh>(model))
                {
                    function(*mesh);
                    return true;
                }
            }
            else if (type == AssetType::Mesh || type == AssetType::MeshSource)
            {
                if (const Mesh* mesh = AssetManager::FindLoadedAsset<Mesh>(model))
                {
                    function(*mesh);
                    return true;
                }
            }
            return false;
        }

        // Parent links only: the child keeps its local transform (Entity::SetParent converts world transforms, which
        // are not computed yet for fresh entities).
        void attach(Entity child, Entity parent)
        {
            if (!child.HasComponent<RelationshipComponent>())
                child.AddComponent<RelationshipComponent>();
            if (!parent.HasComponent<RelationshipComponent>())
                parent.AddComponent<RelationshipComponent>();
            child.GetComponent<RelationshipComponent>().Parent = parent.GetUUID();
            parent.GetComponent<RelationshipComponent>().Children.push_back(child.GetUUID());
        }

        // Sets a transform from a matrix without glm::decompose (its orientation has been unreliable in this codebase): scale =
        // column lengths, rotation = the normalized basis (a mirrored transform flips one axis), translation = the last column.
        void setFromMatrix(TransformComponent& transform, const glm::dmat4& worldMatrix)
        {
            const glm::mat4 matrix = Math::RelativeTo(worldMatrix, glm::dvec3(worldMatrix[3])); // (the rotation and scale; translation below)
            glm::vec3 scale(glm::length(glm::vec3(matrix[0])), glm::length(glm::vec3(matrix[1])), glm::length(glm::vec3(matrix[2])));
            transform.Translation = glm::dvec3(worldMatrix[3]);
            if (scale.x < 1e-8f || scale.y < 1e-8f || scale.z < 1e-8f)
            {
                transform.Rotation = glm::vec3(0.0f);
                transform.Scale = glm::max(scale, glm::vec3(1e-4f));
                return;
            }

            glm::mat3 basis(glm::vec3(matrix[0]) / scale.x, glm::vec3(matrix[1]) / scale.y, glm::vec3(matrix[2]) / scale.z);
            if (glm::determinant(basis) < 0.0f)
            {
                scale.x = -scale.x;
                basis[0] = -basis[0];
            }
            transform.Rotation = glm::eulerAngles(glm::quat_cast(basis));
            transform.Scale = scale;
        }

        // True when the entity carries nothing but what a fresh model instance root has, so destroying it loses nothing.
        bool onlyInstanceComponents(Scene& scene, Entity root)
        {
            size_t count = 0;
            for (auto [id, storage] : scene.GetRegistry().storage())
            {
                if (storage.contains(static_cast<entt::entity>(root)))
                    ++count;
            }
            // ID, Tag, Transform, WorldTransform, DirtyTransform, ModelInstance (+ Relationship with a parent, Folder).
            return count <= 8; // + a FolderComponent
        }

        void addLight(Entity entity, const LightNodeData& light)
        {
            if (light.Type == GltfLightType::Directional)
            {
                auto& component = entity.AddComponent<DirectionalLightComponent>();
                component.Color = light.Color;
                component.Intensity = light.Intensity;
            }
            else if (light.Type == GltfLightType::Point)
            {
                auto& component = entity.AddComponent<PointLightComponent>();
                component.Color = light.Color;
                component.Intensity = light.Intensity;
                component.Range = light.Range;
            }
            else if (light.Type == GltfLightType::Spot)
            {
                auto& component = entity.AddComponent<SpotLightComponent>();
                component.Color = light.Color;
                component.Intensity = light.Intensity;
                component.Range = light.Range;
                component.InnerAngle = light.InnerConeAngle;
                component.OuterAngle = light.OuterConeAngle;
            }
        }

        // The model's first camera becomes the scene's primary camera (used by Play) unless the scene has one.
        void addCamera(Scene& scene, Entity entity, const CameraNodeData& camera)
        {
            const bool primary = !scene.GetPrimaryCameraEntity();
            auto& component = entity.AddOrReplaceComponent<CameraComponent>(); // sets the viewport aspect
            if (camera.Type == GltfCameraType::Orthographic)
                component.Camera.SetOrthographic(camera.OrthographicSize, camera.NearClip, camera.FarClip);
            else
                component.Camera.SetPerspective(camera.VerticalFov, camera.NearClip, camera.FarClip);
            component.Primary = primary;
        }

        struct ClipTargets
        {
            AssetHandle Handle = 0;
            std::vector<int32_t> Nodes; // sorted, unique
        };

        // How a node's data reaches the others of its model: its asset (a mesh collider of the model's own submeshes), the entities of
        // the other nodes (a joint's other end), the per-mesh assets of an Import Into Level (a mesh collider's glTF mesh), and the
        // scale of joint lengths not baked into the cook (Import Into Level's root scale).
        struct NodeLinks
        {
            AssetHandle Model = 0;
            std::function<Entity(int32_t)> NodeEntity;
            std::function<AssetHandle(int32_t)> LevelMesh;
            float LengthScale = 1.0f;
        };

        // What the file gave a node besides its mesh: its glTF extras (MetadataComponent) and physics (a body, its collider, collision
        // filter and joint).
        void addNodeData(Entity entity, const MeshNodeData& node, const NodeLinks& links = {})
        {
            if (!node.Extras.empty())
                entity.AddOrReplaceComponent<MetadataComponent>().Values = node.Extras;

            const NodePhysics& physics = node.Physics;
            if (physics.Body != NodePhysics::BodyType::None)
            {
                auto& body = entity.AddOrReplaceComponent<RigidBody3DComponent>();
                body.Type = physics.Body == NodePhysics::BodyType::Static    ? RigidBody3DComponent::BodyType::Static
                          : physics.Body == NodePhysics::BodyType::Kinematic ? RigidBody3DComponent::BodyType::Kinematic
                                                                              : RigidBody3DComponent::BodyType::Dynamic;
                body.Mass = physics.Mass;
                body.GravityFactor = physics.GravityFactor;
                body.IsSensor = physics.Trigger;
            }
            switch (physics.Shape)
            {
            case NodePhysics::ShapeType::Box:
            {
                auto& box = entity.AddOrReplaceComponent<BoxCollider3DComponent>();
                box.HalfExtents = physics.Size;
                box.Friction = physics.Friction;
                box.Restitution = physics.Restitution;
                break;
            }
            case NodePhysics::ShapeType::Sphere:
            {
                auto& sphere = entity.AddOrReplaceComponent<SphereCollider3DComponent>();
                sphere.Radius = physics.Size.x;
                sphere.Friction = physics.Friction;
                sphere.Restitution = physics.Restitution;
                break;
            }
            case NodePhysics::ShapeType::Capsule:
            {
                auto& capsule = entity.AddOrReplaceComponent<CapsuleCollider3DComponent>();
                capsule.Radius = physics.Size.x;
                capsule.HalfHeight = physics.Size.y;
                capsule.BottomRadius = physics.Size.z;
                capsule.Friction = physics.Friction;
                capsule.Restitution = physics.Restitution;
                break;
            }
            case NodePhysics::ShapeType::Cylinder:
            {
                auto& cylinder = entity.AddOrReplaceComponent<CylinderCollider3DComponent>();
                cylinder.Radius = physics.Size.x;
                cylinder.HalfHeight = physics.Size.y;
                cylinder.BottomRadius = physics.Size.z;
                cylinder.Friction = physics.Friction;
                cylinder.Restitution = physics.Restitution;
                break;
            }
            case NodePhysics::ShapeType::Plane:
            {
                auto& plane = entity.AddOrReplaceComponent<PlaneCollider3DComponent>();
                plane.HalfSize = glm::vec2(physics.Size.x, physics.Size.z);
                plane.Friction = physics.Friction;
                plane.Restitution = physics.Restitution;
                break;
            }
            case NodePhysics::ShapeType::Mesh:
            {
                // Import Into Level: the glTF mesh's own asset; a model: its submeshes in the model's asset (none: left out).
                const AssetHandle levelMesh = links.LevelMesh ? links.LevelMesh(physics.ColliderMesh) : AssetHandle(0);
                if (levelMesh == 0 && (links.Model == 0 || physics.ColliderSubmeshCount == 0))
                    break;
                auto& mesh = entity.AddOrReplaceComponent<MeshCollider3DComponent>();
                mesh.Mesh = levelMesh != 0 ? levelMesh : links.Model;
                mesh.SubmeshIndex = levelMesh != 0 ? 0 : physics.ColliderFirstSubmesh;
                mesh.SubmeshCount = levelMesh != 0 ? UINT32_MAX : physics.ColliderSubmeshCount;
                mesh.Convex = physics.Convex;
                mesh.Friction = physics.Friction;
                mesh.Restitution = physics.Restitution;
                break;
            }
            default:
                break;
            }

            if (!physics.Systems.empty() || !physics.CollideWith.empty() || !physics.NotCollideWith.empty())
            {
                auto& filter = entity.AddOrReplaceComponent<CollisionFilter3DComponent>();
                filter.Systems = physics.Systems;
                filter.CollideWith = physics.CollideWith;
                filter.NotCollideWith = physics.NotCollideWith;
            }

            const NodePhysics::Joint& data = physics.JointData;
            Entity other = data.ConnectedNode >= 0 && links.NodeEntity ? links.NodeEntity(data.ConnectedNode) : Entity();
            if (other)
            {
                auto& joint = entity.AddOrReplaceComponent<PhysicsJoint3DComponent>();
                joint.ConnectedEntity = other.GetUUID();
                joint.EnableCollision = data.EnableCollision;
                for (int axis = 0; axis < 6; ++axis)
                {
                    const float scale = axis < 3 ? links.LengthScale : 1.0f;
                    joint.Axes[axis] = static_cast<PhysicsJoint3DComponent::Motion>(std::min<uint8_t>(data.Axes[axis], 2));
                    joint.Min[axis] = data.Min[axis] * scale;
                    joint.Max[axis] = data.Max[axis] * scale;
                    const NodePhysics::Joint::Drive& from = data.Drives[axis];
                    joint.Drives[axis] = { from.Enabled, from.PositionTarget * scale, from.VelocityTarget * scale, from.Stiffness, from.Damping, from.MaxForce };
                }
                for (int axis = 0; axis < 3; ++axis)
                {
                    joint.LimitStiffness[axis] = data.LimitStiffness[axis];
                    joint.LimitDamping[axis] = data.LimitDamping[axis];
                }
            }
        }

        // A node that keeps the model's hierarchy: one without a mesh that carries data (the flat placement would drop it), or a joint
        // (its other end must be an entity of its own).
        bool carriesData(const MeshNodeData& node)
        {
            if (node.Parent == MeshNodeData::OutsideScene)
                return false;
            return node.Physics.JointData.ConnectedNode >= 0 || (node.SubmeshCount == 0 && (!node.Extras.empty() || node.Physics.Any()));
        }

        bool sharesNode(const std::vector<int32_t>& a, const std::vector<int32_t>& b)
        {
            size_t i = 0, j = 0;
            while (i < a.size() && j < b.size())
            {
                if (a[i] == b[j])
                    return true;
                if (a[i] < b[j])
                    ++i;
                else
                    ++j;
            }
            return false;
        }

        // Clips whose target nodes overlap form one group (union-find); returns the first clip of every group.
        std::vector<size_t> clipGroupLeaders(const std::vector<ClipTargets>& clips)
        {
            std::vector<size_t> group(clips.size());
            for (size_t i = 0; i < clips.size(); ++i)
                group[i] = i;
            std::function<size_t(size_t)> findGroup = [&](size_t i) -> size_t
            {
                return group[i] == i ? i : (group[i] = findGroup(group[i]));
            };
            for (size_t i = 0; i < clips.size(); ++i)
                for (size_t j = i + 1; j < clips.size(); ++j)
                    if (sharesNode(clips[i].Nodes, clips[j].Nodes))
                        group[findGroup(j)] = findGroup(i);

            std::vector<size_t> leaders;
            std::vector<bool> groupAssigned(clips.size(), false);
            for (size_t i = 0; i < clips.size(); ++i)
            {
                const size_t root = findGroup(i);
                if (groupAssigned[root])
                    continue;
                groupAssigned[root] = true;
                leaders.push_back(i);
            }
            return leaders;
        }

        // glTF animations are independent clips. Blender exports one per animated object (Bistro: each fan part has its
        // own), and those all play at once; a character's clips (Fox: Survey/Walk/Run) all target the same joints and are
        // alternatives. So: clips whose target nodes overlap form one group that shares a single animator (first clip
        // plays, the rest are swappable), and every disjoint group gets its own animator so they run simultaneously.
        template <typename MeshAsset>
        void addAnimators(const MeshAsset& mesh, const Skeleton* skeleton, const std::vector<Entity>& spawned, const std::vector<UUID>& nodeTable)
        {
            const size_t nodeCount = mesh.GetNodes().size();

            // Skinned meshes follow their joint entities (glTF skinning) instead of evaluating a private skeleton copy.
            Entity firstSkinnedMesh;
            for (size_t index = 0; index < nodeCount; ++index)
            {
                Entity node = spawned[index];
                if (node && node.HasComponent<AnimatorComponent>() && node.GetComponent<AnimatorComponent>().Skeleton != 0)
                {
                    node.GetComponent<AnimatorComponent>().NodeEntities = nodeTable;
                    if (!firstSkinnedMesh)
                        firstSkinnedMesh = node;
                }
            }

            std::vector<ClipTargets> clips;
            for (AssetHandle clipHandle : mesh.GetAnimationAssets())
            {
                const AnimationSequence* clip = AssetManager::FindLoadedAsset<AnimationSequence>(clipHandle);
                if (!clip)
                    continue;
                // The nodes it moves and the nodes whose morph targets it animates (a morph-only clip has no channels).
                ClipTargets targets{ clipHandle, {} };
                for (const auto& channel : clip->Channels)
                {
                    if (channel.TargetNodeIndex >= 0 && channel.TargetNodeIndex < static_cast<int32_t>(nodeCount))
                        targets.Nodes.push_back(channel.TargetNodeIndex);
                }
                for (const MorphCurve& curve : clip->MorphCurves)
                {
                    if (curve.TargetNodeIndex >= 0 && curve.TargetNodeIndex < static_cast<int32_t>(nodeCount))
                        targets.Nodes.push_back(curve.TargetNodeIndex);
                }
                std::sort(targets.Nodes.begin(), targets.Nodes.end());
                targets.Nodes.erase(std::unique(targets.Nodes.begin(), targets.Nodes.end()), targets.Nodes.end());
                if (!targets.Nodes.empty())
                    clips.push_back(std::move(targets));
            }

            std::vector<int32_t> jointIndices;
            if (skeleton && !skeleton->Skins.empty() && skeleton->Skins[0])
            {
                for (const Node* joint : skeleton->Skins[0]->Joints)
                    if (joint)
                        jointIndices.push_back(joint->Index);
                std::sort(jointIndices.begin(), jointIndices.end());
            }

            for (const size_t i : clipGroupLeaders(clips))
            {
                // Clip i is the group's first (sorted) clip -> the default. Joint clips belong to the skinned mesh (it
                // plays them and skins from them); anything else goes on the node it animates.
                // The first of its nodes that was placed (a per-mesh asset places either its plain node or its file-layout ones).
                Entity owner;
                if (firstSkinnedMesh && sharesNode(clips[i].Nodes, jointIndices))
                    owner = firstSkinnedMesh;
                for (size_t n = 0; !owner && n < clips[i].Nodes.size(); ++n)
                    if (clips[i].Nodes[n] < static_cast<int32_t>(spawned.size()))
                        owner = spawned[clips[i].Nodes[n]];
                if (!owner)
                    continue;

                if (owner.HasComponent<AnimatorComponent>() && owner.GetComponent<AnimatorComponent>().Animation != 0)
                {
                    NOX_CORE_WARN("Animation clip {} targets entity '{}' which already plays another clip; skipped.",
                                  static_cast<uint64_t>(clips[i].Handle), owner.GetName());
                    continue;
                }

                auto& animator = owner.HasComponent<AnimatorComponent>() ? owner.GetComponent<AnimatorComponent>() : owner.AddComponent<AnimatorComponent>();
                animator.Animation = clips[i].Handle;
                animator.NodeEntities = nodeTable;
            }
        }

        // False while the skeleton or a clip is still loading (requested).
        template <typename MeshAsset>
        bool spawn(Scene& scene, Entity root, const MeshAsset& mesh)
        {
            bool loading = false;
            if (mesh.GetSkeletonAsset() != 0)
                loading |= AssetManager::RequestAsset(mesh.GetSkeletonAsset()) == AssetState::Loading;
            for (AssetHandle clip : mesh.GetAnimationAssets())
                loading |= AssetManager::RequestAsset(clip) == AssetState::Loading;
            if (loading)
                return false;

            auto& instance = root.GetComponent<ModelInstanceComponent>();
            const UUID rootID = root.GetUUID();
            const auto& nodes = mesh.GetNodes();
            const std::unordered_set<uint32_t> removed(instance.RemovedNodes.begin(), instance.RemovedNodes.end());
            // A per-mesh asset holds an identity node (a plain drag places that) and the file's instances of the mesh
            // (placed by dragging several assets together): one of the two kinds spawns, never both.
            const bool hasLayoutNodes = std::any_of(nodes.begin(), nodes.end(), [](const MeshNodeData& node) { return node.Parent == MeshNodeData::FileLayoutParent; });
            const bool atFileLayout = instance.AtFileLayout;
            const Skeleton* skeleton = mesh.GetSkeletonAsset() != 0 ? AssetManager::FindLoadedAsset<Skeleton>(mesh.GetSkeletonAsset()) : nullptr;
            const bool skinned = skeleton && !skeleton->Skins.empty();

            // A skinned character is a skeletal mesh (UE5): one entity holding the mesh and its animator, no node or
            // joint entities -- the pose goes straight into skinning matrices (Scene::UpdateAnimators' self-contained
            // path), bones are data. It stops being a model instance, so everything on it saves as ordinary
            // components. Lights and cameras in such a file are not spawned. The cook gives every character one skin
            // (MeshImporter's UnifySkins: several skins merged, meshes under a joint bound to it rigidly).
            if (skinned && skeleton->Skins.size() == 1)
            {
                const AssetHandle model = instance.Model;
                const auto& clips = mesh.GetAnimationAssets();

                // Components the root already carries stay (Unreal's per-actor overrides): its material slots, its animator.
                auto& meshComponent = root.AddOrReplaceComponent<MeshComponent>();
                meshComponent.Mesh = model;
                meshComponent.SubmeshIndex = 0;
                meshComponent.SubmeshCount = UINT32_MAX;
                if (!root.HasComponent<MaterialComponent>())
                    root.AddComponent<MaterialComponent>();

                auto& animator = root.HasComponent<AnimatorComponent>() ? root.GetComponent<AnimatorComponent>() : root.AddComponent<AnimatorComponent>();
                animator.Skeleton = mesh.GetSkeletonAsset();
                if (!clips.empty())
                    animator.Animation = clips.front();

                root.RemoveComponent<ModelInstanceComponent>(); // `instance` is gone
                return true;
            }

            // A model that is one plain mesh node -- a per-mesh asset, a single Blender cube -- is just a mesh entity (like an
            // Unreal static mesh actor), not a root with one child. Lights, cameras, animations, several nodes or a
            // hierarchy keep the instance/node structure. A per-mesh asset dropped with the file layout has one node per
            // place the file used the mesh: exactly one place flattens too.
            if (mesh.GetLights().empty() && mesh.GetCameras().empty() && mesh.GetAnimationAssets().empty() && instance.Overrides.empty())
            {
                const MeshNodeData* only = nullptr;
                size_t active = 0;
                for (size_t slot = 0; slot < nodes.size(); ++slot)
                {
                    if (removed.contains(static_cast<uint32_t>(slot)) ||
                        (hasLayoutNodes && (nodes[slot].Parent == MeshNodeData::FileLayoutParent) != atFileLayout))
                        continue;
                    ++active;
                    only = &nodes[slot];
                }

                auto& rootTransform = root.GetComponent<TransformComponent>();
                if (active == 1 && only->SubmeshCount > 0 && (only->Parent == -1 || only->Parent == MeshNodeData::FileLayoutParent) &&
                    rootTransform.Rotation == glm::vec3(0.0f))
                {
                    const AssetHandle model = instance.Model;
                    const TransformComponent placed = makeTransform(only->Translation, only->Rotation, only->Scale);
                    rootTransform.Translation += glm::dvec3(rootTransform.Scale) * placed.Translation;
                    rootTransform.Rotation = placed.Rotation;
                    rootTransform.Scale *= placed.Scale;
                    root.MarkTransformDirty();

                    auto& meshComponent = root.AddOrReplaceComponent<MeshComponent>();
                    meshComponent.Mesh = model;
                    meshComponent.SubmeshIndex = only->FirstSubmesh;
                    meshComponent.SubmeshCount = only->SubmeshCount;
                    // A material the root already carries is its override (the Basic template's floor: the world grid) and stays.
                    if (!root.HasComponent<MaterialComponent>())
                        root.AddComponent<MaterialComponent>();
                    addNodeData(root, *only, NodeLinks{ model });
                    root.RemoveComponent<ModelInstanceComponent>(); // `instance` is gone
                    return true;
                }
            }

            // Importing never makes hierarchy (Unreal's outliner is a flat list of actors): every mesh node, light and camera of
            // the model becomes an entity of its own, side by side under the instance's parent, at its world transform; empty
            // grouping nodes vanish. Hierarchy stays where it is needed: animated models (a node animation moves parent-relative
            // transforms), models with overrides, and roots that carry other components.
            if (mesh.GetAnimationAssets().empty() && instance.Overrides.empty() && onlyInstanceComponents(scene, root) &&
                std::none_of(nodes.begin(), nodes.end(), carriesData))
            {
                std::vector<size_t> meshSlots;
                for (size_t slot = 0; slot < nodes.size(); ++slot)
                {
                    if (!removed.contains(static_cast<uint32_t>(slot)) && nodes[slot].SubmeshCount > 0 &&
                        !(hasLayoutNodes && (nodes[slot].Parent == MeshNodeData::FileLayoutParent) != atFileLayout))
                        meshSlots.push_back(slot);
                }

                if (meshSlots.size() + mesh.GetLights().size() + mesh.GetCameras().size() > 0)
                {
                    const AssetHandle model = instance.Model;
                    const glm::dmat4 rootLocal = root.GetComponent<TransformComponent>().GetTransform();
                    const std::string baseName = root.GetName();
                    Entity parent;
                    if (root.HasComponent<RelationshipComponent>() && root.GetComponent<RelationshipComponent>().Parent != 0)
                        parent = scene.GetEntityByUUID(root.GetComponent<RelationshipComponent>().Parent);

                    // World matrix of every node (model space), shared with the Mesh window's preview.
                    const std::vector<glm::mat4> world = ModelInstance::NodeWorldTransforms(nodes);
                    auto worldOf = [&](size_t index) -> const glm::mat4& { return world[index]; };

                    const std::string rootFolder = root.HasComponent<FolderComponent>() ? root.GetComponent<FolderComponent>().Path : std::string();
                    auto place = [&](Entity entity, const glm::mat4& modelSpace)
                    {
                        setFromMatrix(entity.GetComponent<TransformComponent>(), rootLocal * glm::dmat4(modelSpace));
                        if (!rootFolder.empty())
                            entity.AddComponent<FolderComponent>(rootFolder);
                        if (parent)
                            attach(entity, parent);
                    };

                    const bool perMeshAsset = hasLayoutNodes;
                    for (size_t i = 0; i < meshSlots.size(); ++i)
                    {
                        const MeshNodeData& node = nodes[meshSlots[i]];
                        std::string name = (perMeshAsset || node.Name.empty()) ? baseName : node.Name;
                        if (perMeshAsset && meshSlots.size() > 1)
                            name += "_" + std::to_string(i + 1);

                        Entity piece = scene.CreateEntity(name);
                        auto& meshComponent = piece.AddComponent<MeshComponent>();
                        meshComponent.Mesh = model;
                        meshComponent.SubmeshIndex = node.FirstSubmesh;
                        meshComponent.SubmeshCount = node.SubmeshCount;
                        piece.AddComponent<MaterialComponent>();
                        addNodeData(piece, node, NodeLinks{ model });
                        place(piece, worldOf(meshSlots[i]));
                    }

                    for (size_t i = 0; i < mesh.GetLights().size(); ++i)
                    {
                        const LightNodeData& light = mesh.GetLights()[i];
                        const bool onNode = light.NodeIndex >= 0 && light.NodeIndex < static_cast<int32_t>(nodes.size());
                        Entity lightEntity = scene.CreateEntity(light.Name.empty() ? "Light " + std::to_string(i) : light.Name);
                        addLight(lightEntity, light);
                        place(lightEntity, onNode ? worldOf(static_cast<size_t>(light.NodeIndex))
                                                  : Math::ToFloat(makeTransform(light.Translation, light.Rotation, light.Scale).GetTransform()));
                    }
                    for (size_t i = 0; i < mesh.GetCameras().size(); ++i)
                    {
                        const CameraNodeData& camera = mesh.GetCameras()[i];
                        const bool onNode = camera.NodeIndex >= 0 && camera.NodeIndex < static_cast<int32_t>(nodes.size());
                        Entity cameraEntity = scene.CreateEntity(camera.Name.empty() ? "Camera " + std::to_string(i) : camera.Name);
                        addCamera(scene, cameraEntity, camera);
                        place(cameraEntity, onNode ? worldOf(static_cast<size_t>(camera.NodeIndex))
                                                   : Math::ToFloat(makeTransform(camera.Translation, camera.Rotation, camera.Scale).GetTransform()));
                    }

                    scene.DestroyEntity(root); // `instance` is gone
                    return true;
                }
            }

            std::vector<Entity> spawned(slotCount(mesh));
            auto spawnSlot = [&](size_t slot) -> Entity
            {
                if (removed.contains(static_cast<uint32_t>(slot)) ||
                    (slot < nodes.size() && nodes[slot].Parent == MeshNodeData::OutsideScene) ||
                    (hasLayoutNodes && slot < nodes.size() && (nodes[slot].Parent == MeshNodeData::FileLayoutParent) != atFileLayout))
                    return {};
                const SlotDefaults defaults = slotDefaults(mesh, slot);
                Entity entity = scene.CreateEntityWithUUID(ModelInstance::NodeUUID(rootID, static_cast<uint32_t>(slot)), defaults.Name);
                auto& node = entity.AddComponent<ModelNodeComponent>();
                node.Instance = rootID;
                node.NodeIndex = static_cast<uint32_t>(slot);
                entity.GetComponent<TransformComponent>() = defaults.Transform;
                spawned[slot] = entity;
                return entity;
            };

            for (size_t index = 0; index < nodes.size(); ++index)
                spawnSlot(index);
            for (size_t index = 0; index < nodes.size(); ++index)
            {
                Entity node = spawned[index];
                if (!node)
                    continue;
                // A node whose parent was removed hangs off the root.
                const int32_t parent = nodes[index].Parent;
                attach(node, parent >= 0 && parent < static_cast<int32_t>(nodes.size()) && spawned[parent] ? spawned[parent] : root);
                NodeLinks links{ instance.Model };
                links.NodeEntity = [&](int32_t other) { return other >= 0 && other < static_cast<int32_t>(nodes.size()) ? spawned[other] : Entity(); };
                addNodeData(node, nodes[index], links);

                if (nodes[index].SubmeshCount > 0)
                {
                    auto& meshComponent = node.AddComponent<MeshComponent>();
                    meshComponent.Mesh = instance.Model;
                    meshComponent.SubmeshIndex = nodes[index].FirstSubmesh;
                    meshComponent.SubmeshCount = nodes[index].SubmeshCount;
                    node.AddComponent<MaterialComponent>(); // no overrides: the mesh's materials
                    if (skinned)
                        node.AddComponent<AnimatorComponent>().Skeleton = mesh.GetSkeletonAsset();
                }
            }

            // A model without nodes draws all of it on the root.
            if (nodes.empty() && !root.HasComponent<MeshComponent>())
            {
                auto& meshComponent = root.AddComponent<MeshComponent>();
                meshComponent.Mesh = instance.Model;
                meshComponent.SubmeshIndex = 0;
                meshComponent.SubmeshCount = UINT32_MAX;
                if (!root.HasComponent<MaterialComponent>())
                    root.AddComponent<MaterialComponent>();
            }

            const auto& lights = mesh.GetLights();
            for (size_t index = 0; index < lights.size(); ++index)
            {
                const int32_t nodeIndex = lights[index].NodeIndex;
                if (nodeIndex >= 0 && nodeIndex < static_cast<int32_t>(nodes.size()))
                {
                    if (spawned[nodeIndex])
                        addLight(spawned[nodeIndex], lights[index]);
                }
                else if (Entity light = spawnSlot(nodes.size() + index))
                {
                    attach(light, root);
                    addLight(light, lights[index]);
                }
            }

            const auto& cameras = mesh.GetCameras();
            for (size_t index = 0; index < cameras.size(); ++index)
            {
                const int32_t nodeIndex = cameras[index].NodeIndex;
                if (nodeIndex >= 0 && nodeIndex < static_cast<int32_t>(nodes.size()))
                {
                    if (spawned[nodeIndex])
                        addCamera(scene, spawned[nodeIndex], cameras[index]);
                }
                else if (Entity camera = spawnSlot(nodes.size() + lights.size() + index))
                {
                    attach(camera, root);
                    addCamera(scene, camera, cameras[index]);
                }
            }

            // glTF node index -> entity, shared by the clips and every skin.
            std::vector<UUID> nodeTable(nodes.size(), UUID(0));
            for (size_t index = 0; index < nodes.size(); ++index)
            {
                if (spawned[index])
                    nodeTable[index] = spawned[index].GetUUID();
            }
            addAnimators(mesh, skeleton, spawned, nodeTable);

            for (const ModelNodeOverride& nodeOverride : instance.Overrides)
            {
                if (nodeOverride.NodeIndex >= spawned.size() || !spawned[nodeOverride.NodeIndex])
                    continue;
                Entity node = spawned[nodeOverride.NodeIndex];
                if (nodeOverride.Transform)
                    node.GetComponent<TransformComponent>() = *nodeOverride.Transform;
                if (nodeOverride.Name)
                    node.GetComponent<TagComponent>().Tag = *nodeOverride.Name;
                if (!nodeOverride.MaterialAssets.empty())
                {
                    auto& material = node.HasComponent<MaterialComponent>() ? node.GetComponent<MaterialComponent>() : node.AddComponent<MaterialComponent>();
                    material.MaterialAssets = nodeOverride.MaterialAssets;
                }
            }
            instance.Overrides.clear();

            // Entities the user attached to nodes kept the node as their parent (a node's UUID never changes): link them.
            std::unordered_map<UUID, Entity> nodeByID;
            for (Entity node : spawned)
            {
                if (node)
                    nodeByID.emplace(node.GetUUID(), node);
            }
            std::vector<std::pair<Entity, Entity>> reattached;
            for (auto handle : scene.GetAllEntitiesWith<RelationshipComponent>())
            {
                Entity entity(handle, &scene);
                if (entity.HasComponent<ModelNodeComponent>() && entity.GetComponent<ModelNodeComponent>().Instance == rootID)
                    continue;
                auto found = nodeByID.find(entity.GetComponent<RelationshipComponent>().Parent);
                if (found != nodeByID.end())
                    reattached.emplace_back(entity, found->second);
            }
            for (auto& [child, node] : reattached)
            {
                node.GetComponent<RelationshipComponent>().Children.push_back(child.GetUUID());
                child.MarkTransformDirty();
            }

            instance.Spawned = true;
            return true;
        }

        bool nearlyEqual(const glm::vec3& a, const glm::vec3& b)
        {
            return glm::all(glm::lessThanEqual(glm::abs(a - b), glm::vec3(1e-4f)));
        }
        bool nearlyEqual(const glm::dvec3& a, const glm::dvec3& b)
        {
            return glm::all(glm::lessThanEqual(glm::abs(a - b), glm::dvec3(1e-4)));
        }
    }

    std::vector<glm::mat4> ModelInstance::NodeWorldTransforms(const std::vector<MeshNodeData>& nodes)
    {
        const size_t count = nodes.size();
        std::vector<glm::mat4> world(count, glm::mat4(1.0f));
        std::vector<uint8_t> state(count, 0); // 0 not reached, 1 on the current chain, 2 done
        std::vector<size_t> chain;
        for (size_t start = 0; start < count; ++start)
        {
            // Walk up to a done node or a root, then compute downwards: parents before children, without recursion.
            chain.clear();
            size_t at = start;
            while (state[at] == 0)
            {
                state[at] = 1;
                chain.push_back(at);
                const int32_t parent = nodes[at].Parent;
                if (parent < 0 || parent >= static_cast<int32_t>(count) || state[static_cast<size_t>(parent)] == 1)
                    break; // a root (or a loop closing: that link is cut)
                at = static_cast<size_t>(parent);
            }
            for (size_t i = chain.size(); i-- > 0;)
            {
                const size_t index = chain[i];
                const MeshNodeData& node = nodes[index];
                const glm::mat4 local = Math::ToFloat(makeTransform(node.Translation, node.Rotation, node.Scale).GetTransform());
                const int32_t parent = node.Parent;
                const bool linked = parent >= 0 && parent < static_cast<int32_t>(count) && state[static_cast<size_t>(parent)] == 2;
                world[index] = linked ? world[static_cast<size_t>(parent)] * local : local;
                state[index] = 2;
            }
        }
        return world;
    }

    UUID ModelInstance::NodeUUID(UUID instance, uint32_t nodeIndex)
    {
        // SplitMix64 of the pair: spread over the whole range like the random UUIDs it lives next to.
        uint64_t value = static_cast<uint64_t>(instance) ^ ((static_cast<uint64_t>(nodeIndex) + 1) * 0x9E3779B97F4A7C15ull);
        value = (value ^ (value >> 30)) * 0xBF58476D1CE4E5B9ull;
        value = (value ^ (value >> 27)) * 0x94D049BB133111EBull;
        return UUID(value ^ (value >> 31));
    }

    void ModelInstance::SpawnPending(Scene& scene)
    {
        // Collected first: spawning creates entities.
        std::vector<entt::entity> pending;
        auto instances = scene.GetAllEntitiesWith<ModelInstanceComponent>();
        for (auto handle : instances)
        {
            if (!instances.get<ModelInstanceComponent>(handle).Spawned)
                pending.push_back(handle);
        }

        for (entt::entity handle : pending)
        {
            Entity root(handle, &scene);
            auto& instance = root.GetComponent<ModelInstanceComponent>();
            const AssetState state = AssetManager::RequestAsset(instance.Model);
            if (state == AssetState::Loading)
                continue;

            if (state != AssetState::Ready || !withModel(instance.Model, [&](const auto& mesh) { spawn(scene, root, mesh); }))
            {
                NOX_CORE_ERROR("Model instance '{}': model {} could not be loaded", root.GetName(), static_cast<uint64_t>(instance.Model));
                instance.Spawned = true; // nothing to spawn; a reload of the scene tries again
            }
        }
    }

    std::vector<ModelNodeOverride> ModelInstance::CollectOverrides(Scene& scene, Entity root)
    {
        const auto& instance = root.GetComponent<ModelInstanceComponent>();
        if (!instance.Spawned)
            return instance.Overrides;

        std::vector<ModelNodeOverride> overrides;
        const UUID rootID = root.GetUUID();
        withModel(instance.Model, [&](const auto& mesh)
        {
            const size_t slots = slotCount(mesh);
            for (auto handle : scene.GetAllEntitiesWith<ModelNodeComponent>())
            {
                Entity node(handle, &scene);
                const ModelNodeComponent& nodeComponent = node.GetComponent<ModelNodeComponent>();
                if (nodeComponent.Instance != rootID || nodeComponent.NodeIndex >= slots)
                    continue;

                const SlotDefaults defaults = slotDefaults(mesh, nodeComponent.NodeIndex);
                ModelNodeOverride nodeOverride;
                nodeOverride.NodeIndex = nodeComponent.NodeIndex;
                const TransformComponent& transform = node.GetComponent<TransformComponent>();
                if (!nearlyEqual(transform.Translation, defaults.Transform.Translation) ||
                    !nearlyEqual(transform.Rotation, defaults.Transform.Rotation) ||
                    !nearlyEqual(transform.Scale, defaults.Transform.Scale))
                {
                    nodeOverride.Transform = transform;
                }
                if (node.GetName() != defaults.Name)
                    nodeOverride.Name = node.GetName();
                if (node.HasComponent<MaterialComponent>())
                    nodeOverride.MaterialAssets = node.GetComponent<MaterialComponent>().MaterialAssets;

                if (nodeOverride.Transform || nodeOverride.Name || !nodeOverride.MaterialAssets.empty())
                    overrides.push_back(std::move(nodeOverride));
            }
        });

        std::sort(overrides.begin(), overrides.end(), [](const ModelNodeOverride& a, const ModelNodeOverride& b) { return a.NodeIndex < b.NodeIndex; });
        return overrides;
    }

    void ModelInstance::Respawn(Scene& scene, Entity root)
    {
        std::vector<ModelNodeOverride> overrides = CollectOverrides(scene, root);
        const UUID rootID = root.GetUUID();

        std::vector<Entity> nodes;
        std::unordered_set<UUID> nodeIDs;
        for (auto handle : scene.GetAllEntitiesWith<ModelNodeComponent>())
        {
            Entity node(handle, &scene);
            if (node.GetComponent<ModelNodeComponent>().Instance == rootID)
            {
                nodes.push_back(node);
                nodeIDs.insert(node.GetUUID());
            }
        }

        // Children the user attached stay: unlinked from their node (which keeps being their parent) so destroying the
        // node does not take them along; the spawn links them again.
        for (Entity node : nodes)
        {
            if (!node.HasComponent<RelationshipComponent>())
                continue;
            std::erase_if(node.GetComponent<RelationshipComponent>().Children, [&](UUID child) { return !nodeIDs.contains(child); });
        }
        // Top-level nodes only: destroying one takes its subtree.
        for (Entity node : nodes)
        {
            if (node && node.GetComponent<RelationshipComponent>().Parent == rootID)
                scene.DestroyEntity(node);
        }

        auto& instance = root.GetComponent<ModelInstanceComponent>();
        instance.RemovedNodes.clear();
        instance.Overrides = std::move(overrides);
        instance.Spawned = false;
    }

    Entity ModelInstance::SpawnLevel(Scene& scene, const LevelDescription& level)
    {
        Entity root = scene.CreateEntity(level.Name.empty() ? "Imported Scene" : level.Name);
        if (level.Scale > 0.0f && level.Scale != 1.0f)
            root.GetComponent<TransformComponent>().Scale = glm::vec3(level.Scale);

        // Every node first, then the parent links (a child may come before its parent in the file). Another glTF scene's nodes
        // (MeshNodeData::OutsideScene) are not placed.
        std::vector<Entity> entities(level.Nodes.size());
        for (size_t i = 0; i < level.Nodes.size(); ++i)
        {
            const MeshNodeData& node = level.Nodes[i];
            if (node.Parent == MeshNodeData::OutsideScene)
                continue;
            entities[i] = scene.CreateEntity(node.Name.empty() ? "Node " + std::to_string(i) : node.Name);
            entities[i].GetComponent<TransformComponent>() = makeTransform(node.Translation, node.Rotation, node.Scale);
        }
        // Their extras and physics, once every node is an entity (a joint's other end may come later in the file). Lengths the cook
        // did not scale (this path scales the root instead) are scaled here.
        NodeLinks links;
        links.NodeEntity = [&](int32_t other) { return other >= 0 && other < static_cast<int32_t>(entities.size()) ? entities[other] : Entity(); };
        links.LevelMesh = [&](int32_t mesh) { const auto found = level.MeshAssets.find(mesh); return found != level.MeshAssets.end() ? found->second : AssetHandle(0); };
        links.LengthScale = level.Scale > 0.0f ? level.Scale : 1.0f;
        for (size_t i = 0; i < level.Nodes.size(); ++i)
        {
            if (entities[i])
                addNodeData(entities[i], level.Nodes[i], links);
        }
        for (size_t i = 0; i < level.Nodes.size(); ++i)
        {
            if (!entities[i])
                continue;
            const int32_t parent = level.Nodes[i].Parent;
            const bool hasParent = parent >= 0 && parent < static_cast<int32_t>(entities.size()) && parent != static_cast<int32_t>(i);
            attach(entities[i], hasParent ? entities[parent] : root);
        }

        bool skeletalPlaced = false;
        for (size_t i = 0; i < level.Nodes.size(); ++i)
        {
            const MeshNodeData& node = level.Nodes[i];
            if (node.MeshIndex < 0 || node.SubmeshCount == 0)
                continue;

            if (node.Skinned)
            {
                // A per-mesh skeletal asset when the skinned meshes were imported separately; otherwise the whole-file
                // skeletal asset (it holds every skinned mesh, so it is placed once).
                auto perMesh = level.MeshAssets.find(node.MeshIndex);
                if (perMesh != level.MeshAssets.end())
                {
                    entities[i].AddComponent<ModelInstanceComponent>().Model = perMesh->second;
                }
                else if (level.SkeletalAsset != 0 && !skeletalPlaced)
                {
                    entities[i].AddComponent<ModelInstanceComponent>().Model = level.SkeletalAsset;
                    skeletalPlaced = true;
                }
                continue;
            }

            auto found = level.MeshAssets.find(node.MeshIndex);
            if (found == level.MeshAssets.end())
                continue;
            auto& meshComponent = entities[i].AddComponent<MeshComponent>();
            meshComponent.Mesh = found->second;
            meshComponent.SubmeshIndex = 0;
            meshComponent.SubmeshCount = UINT32_MAX;
            entities[i].AddComponent<MaterialComponent>();
        }

        // Node animations: clips that animate the same nodes are alternatives and share one animator (the first plays); every
        // other group gets its own, so a level's fans and doors all run at once.
        {
            std::vector<UUID> nodeTable(entities.size());
            for (size_t i = 0; i < entities.size(); ++i)
                nodeTable[i] = entities[i] ? entities[i].GetUUID() : UUID(0);

            std::vector<ClipTargets> clips;
            for (const ModelInstance::LevelDescription::Clip& clip : level.Clips)
            {
                ClipTargets targets{ clip.Handle, {} };
                for (const int32_t node : clip.Nodes)
                {
                    if (node >= 0 && node < static_cast<int32_t>(entities.size()) && entities[node])
                        targets.Nodes.push_back(node);
                }
                if (!targets.Nodes.empty())
                    clips.push_back(std::move(targets));
            }
            for (const size_t i : clipGroupLeaders(clips))
            {
                Entity owner = entities[clips[i].Nodes.front()];
                if (owner.HasComponent<AnimatorComponent>())
                    continue;
                auto& animator = owner.AddComponent<AnimatorComponent>();
                animator.Animation = clips[i].Handle;
                animator.NodeEntities = nodeTable;
            }
        }

        // Lights and cameras sit on their node; ones without a node get an entity under the root.
        for (size_t i = 0; i < level.Lights.size(); ++i)
        {
            const LightNodeData& light = level.Lights[i];
            Entity target;
            if (light.NodeIndex >= 0 && light.NodeIndex < static_cast<int32_t>(entities.size()))
            {
                target = entities[light.NodeIndex];
            }
            else
            {
                target = scene.CreateEntity(light.Name.empty() ? "Light " + std::to_string(i) : light.Name);
                target.GetComponent<TransformComponent>() = makeTransform(light.Translation, light.Rotation, light.Scale);
                attach(target, root);
            }
            addLight(target, light);
        }
        for (size_t i = 0; i < level.Cameras.size(); ++i)
        {
            const CameraNodeData& camera = level.Cameras[i];
            Entity target;
            if (camera.NodeIndex >= 0 && camera.NodeIndex < static_cast<int32_t>(entities.size()))
            {
                target = entities[camera.NodeIndex];
            }
            else
            {
                target = scene.CreateEntity(camera.Name.empty() ? "Camera " + std::to_string(i) : camera.Name);
                target.GetComponent<TransformComponent>() = makeTransform(camera.Translation, camera.Rotation, camera.Scale);
                attach(target, root);
            }
            addCamera(scene, target, camera);
        }

        return root;
    }
}
