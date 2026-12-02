#include "Timeline.h"
#include "NoxCore/Reflection/ComponentReflection.h"
#include "NoxCore/Renderer/DataTypes.h"

#include <algorithm>

namespace Nox::TimelineEvaluation
{
    const char* GetPropertyName(TimelineProperty property)
    {
        switch (property)
        {
        case TimelineProperty::Translation: return "Translation";
        case TimelineProperty::Rotation: return "Rotation";
        case TimelineProperty::Scale: return "Scale";
        case TimelineProperty::LightColor: return "Light Color";
        case TimelineProperty::LightIntensity: return "Light Intensity";
        case TimelineProperty::CameraFOV: return "Camera FOV";
        case TimelineProperty::Event: return "Event";
        case TimelineProperty::CameraCut: return "Camera Cut";
        case TimelineProperty::MorphWeight: return "Morph Weight";
        case TimelineProperty::SubTimeline: return "Sub-Timeline";
        case TimelineProperty::MaterialParameter: return "Material Parameter";
        case TimelineProperty::Audio: return "Audio";
        case TimelineProperty::ComponentProperty: return "Component Property";
        default: return "Unknown";
        }
    }

    int GetComponentCount(TimelineProperty property)
    {
        switch (property)
        {
        case TimelineProperty::Translation:
        case TimelineProperty::Rotation:
        case TimelineProperty::Scale:
        case TimelineProperty::LightColor: return 3;
        case TimelineProperty::LightIntensity:
        case TimelineProperty::CameraFOV:
        case TimelineProperty::MorphWeight: return 1;
        default: return 0;
        }
    }

    int GetComponentCount(const TimelineTrack& track)
    {
        if (track.Property == TimelineProperty::MaterialParameter)
        {
            const MaterialParameter parameter = MaterialParameters::FromName(track.Parameter);
            return parameter == MaterialParameter::Count ? 0 : MaterialParameters::ComponentCount(parameter);
        }
        if (track.Property == TimelineProperty::ComponentProperty)
        {
            const TypeDesc* type = nullptr;
            const FieldDesc* field = nullptr;
            return ResolveComponentProperty(track.Parameter, type, field) ? GetFieldComponentCount(*field) : 0;
        }
        return GetComponentCount(track.Property);
    }

    glm::vec4 Evaluate(const TimelineTrack& track, float time)
    {
        const std::vector<TimelineKey>& keys = track.Keys;
        if (keys.empty())
            return glm::vec4(0.0f);
        if (keys.size() == 1 || time <= keys.front().Time)
            return keys.front().Value;
        if (time >= keys.back().Time)
            return keys.back().Value;

        // The segment [keys[next - 1], keys[next]] the time is in.
        const auto upper = std::upper_bound(keys.begin(), keys.end(), time, [](float t, const TimelineKey& key) { return t < key.Time; });
        const size_t next = static_cast<size_t>(upper - keys.begin());
        const TimelineKey& a = keys[next - 1];
        const TimelineKey& b = keys[next];
        const float span = b.Time - a.Time;
        if (span <= 1e-6f || a.Interpolation == TimelineInterpolation::Constant)
            return a.Value;
        const float t = (time - a.Time) / span;
        if (a.Interpolation == TimelineInterpolation::Linear)
            return glm::mix(a.Value, b.Value, t);

        // Cubic Hermite: each key's tangent the slope between its neighbours (Catmull-Rom on uneven spacing), flat at the ends.
        auto tangent = [&](size_t index) -> glm::vec4
        {
            if (index == 0 || index + 1 >= keys.size())
                return glm::vec4(0.0f);
            const float width = keys[index + 1].Time - keys[index - 1].Time;
            return width > 1e-6f ? (keys[index + 1].Value - keys[index - 1].Value) / width : glm::vec4(0.0f);
        };
        const glm::vec4 m0 = tangent(next - 1) * span;
        const glm::vec4 m1 = tangent(next) * span;
        const float t2 = t * t, t3 = t2 * t;
        return (2.0f * t3 - 3.0f * t2 + 1.0f) * a.Value + (t3 - 2.0f * t2 + t) * m0 + (-2.0f * t3 + 3.0f * t2) * b.Value + (t3 - t2) * m1;
    }

