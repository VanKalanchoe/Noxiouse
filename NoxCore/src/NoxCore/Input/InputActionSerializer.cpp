#include "InputActionSerializer.h"

#include <optional>

#include <yaml-cpp/yaml.h>

namespace Nox
{
    namespace
    {
        constexpr const char* kValueTypes[] = { "Bool", "Axis1D", "Axis2D", "Axis3D" };
        constexpr const char* kAccumulations[] = { "Sum", "HighestAbsolute" };
        constexpr const char* kModifierTypes[] = { "DeadZone", "Negate", "Swizzle", "Scale" };
        constexpr const char* kDeadZoneKinds[] = { "Radial", "Axial" };
        constexpr const char* kSwizzleOrders[] = { "YXZ", "ZYX", "XZY", "YZX", "ZXY" };
        constexpr const char* kTriggerTypes[] = { "Down", "Pressed", "Released", "Hold", "HoldAndRelease", "Tap" };

        constexpr int kVersion = 1;

        template <typename Enum, size_t N>
        bool ParseEnum(const YAML::Node& node, const char* const (&names)[N], Enum& out)
        {
            if (!node)
                return true; // (missing: the default stays)
            const std::string text = node.as<std::string>("");
            for (size_t i = 0; i < N; ++i)
                if (text == names[i])
                {
                    out = static_cast<Enum>(i);
                    return true;
                }
            return false;
        }

        template <typename T>
        void Read(const YAML::Node& node, T& out)
        {
            if (node)
                out = node.as<T>(out);
        }

        void Warn(std::vector<std::string>* warnings, std::string text)
        {
            if (warnings)
                warnings->push_back(std::move(text));
        }

        void EmitModifiers(YAML::Emitter& out, const std::vector<InputModifier>& modifiers)
        {
            out << YAML::Key << "Modifiers" << YAML::Value << YAML::BeginSeq;
            for (const InputModifier& modifier : modifiers)
            {
                out << YAML::BeginMap << YAML::Key << "Type" << YAML::Value << kModifierTypes[static_cast<int>(modifier.Type)];
                switch (modifier.Type)
                {
                case InputModifierType::DeadZone:
                    out << YAML::Key << "Lower" << YAML::Value << modifier.Lower << YAML::Key << "Upper" << YAML::Value << modifier.Upper
                        << YAML::Key << "Kind" << YAML::Value << kDeadZoneKinds[static_cast<int>(modifier.DeadZone)];
                    break;
                case InputModifierType::Negate:
                    out << YAML::Key << "X" << YAML::Value << modifier.NegateX << YAML::Key << "Y" << YAML::Value << modifier.NegateY
                        << YAML::Key << "Z" << YAML::Value << modifier.NegateZ;
                    break;
                case InputModifierType::Swizzle:
                    out << YAML::Key << "Order" << YAML::Value << kSwizzleOrders[static_cast<int>(modifier.Order)];
                    break;
                case InputModifierType::Scale:
                    out << YAML::Key << "Scale" << YAML::Value << YAML::Flow << YAML::BeginSeq << modifier.Scale.X << modifier.Scale.Y
                        << modifier.Scale.Z << YAML::EndSeq;
                    break;
                }
                out << YAML::EndMap;
            }
            out << YAML::EndSeq;
        }

        void EmitTriggers(YAML::Emitter& out, const std::vector<InputTrigger>& triggers)
        {
            out << YAML::Key << "Triggers" << YAML::Value << YAML::BeginSeq;
            for (const InputTrigger& trigger : triggers)
            {
                out << YAML::BeginMap << YAML::Key << "Type" << YAML::Value << kTriggerTypes[static_cast<int>(trigger.Type)]
                    << YAML::Key << "ActuationThreshold" << YAML::Value << trigger.ActuationThreshold;
                if (trigger.Type == InputTriggerType::Hold || trigger.Type == InputTriggerType::HoldAndRelease)
                    out << YAML::Key << "HoldTime" << YAML::Value << trigger.HoldTime;
                if (trigger.Type == InputTriggerType::Hold)
                    out << YAML::Key << "OneShot" << YAML::Value << trigger.OneShot;
                if (trigger.Type == InputTriggerType::Tap)
                    out << YAML::Key << "TapTime" << YAML::Value << trigger.TapTime;
                out << YAML::EndMap;
            }
            out << YAML::EndSeq;
        }

