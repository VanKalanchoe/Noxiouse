# Inspector component review against Unreal Engine 5.8

The reference column gives an installed Unreal header and a symbol to inspect. Paths are relative to the UE 5.8 Engine directory. Nox fields are examples from ComponentReflection.cpp and ComponentReflection2D.cpp. Custom controls can expose additional properties. Follow-ups are scoped comparisons and proposals, not claims that the engine lacks the underlying capability.

| Nox component | Example fields | Unreal reference | Follow-up |
|---|---|---|---|
| Irradiance Volume | Extents, ProbeSpacing, Intensity | `Source/Runtime/Engine/Classes/Lightmass/VolumetricLightmapDensityVolume.h#25` · `AllowedMipLevelRange` | Evaluate adaptive density after multiple volumes. Keep runtime grid updates independent of Lightmass. |
| Sprite Renderer | Color, TextureHandle, TilingFactor | `Plugins/2D/Paper2D/Source/Paper2D/Classes/PaperSpriteComponent.h#36` · `SourceSprite` | Add sprite-region selection with pivot and atlas preview. |
| Circle Renderer | Color, Thickness, Fade | `Source/Runtime/Engine/Classes/Components/ShapeComponent.h#44` · `ShapeColor` | No direct procedural circle equivalent. Keep thickness and fade with the shared color swatch. |
| Trail Renderer | Emitting, Lifetime, MinVertexDistance | `Plugins/FX/Niagara/Source/Niagara/Public/NiagaraRibbonRendererProperties.h#107` · `DistributionMode` | Add ribbon UV distribution and per-end texture controls. |
| Beam Renderer | Enabled, TargetOffset, TargetEntity | `Plugins/FX/Niagara/Source/Niagara/Public/NiagaraRibbonRendererProperties.h#136` · `LeadingEdgeMode` | Evaluate beam UV anchoring when endpoints move. |
| Projected Decal | Enabled, Size, Color | `Source/Runtime/Engine/Classes/Components/DecalComponent.h#42` · `FadeScreenSize` | Add screen-size fade and sort order. |
| Screen-Space Distortion | Enabled, Mode, Radius | `Source/Runtime/Engine/Classes/Components/PostProcessComponent.h#40` · `BlendRadius` | Compare weighted overlaps for local distortion with post-process blending. |
| Heterogeneous Volume | Enabled, Volume, Playing | `Source/Runtime/Engine/Classes/Components/HeterogeneousVolumeComponent.h#34` · `FrameRate` | Add sequence playback controls for animated volume data. |
| Local Fog Volume | Enabled, Shape, Extents | `Source/Runtime/Engine/Classes/Components/LocalFogVolumeComponent.h#29` · `HeightFogFalloff` | Evaluate separate radial and height extinction. |
| Voxel World | Enabled, VoxelSize, Seed | `Source/Runtime/Landscape/Classes/LandscapeProxy.h#36` · `LayerInfoObj` | Terrain analogy only. Evaluate named surface layers for voxel terrain. |
| Text Renderer | TextString, Font, Color | `Source/Runtime/Engine/Classes/Components/TextRenderComponent.h#54` · `TextMaterial` | Evaluate a text material override and alignment controls. |
| Post Process Volume | Enabled, Unbound, HalfExtents | `Source/Runtime/Engine/Classes/Engine/PostProcessVolume.h#43` · `BlendWeight` | Weight and priority are present. Soft edges remain in M2. |
| Rigidbody 3D | BodyType, MotionQuality, Mass | `Source/Runtime/Engine/Classes/PhysicsEngine/BodyInstance.h#364` · `PositionSolverIterationCount` | Evaluate per-body solver iteration overrides with the physics backend. |
| Box Collider 3D | HalfExtents, Offset, Friction | `Source/Runtime/Engine/Classes/Components/BoxComponent.h#25` · `BoxExtent` | Keep half extents. Evaluate fitting the box to a mesh in local space. |
| Sphere Collider 3D | Radius, Offset, Friction | `Source/Runtime/Engine/Classes/Components/SphereComponent.h#24` · `SphereRadius` | Check nonuniform scale and preview the effective radius. |
| Capsule Collider 3D | HalfHeight, Radius, BottomRadius | `Source/Runtime/Engine/Classes/Components/CapsuleComponent.h#26` · `CapsuleHalfHeight` | Validate the height convention against the rendered collider. |
| Cylinder Collider 3D | HalfHeight, Radius, BottomRadius | `Source/Runtime/Engine/Classes/PhysicsEngine/BodySetup.h#159` · `AggGeom` | No dedicated cylinder counterpart. Evaluate compound shape preview. |
| Plane Collider 3D | HalfSize, Offset, Friction | `Source/Runtime/Engine/Classes/PhysicsEngine/BodySetup.h#187` · `bDoubleSidedGeometry` | Check back-face collision behavior for zero thickness surfaces. |
| Mesh Collider 3D | Mesh, Convex, SubmeshIndex | `Source/Runtime/Engine/Classes/Components/StaticMeshComponent.h#14` · `StaticMesh` | Evaluate collision source preview and complex collision selection. |
| Character Controller 3D | Radius, Height, StepHeight | `Source/Runtime/Engine/Classes/GameFramework/CharacterMovementComponent.h#164` · `JumpZVelocity` | Evaluate a jump velocity property alongside air control. |
| Rigidbody 2D | BodyType, FixedRotation | `Source/Runtime/Engine/Classes/PhysicsEngine/BodyInstance.h#273` · `ResponseToChannels` | 3D analogy only. Evaluate reusable Box2D collision presets. |
| Box Collider 2D | Offset, Size, Density | `Source/Runtime/Engine/Classes/Components/BoxComponent.h#25` · `BoxExtent` | 3D analogy only. Validate editor size against Box2D half extents. |
| Circle Collider 2D | Offset, Radius, Density | `Source/Runtime/Engine/Classes/Components/SphereComponent.h#24` · `SphereRadius` | 3D analogy only. Preview the actual scaled Box2D radius. |
| Bone Socket | Socket, Bone, Offset | `Source/Runtime/Engine/Classes/Engine/SkeletalMeshSocket.h#28` · `BoneName` | Add bone lookup and missing-bone validation. |
| Timeline Player | Timeline, PlayOnStart, Speed | `Source/Runtime/LevelSequence/Public/LevelSequencePlayer.h#47` · `CurrentShotName` | Add current shot and playback time readouts. |
| Audio Listener | Listening | `Source/Runtime/Engine/Classes/GameFramework/PlayerController.h#21` · `PlayerCameraManager` | Evaluate listener placement relative to the camera. |
| Audio Volume | HalfExtents, Priority, ReverbBus | `Source/Runtime/Engine/Classes/Sound/AudioVolume.h#43` · `SubmixSends` | Evaluate multiple submix sends with crossfade. |
| Impact Sound | Sound, Volume, MinSpeed | `Source/Runtime/Engine/Classes/Components/AudioComponent.h#189` · `InstanceParameters` | Evaluate surface-dependent impact parameters. |
| Acoustic Probe Volume | HalfExtents, Settings, BakedData | `Source/Runtime/Engine/Classes/Lightmass/VolumetricLightmapDensityVolume.h#25` · `AllowedMipLevelRange` | Spatial analogy only. Evaluate acoustic bake density and coverage diagnostics. |
| World Partition | Mode | `Source/Runtime/Engine/Public/WorldPartition/WorldPartition.h#72` · `ServerStreamingMode` | Review server-side streaming policy separately from per-root loading. |
| World Streaming Source | Enabled, TargetState, LoadingRangeScale | `Source/Runtime/Engine/Classes/Components/WorldPartitionStreamingSourceComponent.h#55` · `TargetGrids` | Add target-grid filtering for streaming sources. |
| Network Identity | ReplicateTransform, ReplicateAnimation, AlwaysRelevant | `Source/Runtime/Engine/Classes/GameFramework/Actor.h#335` · `bReplicateMovement` | Compare movement replication with physics ownership and relevancy. |
| Camera | Primary, FixedAspectRatio, AutoExposure | `Source/Runtime/Engine/Classes/Camera/CameraComponent.h#51` · `FirstPersonFieldOfView` | First Person FOV and First Person Scale are available. Check the interaction with mesh flags. |
| Particle Emitter | GpuSimulated, Emitting, Looping | `Plugins/FX/Niagara/Source/Niagara/Public/NiagaraComponent.h#103` · `RandomSeedOffset` | Expose deterministic emitter seed offsets where supported. |
| VFX System | Vfx, Playing, Looping | `Plugins/FX/Niagara/Source/Niagara/Public/NiagaraComponent.h#113` · `TemplateParameterOverrides` | Evaluate typed per-instance parameter overrides. |
| UI Document | Document, RenderSpace, Visible | `Source/Runtime/UMG/Public/Components/WidgetComponent.h#230` · `bManuallyRedraw` | Evaluate manual redraw and redraw intervals for world UI. |
| Animator | Animation, Skeleton, Playing | `Source/Runtime/Engine/Classes/Components/SkeletalMeshComponent.h#388` · `AnimClass` | Validate graph and skeleton compatibility before assignment. |
| Audio Source | Sound, Volume, Pitch | `Source/Runtime/Engine/Classes/Components/AudioComponent.h#180` · `DefaultParameters` | Evaluate typed sound parameter defaults. |
| Script | Custom data | `Source/Runtime/Engine/Classes/Components/ActorComponent.h#177` · `PrimaryComponentTick` | Evaluate script tick scheduling and prerequisites. |
| Physics Joint 3D | ConnectedEntity, EnableCollision | `Source/Runtime/Engine/Classes/PhysicsEngine/PhysicsConstraintComponent.h#49` · `ComponentName2` | Design connected body selection, six motion limits and optional drives. |
| Collision Filter 3D | Custom data | `Source/Runtime/Engine/Classes/PhysicsEngine/BodyInstance.h#273` · `ResponseToChannels` | Design membership and allow or deny lists with conflict checks. |
| Level Streaming Volume | HalfExtents, UnloadDelay | `Source/Runtime/Engine/Classes/Engine/LevelStreamingVolume.h#35` · `StreamingLevelNames` | Design multiple level references with missing asset recovery and unload delay. |
| Metadata | Custom data | `Source/Runtime/Engine/Classes/GameFramework/Actor.h#1344` · `Tags` | Compare tag filtering with key-value metadata. |
| Spline | Dimension, UpMode, ClosedLoop | `Source/Runtime/Engine/Classes/Components/SplineComponent.h#168` · `ArriveTangent` | Evaluate separate incoming and outgoing tangent controls. |
| Spline Graph | Dimension, SpatialCellSize, DefaultMaxTurnAngleDegrees | `Source/Runtime/Engine/Classes/Components/SplineComponent.h#66` · `InputKey` | No direct junction graph counterpart. Validate links at junctions. |
| Spline Edge Ref | GraphEntity, EdgeIndex, EdgeGeneration | `Source/Runtime/Engine/Classes/Components/SplineComponent.h#66` · `InputKey` | Keep stable edge generations and surface broken graph references. |
| Spline Follower | SplineEntity, Distance, Speed | `Source/Runtime/Engine/Classes/Components/SplineComponent.h#66` · `InputKey` | Evaluate distance and key-based sampling modes. |
| Spline Mesh | SplineEntity, Profile, SourceMesh | `Source/Runtime/Engine/Classes/Components/SplineMeshComponent.h#62` · `StartRoll` | Compare independent start and end roll controls. |
| Spline Instancer | SplineEntity, Mesh, Material | `Source/Runtime/Engine/Classes/Components/InstancedStaticMeshComponent.h#168` · `PerInstanceSMData` | Evaluate selected-instance transform inspection. |
| Spline Collider 2D | SplineEntity, MaxError, MaxSegmentLength | `Source/Runtime/Engine/Classes/Components/SplineComponent.h#171` · `LeaveTangent` | Geometry analogy only. Show collision tessellation error in the viewport. |
| NavMesh Bounds | SpaceMode, HalfExtents, AgentRadiusMeters | `Source/Runtime/NavigationSystem/Public/NavMesh/NavMeshBoundsVolume.h#22` · `SupportedAgents` | Evaluate supported-agent filtering per bounds volume. |
| NavMesh Modifier | HalfExtents, AreaId, IncludeIn2D | `Source/Runtime/NavigationSystem/Public/NavModifierComponent.h#24` · `AreaClassToReplace` | Evaluate conditional area replacement and resolution. |
| NavMesh Link | StartOffset, EndOffset, RadiusMeters | `Source/Runtime/AIModule/Classes/Navigation/NavLinkProxy.h#27` · `SmartLinkComp` | Evaluate smart traversal events and runtime link enablement. |
| NavMesh Obstacle | Shape, HalfExtents, Radius | `Source/Runtime/NavigationSystem/Public/NavModifierComponent.h#30` · `FailsafeExtent` | Evaluate fallback extents when obstacle geometry is missing. |
| NavMesh Agent | ProfileIndex, RadiusMeters, HeightMeters | `Source/Runtime/AIModule/Classes/AIController.h#116` · `bAllowStrafe` | Evaluate facing and strafe behavior during path following. |