    void CollectEvents(const TimelineTrack& track, float from, float to, bool wrapped, std::vector<std::string>& out)
    {
        if (track.Property != TimelineProperty::Event || track.Muted)
            return;
        // Forward: (from, to], or (from, end] + [start, to] across the end; backward the mirror image.
        const bool forward = wrapped ? to < from : to >= from;
        for (const TimelineKey& key : track.Keys)
        {
            if (key.Event.empty())
                continue;
            bool crossed;
            if (forward)
                crossed = wrapped ? (key.Time > from || key.Time <= to) : (key.Time > from && key.Time <= to);
            else
                crossed = wrapped ? (key.Time < from || key.Time >= to) : (key.Time < from && key.Time >= to);
            if (crossed)
                out.push_back(key.Event);
        }
    }

    const std::string* CameraCutAt(const TimelineTrack& track, float time)
    {
        if (track.Property != TimelineProperty::CameraCut || track.Keys.empty())
            return nullptr;
        const TimelineKey* current = &track.Keys.front();
        for (const TimelineKey& key : track.Keys)
        {
            if (key.Time > time)
                break;
            current = &key;
        }
        return &current->Event;
    }

    bool HasNamedKeys(TimelineProperty property)
    {
        return property == TimelineProperty::Event || property == TimelineProperty::CameraCut || property == TimelineProperty::SubTimeline ||
               property == TimelineProperty::Audio;
    }

    bool AudioSectionAt(const TimelineTrack& track, float time, float (*soundLength)(AssetHandle), int& outSection, float& outSoundTime)
    {
        if (track.Property != TimelineProperty::Audio)
            return false;
        // The last section that started at or before `time`, while it lasts: its Length, else what is left of its sound after the
        // start offset (an endless sound -- an audio graph -- until the next section).
        int found = -1;
        for (int k = 0; k < static_cast<int>(track.Keys.size()) && track.Keys[k].Time <= time; ++k)
            found = k;
        if (found < 0 || track.Keys[found].Asset == 0)
            return false;
        const TimelineKey& key = track.Keys[found];
        const float offset = std::max(key.Value.y, 0.0f);
        float length = key.Value.x;
        if (length <= 0.0f)
        {
            const float sound = soundLength ? soundLength(key.Asset) : 0.0f;
            length = sound > 0.0f ? std::max(sound - offset, 0.0f) : 1e30f;
        }
        const float local = time - key.Time;
        if (local >= length)
            return false;
        outSection = found;
        outSoundTime = offset + local;
        return true;
    }

    bool SubTimelineAt(const TimelineTrack& track, float time, float childDuration, float& outChildTime, int* section)
    {
        if (track.Property != TimelineProperty::SubTimeline)
            return false;
        // The last section that started at or before `time`.
        int found = -1;
        for (int k = 0; k < static_cast<int>(track.Keys.size()) && track.Keys[k].Time <= time; ++k)
            found = k;
        if (found < 0)
            return false;
        const glm::vec4& value = track.Keys[found].Value;
        const float rate = value.z != 0.0f ? value.z : 1.0f;
        const float child = std::max(childDuration, 0.0f);
        const float length = value.x > 0.0f ? value.x : (child > 0.0f ? child / std::abs(rate) : 0.0f);
        const float local = time - track.Keys[found].Time;
        if (local > length)
            return false;
        float childTime = value.y + local * rate;
        if (value.w > 0.5f && child > 0.0f)
            childTime = std::fmod(std::fmod(childTime, child) + child, child);
        outChildTime = std::clamp(childTime, 0.0f, child > 0.0f ? child : childTime);
        if (section)
            *section = found;
        return true;
    }