        void ReadModifiers(const YAML::Node& node, std::vector<InputModifier>& out, std::vector<std::string>* warnings, const std::string& where)
        {
            out.clear();
            if (!node || !node.IsSequence())
                return;
            for (const YAML::Node& item : node)
            {
                InputModifier modifier;
                if (!ParseEnum(item["Type"], kModifierTypes, modifier.Type) || !item["Type"])
                {
                    Warn(warnings, where + ": unknown modifier '" + item["Type"].as<std::string>("") + "' skipped");
                    continue;
                }
                Read(item["Lower"], modifier.Lower);
                Read(item["Upper"], modifier.Upper);
                if (!ParseEnum(item["Kind"], kDeadZoneKinds, modifier.DeadZone))
                    Warn(warnings, where + ": unknown dead zone kind, Radial used");
                Read(item["X"], modifier.NegateX);
                Read(item["Y"], modifier.NegateY);
                Read(item["Z"], modifier.NegateZ);
                if (!ParseEnum(item["Order"], kSwizzleOrders, modifier.Order))
                    Warn(warnings, where + ": unknown swizzle order, YXZ used");
                if (const YAML::Node scale = item["Scale"]; scale && scale.IsSequence() && scale.size() == 3)
                    modifier.Scale = { scale[0].as<float>(1.0f), scale[1].as<float>(1.0f), scale[2].as<float>(1.0f) };
                out.push_back(modifier);
            }
        }

        void ReadTriggers(const YAML::Node& node, std::vector<InputTrigger>& out, std::vector<std::string>* warnings, const std::string& where)
        {
            out.clear();
            if (!node || !node.IsSequence())
                return;
            for (const YAML::Node& item : node)
            {
                InputTrigger trigger;
                if (!ParseEnum(item["Type"], kTriggerTypes, trigger.Type) || !item["Type"])
                {
                    Warn(warnings, where + ": unknown trigger '" + item["Type"].as<std::string>("") + "' skipped");
                    continue;
                }
                Read(item["ActuationThreshold"], trigger.ActuationThreshold);
                Read(item["HoldTime"], trigger.HoldTime);
                Read(item["OneShot"], trigger.OneShot);
                Read(item["TapTime"], trigger.TapTime);
                out.push_back(trigger);
            }
        }

        std::optional<YAML::Node> Load(std::string_view text, const char* rootName, std::string* error)
        {
            try
            {
                YAML::Node document = YAML::Load(std::string(text));
                YAML::Node root = document[rootName];
                if (!root || !root.IsMap())
                {
                    if (error)
                        *error = std::string("not an ") + rootName + " file (no '" + rootName + ":' at the top)";
                    return std::nullopt;
                }
                const int version = root["Version"].as<int>(kVersion);
                if (version > kVersion)
                {
                    if (error)
                        *error = std::string(rootName) + " version " + std::to_string(version) + " is newer than this Nox reads (" +
                                 std::to_string(kVersion) + ")";
                    return std::nullopt;
                }
                return root;
            }
            catch (const YAML::Exception& exception)
            {
                if (error)
                    *error = exception.what();
                return std::nullopt;
            }
        }
    }

    std::span<const char* const> InputValueTypeNames() { return kValueTypes; }
    std::span<const char* const> InputAccumulationNames() { return kAccumulations; }
    std::span<const char* const> InputModifierTypeNames() { return kModifierTypes; }
    std::span<const char* const> InputDeadZoneKindNames() { return kDeadZoneKinds; }
    std::span<const char* const> InputSwizzleOrderNames() { return kSwizzleOrders; }
    std::span<const char* const> InputTriggerTypeNames() { return kTriggerTypes; }

    std::string SerializeInputAction(const InputActionData& action)
    {
        YAML::Emitter out;
        out << YAML::BeginMap << YAML::Key << "InputAction" << YAML::Value << YAML::BeginMap;
        out << YAML::Key << "Version" << YAML::Value << kVersion;
        out << YAML::Key << "Description" << YAML::Value << action.Description;
        out << YAML::Key << "ValueType" << YAML::Value << kValueTypes[static_cast<int>(action.ValueType)];
        out << YAML::Key << "Accumulation" << YAML::Value << kAccumulations[static_cast<int>(action.Accumulation)];
        out << YAML::Key << "ConsumeInput" << YAML::Value << action.ConsumeInput;
        EmitTriggers(out, action.Triggers);
        EmitModifiers(out, action.Modifiers);
        out << YAML::EndMap << YAML::EndMap;
        return std::string(out.c_str()) + "\n";
    }

    bool DeserializeInputAction(std::string_view text, InputActionData& action, std::string* error, std::vector<std::string>* warnings)
    {
        const std::optional<YAML::Node> loaded = Load(text, "InputAction", error);
        if (!loaded)
            return false;
        const YAML::Node& root = *loaded;
        try
        {
            InputActionData result;
            Read(root["Description"], result.Description);
            if (!ParseEnum(root["ValueType"], kValueTypes, result.ValueType))
                Warn(warnings, "unknown ValueType '" + root["ValueType"].as<std::string>("") + "', Bool used");
            if (!ParseEnum(root["Accumulation"], kAccumulations, result.Accumulation))
                Warn(warnings, "unknown Accumulation, Sum used");
            Read(root["ConsumeInput"], result.ConsumeInput);
            ReadTriggers(root["Triggers"], result.Triggers, warnings, "action");
            ReadModifiers(root["Modifiers"], result.Modifiers, warnings, "action");
            action = std::move(result);
            return true;
        }
        catch (const YAML::Exception& exception)
        {
            if (error)
                *error = exception.what();
            return false;
        }
    }