## Additional registrations and previously approved cards

This section uses the UE 5.8 header inventory from the earlier source review. It names the closest system for comparison. These follow-ups are proposals. In particular, Unreal 3D physics and lights do not establish feature requirements for Box2D or Nox 2D lighting. See [Epic Water](https://dev.epicgames.com/documentation/unreal-engine/water-body-actors-in-unreal-engine?lang=en-US) and [Epic 2D](https://dev.epicgames.com/documentation/unreal-engine/2d-in-unreal-engine?lang=en-US).

| Nox component | Example fields | Unreal reference | Follow-up |
|---|---|---|---|
| Directional Light | Color, Intensity, UseTemperature | `Source/Runtime/Engine/Classes/Components/DirectionalLightComponent.h` | Review angular softness against the shadow method in use. |
| Point Light | Color, Intensity, UseTemperature | `Source/Runtime/Engine/Classes/Components/PointLightComponent.h` | Compare physical intensity units and inverse-square falloff. |
| Spot Light | Color, Intensity, UseTemperature | `Source/Runtime/Engine/Classes/Components/SpotLightComponent.h` | Check cone angle coupling and the viewport preview. |
| Rect Light | Color, Intensity, UseTemperature | `Source/Runtime/Engine/Classes/Components/RectLightComponent.h` | Evaluate barn doors and source textures. |
| Disc Light | Color, Intensity, UseTemperature | `Source/Runtime/Engine/Classes/Components/RectLightComponent.h` | Area light analogy only. Retain disc radius and emitter shape. |
| Reflection Probe | Extents, BlendDistance, Intensity | `Source/Runtime/Engine/Classes/Components/ReflectionCaptureComponent.h` | Compare capture offset and supplied cube rotation. Keep the Nox HDR panorama input. |
| Environment Light | Enabled, RadianceScale, Source | `Source/Runtime/Engine/Classes/Components/SkyLightComponent.h` | Sky capture analogy only. Nox combines procedural sky, clouds and fog here. |
| Water | Enabled, Size, Depth | `Plugins/Experimental/Water/Source/Runtime/Public/WaterBodyComponent.h` | Compare shoreline depth and flow controls with Epic Water. Keep the existing planar size controls. |
| Transform | Translation, Rotation, Scale | `Source/Runtime/Engine/Classes/Components/SceneComponent.h` | Keep inline XYZ and per-axis reset. Evaluate local and world space switching. |
| Mesh | MeshHandle, SubmeshIndex, SubmeshCount | `Source/Runtime/Engine/Classes/Components/StaticMeshComponent.h` | First Person is present. Compare per-instance LOD overrides. |
| Material | Custom assignments | `Source/Runtime/Engine/Classes/Components/MeshComponent.h` | Keep assignment separate from editing. Review named section overrides. |
| Animated Sprite | Frames, Animation, PlayOnStart | `Plugins/2D/Paper2D/Source/Paper2D/Classes/PaperFlipbookComponent.h` | Compare clip selection and playback with Paper 2D flipbooks. |
| Camera 2D | Enabled, Target, Offset | `Source/Runtime/Engine/Classes/Camera/CameraComponent.h` | Orthographic analogy. Compare zoom limits and follow damping. |
| Parallax 2D | ScrollScale, AutoScroll, RepeatSize | `Plugins/2D/Paper2D/Source/Paper2D/Classes/PaperSpriteComponent.h` | No direct equivalent. Preserve per-layer repeat and scroll behavior. |
| Light 2D | Enabled, Type, Blend | `Source/Runtime/Engine/Classes/Components/PointLightComponent.h` | Lighting analogy only. Preserve Nox blend modes and energy. |
| Light Occluder 2D | Closed | `Source/Runtime/Engine/Classes/Components/LightComponent.h` | Shadow analogy only. Review invalid or open occluder outlines. |
| Environment 2D | OverrideBackground, BackgroundColor, Lighting | `Source/Runtime/Engine/Classes/Components/SkyLightComponent.h` | Ambient light analogy only. Keep the per-scene background override. |
| Line Renderer 2D | Width, EndWidth, Color | `Source/Runtime/Engine/Classes/Components/SplineComponent.h` | Path analogy only. Evaluate cap and join styles. |
| Particles 2D | Emitting, OneShot, Amount | `Plugins/FX/Niagara/Source/Niagara/Public/NiagaraComponent.h` | Compare per-instance overrides and deterministic replay. |
| Tilemap | TileSet, CellSize, PixelsPerUnit | `Plugins/2D/Paper2D/Source/Paper2D/Classes/PaperTileMapComponent.h` | Compare layer visibility and collision preview with Paper 2D. |
| Capsule Collider 2D | Offset, Radius, Height | `Source/Runtime/Engine/Classes/Components/CapsuleComponent.h` | 3D shape analogy. Validate radius against total height on both orientations. |
| Polygon Collider 2D | Chain, Density, Friction | `Source/Runtime/Engine/Classes/PhysicsEngine/BodySetup.h` | Geometry analogy only. Check winding and self-intersection warnings. |
| Character Body 2D | Mode, MaxSlopeDegrees, SnapDistance | `Source/Runtime/Engine/Classes/GameFramework/CharacterMovementComponent.h` | Compare slope and step handling while retaining Box2D slide controls. |
| Joint 2D | Type, ConnectedBody, Anchor | `Source/Runtime/Engine/Classes/PhysicsEngine/PhysicsConstraintComponent.h` | Compare limit and motor controls for each joint type. |

## Godot cross-checks

- [AnimatedSprite2D](https://docs.godotengine.org/en/stable/classes/class_animatedsprite2d.html) groups animation, frames and playback speed. Nox already exposes Frames, Animation and Speed Scale. Keep the existing clip picker.
- [Generic6DOFJoint3D](https://docs.godotengine.org/en/stable/classes/class_generic6dofjoint3d.html) separates linear and angular limits by axis. Use those groups for the pending joint editor. Nox stores angular limits in radians. Show degrees when editing them.
- [Epic linear limits](https://dev.epicgames.com/documentation/unreal-engine/BlueprintAPI/Physics/Constraints/SetLinearLimits?lang=en-US) distinguish locked, limited and free motion. Keep separate Nox minima and maxima so asymmetric limits survive an edit.