    void SortKeys(TimelineTrack& track)
    {
        std::stable_sort(track.Keys.begin(), track.Keys.end(), [](const TimelineKey& a, const TimelineKey& b) { return a.Time < b.Time; });
    }

    bool ResolveComponentProperty(std::string_view parameter, const TypeDesc*& outType, const FieldDesc*& outField)
    {
        outType = nullptr;
        outField = nullptr;
        const size_t dot = parameter.find('.');
        if (dot == std::string_view::npos || dot == 0 || dot + 1 >= parameter.size())
            return false;

        EnsureCoreComponentReflectionRegistered();
        const TypeDesc* type = TypeRegistry::Get().FindByName(parameter.substr(0, dot));
        if (!type)
            return false;
        const FieldDesc* field = type->FindField(parameter.substr(dot + 1));
        if (!field)
            return false;
        outType = type;
        outField = field;
        return true;
    }

    int GetFieldComponentCount(const FieldDesc& field)
    {
        switch (field.Kind)
        {
        case FieldKind::Bool:
        case FieldKind::Float:
        case FieldKind::Double: return 1;
        case FieldKind::Vec2:   return 2;
        case FieldKind::Vec3:
        case FieldKind::Color3: return 3;
        case FieldKind::Vec4:
        case FieldKind::Color4: return 4;
        default:                return 0;
        }
    }

    bool ReadComponentProperty(const FieldDesc& field, const void* instance, glm::vec4& outValue)
    {
        if (!instance)
            return false;
        outValue = glm::vec4(0.0f);
        switch (field.Kind)
        {
        case FieldKind::Bool:
            outValue.x = field.ConstRef<bool>(instance) ? 1.0f : 0.0f;
            return true;
        case FieldKind::Float:
            outValue.x = field.ConstRef<float>(instance);
            return true;
        case FieldKind::Double:
            outValue.x = static_cast<float>(field.ConstRef<double>(instance));
            return true;
        case FieldKind::Vec2:
        {
            const auto& v = field.ConstRef<glm::vec2>(instance);
            outValue = glm::vec4(v.x, v.y, 0.0f, 0.0f);
            return true;
        }
        case FieldKind::Vec3:
        case FieldKind::Color3:
        {
            const auto& v = field.ConstRef<glm::vec3>(instance);
            outValue = glm::vec4(v, 0.0f);
            return true;
        }
        case FieldKind::Vec4:
        case FieldKind::Color4:
            outValue = field.ConstRef<glm::vec4>(instance);
            return true;
        default:
            return false;
        }
    }

    bool WriteComponentProperty(const FieldDesc& field, void* instance, const glm::vec4& value)
    {
        if (!instance)
            return false;
        switch (field.Kind)
        {
        case FieldKind::Bool:
            field.Ref<bool>(instance) = value.x > 0.5f;
            break;
        case FieldKind::Float:
        {
            float v = value.x;
            if (field.HasMin) v = std::max(v, static_cast<float>(field.Min));
            if (field.HasMax) v = std::min(v, static_cast<float>(field.Max));
            field.Ref<float>(instance) = v;
            break;
        }
        case FieldKind::Double:
        {
            double v = static_cast<double>(value.x);
            if (field.HasMin) v = std::max(v, field.Min);
            if (field.HasMax) v = std::min(v, field.Max);
            field.Ref<double>(instance) = v;
            break;
        }
        case FieldKind::Vec2:
            field.Ref<glm::vec2>(instance) = glm::vec2(value.x, value.y);
            break;
        case FieldKind::Vec3:
        case FieldKind::Color3:
            field.Ref<glm::vec3>(instance) = glm::vec3(value.x, value.y, value.z);
            break;
        case FieldKind::Vec4:
        case FieldKind::Color4:
            field.Ref<glm::vec4>(instance) = value;
            break;
        default:
            return false;
        }
        if (field.OnChanged)
            field.OnChanged(instance);
        return true;
    }
}