    std::string SerializeInputMappingContext(const InputMappingContextData& context)
    {
        YAML::Emitter out;
        out << YAML::BeginMap << YAML::Key << "InputMappingContext" << YAML::Value << YAML::BeginMap;
        out << YAML::Key << "Version" << YAML::Value << kVersion;
        out << YAML::Key << "Description" << YAML::Value << context.Description;
        out << YAML::Key << "Mappings" << YAML::Value << YAML::BeginSeq;
        for (const InputKeyMapping& mapping : context.Mappings)
        {
            out << YAML::BeginMap;
            out << YAML::Key << "Action" << YAML::Value << mapping.Action;
            out << YAML::Key << "Key" << YAML::Value << std::string(KeyName(mapping.BoundKey));
            if (!mapping.PlayerMappableName.empty())
                out << YAML::Key << "PlayerMappableName" << YAML::Value << mapping.PlayerMappableName;
            if (!mapping.DisplayName.empty())
                out << YAML::Key << "DisplayName" << YAML::Value << mapping.DisplayName;
            EmitTriggers(out, mapping.Triggers);
            EmitModifiers(out, mapping.Modifiers);
            out << YAML::EndMap;
        }
        out << YAML::EndSeq;
        out << YAML::EndMap << YAML::EndMap;
        return std::string(out.c_str()) + "\n";
    }

    bool DeserializeInputMappingContext(std::string_view text, InputMappingContextData& context, std::string* error,
                                        std::vector<std::string>* warnings)
    {
        const std::optional<YAML::Node> loaded = Load(text, "InputMappingContext", error);
        if (!loaded)
            return false;
        const YAML::Node& root = *loaded;
        try
        {
            InputMappingContextData result;
            Read(root["Description"], result.Description);
            if (const YAML::Node mappings = root["Mappings"]; mappings && mappings.IsSequence())
            {
                size_t line = 0;
                for (const YAML::Node& item : mappings)
                {
                    ++line;
                    const std::string where = "mapping " + std::to_string(line);
                    InputKeyMapping mapping;
                    Read(item["Action"], mapping.Action);
                    const std::string keyName = item["Key"].as<std::string>("None");
                    if (const std::optional<Key> key = KeyFromName(keyName))
                        mapping.BoundKey = *key;
                    else
                        Warn(warnings, where + ": unknown key '" + keyName + "' (kept unbound)");
                    Read(item["PlayerMappableName"], mapping.PlayerMappableName);
                    Read(item["DisplayName"], mapping.DisplayName);
                    ReadTriggers(item["Triggers"], mapping.Triggers, warnings, where);
                    ReadModifiers(item["Modifiers"], mapping.Modifiers, warnings, where);
                    result.Mappings.push_back(std::move(mapping));
                }
            }
            context = std::move(result);
            return true;
        }
        catch (const YAML::Exception& exception)
        {
            if (error)
                *error = exception.what();
            return false;
        }
    }

    std::string SerializePlayerKeyBindings(const PlayerKeyBindings& bindings)
    {
        YAML::Emitter out;
        out << YAML::BeginMap << YAML::Key << "PlayerInputBindings" << YAML::Value << YAML::BeginMap;
        out << YAML::Key << "Version" << YAML::Value << kVersion;
        out << YAML::Key << "Keys" << YAML::Value << YAML::BeginMap;
        for (const auto& [name, key] : bindings.Keys)
            out << YAML::Key << name << YAML::Value << std::string(KeyName(key));
        out << YAML::EndMap;
        out << YAML::EndMap << YAML::EndMap;
        return std::string(out.c_str()) + "\n";
    }

    bool DeserializePlayerKeyBindings(std::string_view text, PlayerKeyBindings& bindings, std::string* error, std::vector<std::string>* warnings)
    {
        const std::optional<YAML::Node> loaded = Load(text, "PlayerInputBindings", error);
        if (!loaded)
            return false;
        const YAML::Node& root = *loaded;
        try
        {
            PlayerKeyBindings result;
            if (const YAML::Node keys = root["Keys"]; keys && keys.IsMap())
            {
                for (const auto& entry : keys)
                {
                    const std::string name = entry.first.as<std::string>("");
                    const std::string keyName = entry.second.as<std::string>("");
                    if (name.empty())
                        continue;
                    if (const std::optional<Key> key = KeyFromName(keyName))
                        result.Keys[name] = *key;
                    else
                        Warn(warnings, "binding '" + name + "': unknown key '" + keyName + "' skipped");
                }
            }
            bindings = std::move(result);
            return true;
        }
        catch (const YAML::Exception& exception)
        {
            if (error)
                *error = exception.what();
            return false;
        }
    }
}
