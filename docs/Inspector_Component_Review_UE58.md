# Inspector component review against Unreal Engine 5.8

The reference column gives an installed Unreal header and a symbol to inspect. Paths are relative to the UE 5.8 Engine directory. Nox fields are examples from ComponentReflection.cpp. Custom controls can expose additional properties. Follow-ups are scoped comparisons and proposals, not claims that the engine lacks the underlying capability.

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
| Post Process Volume | Enabled, Unbound, HalfExtents | `Source/Runtime/Engine/Classes/Engine/PostProcessVolume.h#43` · `BlendWeight` | Check weighted priority and blend radius across overlapping volumes. |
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
| Camera | Primary, FixedAspectRatio, AutoExposure | `Source/Runtime/Engine/Classes/Camera/CameraComponent.h#51` · `FirstPersonFieldOfView` | Evaluate separate first-person projection. |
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
