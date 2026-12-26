// Reflection of the 2D components (Scene/Components2D.h): saving, the Inspector, MCP. Point lists and a tilemap's cells are not
// reflected fields; Scene/SceneSerializer2D.cpp saves them.
#include "ComponentReflection.h"
#include "ComponentReflection2D.h"

#include "NoxCore/Scene/Components.h"

namespace Nox
{
    void RegisterSprite2DEnums()
    {
        auto& reg = TypeRegistry::Get();
        reg.RegisterEnum("SpriteFilter", { { "ProjectDefault", "Project Default", 0 }, { "Nearest", "Nearest (pixels)", 1 }, { "Linear", "Linear (smooth)", 2 } });
        reg.RegisterEnum("SpriteDrawMode", { { "Simple", "Simple", 0 }, { "Sliced", "Sliced", 1 }, { "Tiled", "Tiled", 2 } });
        reg.RegisterEnum("SpriteBlend", { { "Alpha", "Alpha", 0 }, { "Additive", "Additive", 1 }, { "Multiply", "Multiply", 2 } });
        reg.RegisterEnum("TextHAlign", { { "Left", "Left", 0 }, { "Center", "Center", 1 }, { "Right", "Right", 2 } });
        reg.RegisterEnum("TextVAlign", { { "Baseline", "Baseline", 0 }, { "Top", "Top", 1 }, { "Middle", "Middle", 2 }, { "Bottom", "Bottom", 3 } });
        reg.RegisterEnum("Light2DKind", { { "Point", "Point", 0 }, { "Spot", "Spot", 1 }, { "Directional", "Directional", 2 } });
        reg.RegisterEnum("Light2DMode", { { "Add", "Add", 0 }, { "Subtract", "Subtract", 1 } });
        reg.RegisterEnum("Particles2DShape", { { "Point", "Point", 0 }, { "Circle", "Circle", 1 }, { "Ring", "Ring", 2 }, { "Box", "Box", 3 } });
        reg.RegisterEnum("CharacterMotion2D", { { "Grounded", "Grounded (platformer)", 0 }, { "Floating", "Floating (top-down)", 1 } });
        reg.RegisterEnum("Joint2DKind", { { "Pin", "Pin", 0 }, { "Distance", "Distance", 1 }, { "Slider", "Slider", 2 }, { "Weld", "Weld", 3 }, { "Wheel", "Wheel", 4 } });
    }

    void RegisterComponents2D()
    {
        auto& reg = TypeRegistry::Get();
        constexpr uint32_t kFlags = TypeFlags::Removable | TypeFlags::McpEditable;
        const EnumDesc* filter = reg.FindEnum("SpriteFilter");
        const EnumDesc* blend = reg.FindEnum("SpriteBlend");

        {
            using T = AnimatedSpriteComponent;
            ReflectComponent<T>("AnimatedSpriteComponent", "Animated Sprite", "2D").Flags(kFlags)
                .Field("Frames",      &T::Frames).DisplayName("Sprite Frames").AssetTypes({ AssetType::SpriteFrames })
                .Field("Animation",   &T::Animation)
                .Field("PlayOnStart", &T::PlayOnStart).DisplayName("Play On Start")
                .Field("SpeedScale",  &T::SpeedScale).DisplayName("Speed Scale").Speed(0.02f).Range(-16.0, 16.0);
        }
        {
            using T = Camera2DComponent;
            auto smooth = [](const T& c) { return c.Smoothing; };
            auto limit = [](const T& c) { return c.LimitEnabled; };
            auto snap = [](const T& c) { return c.PixelSnap; };
            ReflectComponent<T>("Camera2DComponent", "Camera 2D", "2D").Flags(kFlags)
                .Field("Enabled",        &T::Enabled)
                .Field("Target",         &T::Target).Tooltip("The entity the camera follows")
                .Field("Offset",         &T::Offset).Speed(0.5f)
                .Field("Zoom",           &T::Zoom).Speed(0.01f).Range(0.01, 100.0).Animatable()
                .Field("Smoothing",      &T::Smoothing).RebuildsInspector()
                .Field("SmoothingSpeed", &T::SmoothingSpeed).DisplayName("Smoothing Speed").Speed(0.05f).Range(0.01, 100.0).VisibleIf(smooth)
                .Field("DragMargin",     &T::DragMargin).DisplayName("Drag Margin").Speed(0.01f)
                .Field("LimitEnabled",   &T::LimitEnabled).DisplayName("Limits").RebuildsInspector()
                .Field("LimitMin",       &T::LimitMin).DisplayName("Limit Min").Speed(1.0f).VisibleIf(limit)
                .Field("LimitMax",       &T::LimitMax).DisplayName("Limit Max").Speed(1.0f).VisibleIf(limit)
                .Field("PixelSnap",      &T::PixelSnap).DisplayName("Pixel Snap").RebuildsInspector()
                .Field("PixelsPerUnit",  &T::PixelsPerUnit).DisplayName("Pixels Per Unit").Speed(0.1f).Range(0.001, 4096.0).VisibleIf(snap)
                .Field("ShakeAmplitude", &T::ShakeAmplitude).DisplayName("Shake Amplitude").Speed(0.1f).Min(0.0)
                .Field("ShakeFrequency", &T::ShakeFrequency).DisplayName("Shake Frequency (Hz)").Speed(0.1f).Range(0.1, 120.0)
                .Field("ShakeDecay",     &T::ShakeDecay).DisplayName("Shake Decay (1/s)").Speed(0.02f).Range(0.01, 100.0);
        }
        {
            using T = Parallax2DComponent;
            ReflectComponent<T>("Parallax2DComponent", "Parallax 2D", "2D").Flags(kFlags)
                .Field("ScrollScale",  &T::ScrollScale).DisplayName("Scroll Scale").Speed(0.01f)
                .Field("AutoScroll",   &T::AutoScroll).DisplayName("Auto Scroll (units/s)").Speed(0.5f)
                .Field("RepeatSize",   &T::RepeatSize).DisplayName("Repeat Size").Speed(1.0f)
                .Field("ScrollOffset", &T::ScrollOffset).DisplayName("Scroll Offset").Speed(0.5f).Animatable();
        }
        {
            using T = Light2DComponent;
            auto spot = [](const T& c) { return c.Type == T::Kind::Spot; };
            auto local = [](const T& c) { return c.Type != T::Kind::Directional; };
            auto shadows = [](const T& c) { return c.CastShadows; };
            ReflectComponent<T>("Light2DComponent", "Light 2D", "2D").Flags(kFlags)
                .Field("Enabled",          &T::Enabled).Animatable()
                .Field("Type",             &T::Type).Enum(reg.FindEnum("Light2DKind")).RebuildsInspector()
                .Field("Blend",            &T::Blend).Enum(reg.FindEnum("Light2DMode"))
                .Field("Color",            &T::Color, FieldKind::Color3).Animatable()
                .Field("Energy",           &T::Energy).Speed(0.02f).Range(0.0, 64.0).Animatable()
                .Field("Radius",           &T::Radius).Unit(FieldUnit::Length).Min(0.0).Animatable().VisibleIf(local)
                .Field("InnerRadius",      &T::InnerRadius).DisplayName("Inner Radius").Unit(FieldUnit::Length).Min(0.0).VisibleIf(local)
                .Field("Falloff",          &T::Falloff).Speed(0.02f).Range(0.1, 8.0).VisibleIf(local)
                .Field("SpotAngleDegrees", &T::SpotAngleDegrees).DisplayName("Spot Angle").Unit(FieldUnit::Degrees).Range(1.0, 360.0).VisibleIf(spot)
                .Field("LayerMask",        &T::LayerMask).DisplayName("Lit Layers").Hidden()
                .Field("CastShadows",      &T::CastShadows).DisplayName("Cast Shadows").RebuildsInspector()
                .Field("ShadowStrength",   &T::ShadowStrength).DisplayName("Shadow Strength").Range(0.0, 1.0).Slider().VisibleIf(shadows)
                .Field("ShadowSoftness",   &T::ShadowSoftness).DisplayName("Shadow Softness").Range(0.0, 1.0).Slider().VisibleIf(shadows);
        }
        {
            using T = LightOccluder2DComponent;
            ReflectComponent<T>("LightOccluder2DComponent", "Light Occluder 2D", "2D").Flags(kFlags)
                .Field("Closed", &T::Closed);
        }
        {
            using T = Environment2DComponent;
            auto lit = [](const T& c) { return c.Lighting; };
            auto background = [](const T& c) { return c.OverrideBackground; };
            ReflectComponent<T>("Environment2DComponent", "Environment 2D", "2D").Flags(kFlags)
                .Field("OverrideBackground", &T::OverrideBackground).DisplayName("Flat Background").RebuildsInspector()
                .Field("BackgroundColor",    &T::BackgroundColor, FieldKind::Color4).DisplayName("Background Color").Animatable().VisibleIf(background)
                .Field("Lighting",           &T::Lighting).DisplayName("2D Lighting").RebuildsInspector()
                .Field("AmbientColor",       &T::AmbientColor, FieldKind::Color3).DisplayName("Ambient Color").Animatable().VisibleIf(lit)
                .Field("AmbientEnergy",      &T::AmbientEnergy).DisplayName("Ambient Energy").Speed(0.01f).Range(0.0, 16.0).Animatable().VisibleIf(lit)
                .Field("Gravity",            &T::Gravity).DisplayName("Gravity (m/s2)").Speed(0.05f);
        }
        {
            using T = LineRenderer2DComponent;
            ReflectComponent<T>("LineRenderer2DComponent", "Line Renderer 2D", "2D").Flags(kFlags)
                .Field("Width",        &T::Width).Unit(FieldUnit::Length).Min(0.0).Animatable()
                .Field("EndWidth",     &T::EndWidth).DisplayName("End Width (-1: same)").Speed(0.1f).Min(-1.0)
                .Field("Color",        &T::Color, FieldKind::Color4).Animatable()
                .Field("EndColor",     &T::EndColor, FieldKind::Color4).DisplayName("End Color").Animatable()
                .Field("Closed",       &T::Closed)
                .Field("RoundJoints",  &T::RoundJoints).DisplayName("Round Joints")
                .Field("Texture",      &T::Texture).AssetTypes({ AssetType::Texture2D })
                .Field("Filter",       &T::Filter).Enum(filter)
                .Field("Blend",        &T::Blend).Enum(blend)
                .Field("Unlit",        &T::Unlit)
                .Field("SortingLayer", &T::SortingLayer).DisplayName("Sorting Layer").Range(-16.0, 15.0)
                .Field("OrderInLayer", &T::OrderInLayer).DisplayName("Order In Layer");
        }
        {
            using T = Particles2DComponent;
            auto shaped = [](const T& c) { return c.EmissionShape != T::Shape::Point; };
            ReflectComponent<T>("Particles2DComponent", "Particles 2D", "2D").Flags(kFlags)
                .Field("Emitting",           &T::Emitting)
                .Field("OneShot",            &T::OneShot).DisplayName("One Shot")
                .Field("Amount",             &T::Amount).Range(1.0, 4096.0)
                .Field("Lifetime",           &T::Lifetime).DisplayName("Lifetime (s)").Speed(0.02f).Range(0.01, 600.0)
                .Field("LifetimeRandomness", &T::LifetimeRandomness).DisplayName("Lifetime Randomness").Range(0.0, 1.0).Slider()
                .Field("Explosiveness",      &T::Explosiveness).Range(0.0, 1.0).Slider()
                .Field("SpeedScale",         &T::SpeedScale).DisplayName("Speed Scale").Speed(0.02f).Range(0.0, 64.0)
                .Field("Preprocess",         &T::Preprocess).DisplayName("Preprocess (s)").Speed(0.05f).Range(0.0, 60.0)
                .Field("LocalSpace",         &T::LocalSpace).DisplayName("Local Space")
                .Field("EmissionShape",      &T::EmissionShape).DisplayName("Emission Shape").Enum(reg.FindEnum("Particles2DShape")).RebuildsInspector()
                .Field("EmissionExtents",    &T::EmissionExtents).DisplayName("Emission Extents").Speed(0.2f).VisibleIf(shaped)
                .Field("DirectionDegrees",   &T::DirectionDegrees).DisplayName("Direction").Unit(FieldUnit::Degrees).Speed(1.0f)
                .Field("SpreadDegrees",      &T::SpreadDegrees).DisplayName("Spread").Unit(FieldUnit::Degrees).Range(0.0, 180.0)
                .Field("InitialSpeed",       &T::InitialSpeed).DisplayName("Speed Min / Max").Speed(0.5f)
                .Field("Gravity",            &T::Gravity).DisplayName("Gravity (units/s2)").Speed(0.5f)
                .Field("Damping",            &T::Damping).DisplayName("Damping (1/s)").Speed(0.02f).Min(0.0)
                .Field("AngleDegrees",       &T::AngleDegrees).DisplayName("Angle Min / Max").Speed(1.0f)
                .Field("AngularSpeed",       &T::AngularSpeed).DisplayName("Spin Min / Max (deg/s)").Speed(1.0f)
                .Field("StartSize",          &T::StartSize).DisplayName("Size Min / Max").Speed(0.1f)
                .Field("EndSizeScale",       &T::EndSizeScale).DisplayName("End Size Scale").Speed(0.02f).Min(0.0)
                .Field("StartColor",         &T::StartColor, FieldKind::Color4).DisplayName("Start Color")
                .Field("EndColor",           &T::EndColor, FieldKind::Color4).DisplayName("End Color")
                .Field("Texture",            &T::Texture).AssetTypes({ AssetType::Texture2D })
                .Field("HFrames",            &T::HFrames).DisplayName("Columns").Range(1.0, 256.0)
                .Field("VFrames",            &T::VFrames).DisplayName("Rows").Range(1.0, 256.0)
                .Field("AnimateFrames",      &T::AnimateFrames).DisplayName("Animate Frames")
                .Field("Filter",             &T::Filter).Enum(filter)
                .Field("Blend",              &T::Blend).Enum(blend)
                .Field("Unlit",              &T::Unlit)
                .Field("SortingLayer",       &T::SortingLayer).DisplayName("Sorting Layer").Range(-16.0, 15.0)
                .Field("OrderInLayer",       &T::OrderInLayer).DisplayName("Order In Layer");
        }
        {
            using T = TilemapComponent;
            ReflectComponent<T>("TilemapComponent", "Tilemap", "2D").Flags(kFlags)
                .Field("TileSet",        &T::TileSet).DisplayName("Tile Set").AssetTypes({ AssetType::TileSet })
                .Field("CellSize",       &T::CellSize).DisplayName("Cell Size (0: tile's)").Speed(0.5f)
                .Field("PixelsPerUnit",  &T::PixelsPerUnit).DisplayName("Pixels Per Unit").Speed(0.1f).Range(0.001, 4096.0)
                .Field("Color",          &T::Color, FieldKind::Color4).Animatable()
                .Field("Filter",         &T::Filter).Enum(filter)
                .Field("Unlit",          &T::Unlit)
                .Field("Collision",      &T::Collision)
                .Field("CollisionLayer", &T::CollisionLayer).DisplayName("Collision Layer")
                .Field("CollisionMask",  &T::CollisionMask).DisplayName("Collision Mask")
                .Field("YSort",          &T::YSort).DisplayName("Sort By Y")
                .Field("SortingLayer",   &T::SortingLayer).DisplayName("Sorting Layer").Range(-16.0, 15.0)
                .Field("OrderInLayer",   &T::OrderInLayer).DisplayName("Order In Layer");
        }
        {
            using T = CapsuleCollider2DComponent;
            ReflectComponent<T>("CapsuleCollider2DComponent", "Capsule Collider 2D", "Physics 2D").Flags(kFlags)
                .Field("Offset",      &T::Offset).Speed(0.05f)
                .Field("Radius",      &T::Radius).Unit(FieldUnit::Length).Min(0.0)
                .Field("Height",      &T::Height).Unit(FieldUnit::Length).Min(0.0)
                .Field("Horizontal",  &T::Horizontal)
                .Field("Density",     &T::Density).Speed(0.05f).Range(0.0, 100.0)
                .Field("Friction",    &T::Friction).Range(0.0, 1.0).Slider()
                .Field("Restitution", &T::Restitution).Range(0.0, 1.0).Slider()
                .Field("IsSensor",    &T::IsSensor).DisplayName("Trigger");
        }
        {
            using T = PolygonCollider2DComponent;
            ReflectComponent<T>("PolygonCollider2DComponent", "Polygon Collider 2D", "Physics 2D").Flags(kFlags)
                .Field("Chain",       &T::Chain).DisplayName("Open Chain")
                .Field("Density",     &T::Density).Speed(0.05f).Range(0.0, 100.0)
                .Field("Friction",    &T::Friction).Range(0.0, 1.0).Slider()
                .Field("Restitution", &T::Restitution).Range(0.0, 1.0).Slider()
                .Field("IsSensor",    &T::IsSensor).DisplayName("Trigger")
                .Field("OneWay",      &T::OneWay).DisplayName("One Way");
        }
        {
            using T = CharacterBody2DComponent;
            auto grounded = [](const T& c) { return c.Mode == T::Motion::Grounded; };
            auto pushes = [](const T& c) { return c.PushBodies; };
            ReflectComponent<T>("CharacterBody2DComponent", "Character Body 2D", "Physics 2D").Flags(kFlags)
                .Field("Mode",            &T::Mode).DisplayName("Motion").Enum(reg.FindEnum("CharacterMotion2D")).RebuildsInspector()
                .Field("MaxSlopeDegrees", &T::MaxSlopeDegrees).DisplayName("Max Slope").Unit(FieldUnit::Degrees).Range(0.0, 89.0).VisibleIf(grounded)
                .Field("SnapDistance",    &T::SnapDistance).DisplayName("Floor Snap").Unit(FieldUnit::Length).Min(0.0).VisibleIf(grounded)
                .Field("MaxSlides",       &T::MaxSlides).DisplayName("Max Slides").Range(1.0, 16.0)
                .Field("Layer",           &T::Layer)
                .Field("Mask",            &T::Mask)
                .Field("PushBodies",      &T::PushBodies).DisplayName("Push Bodies").RebuildsInspector()
                .Field("PushForce",       &T::PushForce).DisplayName("Push Force (N)").Speed(0.5f).Min(0.0).VisibleIf(pushes)
                .Field("OnFloor",         &T::OnFloor).DisplayName("On Floor").Transient().ReadOnly();
        }
        {
            using T = Joint2DComponent;
            auto ownAnchor = [](const T& c) { return !c.AutoConnectedAnchor || (c.Type == T::Kind::Distance && c.ConnectedBody == 0); };
            auto axis = [](const T& c) { return c.Type == T::Kind::Slider || c.Type == T::Kind::Wheel; };
            auto limits = [](const T& c) { return c.EnableLimit; };
            auto motor = [](const T& c) { return c.EnableMotor; };
            auto spring = [](const T& c) { return c.EnableSpring; };
            ReflectComponent<T>("Joint2DComponent", "Joint 2D", "Physics 2D").Flags(kFlags)
                .Field("Type",             &T::Type).Enum(reg.FindEnum("Joint2DKind")).RebuildsInspector()
                .Field("ConnectedBody",    &T::ConnectedBody).DisplayName("Connected Body")
                .Field("Anchor",           &T::Anchor).Speed(0.05f)
                .Field("AutoConnectedAnchor", &T::AutoConnectedAnchor).DisplayName("Auto Connected Anchor").RebuildsInspector()
                .Field("ConnectedAnchor",  &T::ConnectedAnchor).DisplayName("Connected Anchor").Speed(0.05f).VisibleIf(ownAnchor)
                .Field("Axis",             &T::Axis).Speed(0.01f).VisibleIf(axis)
                .Field("EnableLimit",      &T::EnableLimit).DisplayName("Limit").RebuildsInspector()
                .Field("Limit",            &T::Limit).DisplayName("Limit Min / Max").Speed(0.1f).VisibleIf(limits)
                .Field("EnableMotor",      &T::EnableMotor).DisplayName("Motor").RebuildsInspector()
                .Field("MotorSpeed",       &T::MotorSpeed).DisplayName("Motor Speed").Speed(0.5f).VisibleIf(motor)
                .Field("MaxMotorForce",    &T::MaxMotorForce).DisplayName("Max Motor Force").Speed(0.5f).Min(0.0).VisibleIf(motor)
                .Field("EnableSpring",     &T::EnableSpring).DisplayName("Spring").RebuildsInspector()
                .Field("SpringHertz",      &T::SpringHertz).DisplayName("Spring Frequency (Hz)").Speed(0.05f).Min(0.0).VisibleIf(spring)
                .Field("SpringDamping",    &T::SpringDamping).DisplayName("Spring Damping").Speed(0.01f).Min(0.0).VisibleIf(spring)
                .Field("CollideConnected", &T::CollideConnected).DisplayName("Collide Connected");
        }
    }
}
