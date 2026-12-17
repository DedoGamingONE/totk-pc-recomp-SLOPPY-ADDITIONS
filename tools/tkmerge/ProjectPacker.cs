using System.Text.Json;
using TkSharp.Core;
using TkSharp.Core.Common;
using TkSharp.Core.Models;
using TkSharp.Packaging;

namespace TotkTkMerge;

/// <summary>
/// Packs a TKMM project folder (the folder TKMM's editor works in: the mod's romfs/exefs/cheats at the top, an optional
/// .tkproj with the mod's name, version and author, and options/&lt;group&gt;/&lt;option&gt;/ folders, each with an
/// optional info.json) into a .tkcl archive with TkSharp's own packager (TkProject.Package), so its options can be
/// chosen and merged like any .tkcl's.
///
/// TkSharp's TkProjectManager reads the same files with reflection-based JSON, which NativeAOT does not support; this
/// reads them with JsonDocument and fills the same objects the same way (TkProjectManager.LoadOptionGroupFolder and
/// LoadOptionFolder): a group or option without info.json is named after its folder, and each is registered with its
/// folder so TkProject.Build finds its files.
/// </summary>
public sealed class FixedRomProvider(ITkRom rom) : ITkRomProvider
{
    public ITkRom GetRom() => rom;
}

public static class ProjectPacker
{
    public static bool IsProject(string folder)
        => File.Exists(Path.Combine(folder, ".tkproj")) || Directory.Exists(Path.Combine(folder, "options"));

    public static TkProject Load(string folder)
    {
        var project = new TkProject(Path.GetFullPath(folder));
        var meta = Read(Path.Combine(folder, ".tkproj"));
        var mod = meta is { } m && m.TryGetProperty("Mod", out var inner) ? inner : (JsonElement?)null;
        project.Mod = new TkMod {
            Id = UlidOf(mod) ?? Ulid.NewUlid(),
            Name = Text(mod, "Name") ?? Path.GetFileName(Path.TrimEndingDirectorySeparator(project.FolderPath)),
            Description = Text(mod, "Description") ?? "",
            Version = Text(mod, "Version") ?? "1.0.0",
            Author = Text(mod, "Author") ?? "",
        };

        var options = Path.Combine(folder, "options");
        if (!Directory.Exists(options)) {
            return project;
        }

        foreach (var groupFolder in Directory.EnumerateDirectories(options).Order(StringComparer.Ordinal)) {
            var info = Read(Path.Combine(groupFolder, "info.json"));
            var group = new TkModOptionGroup {
                Name = Text(info, "Name") ?? Path.GetFileName(groupFolder),
                Description = Text(info, "Description") ?? "",
                Priority = Int(info, "Priority") ?? -1,
            };
            foreach (var optionFolder in Directory.EnumerateDirectories(groupFolder).Order(StringComparer.Ordinal)) {
                var oinfo = Read(Path.Combine(optionFolder, "info.json"));
                var option = new TkModOption {
                    Id = UlidOf(oinfo) ?? Ulid.NewUlid(),
                    Name = Text(oinfo, "Name") ?? Path.GetFileName(optionFolder),
                    Description = Text(oinfo, "Description") ?? "",
                    Priority = Int(oinfo, "Priority") ?? -1,
                    IsDefaultSelected = Bool(oinfo, "IsDefaultSelected") ?? false,
                };
                project.RegisterItem(option, optionFolder);
                option.InitializeSelectionFlags(group);
                group.Options.Add(option);
                if (option.IsDefaultSelected && !group.DefaultSelectedOptions.Contains(option)) {
                    group.DefaultSelectedOptions.Add(option);
                }
            }
            // The type last: setting it checks the default selections (TkModOptionGroup.OnTypeChanged).
            group.Type = GroupType(info);
            project.RegisterItem(group, groupFolder);
            project.Mod.OptionGroups.Add(group);
            TkOptionSelectionFlagsLookup.EnsureValidDefaultSelections(group);
        }
        return project;
    }

    private static JsonElement? Read(string path)
    {
        var file = new FileInfo(path);
        if (!file.Exists || file.Length == 0) return null;
        using var doc = JsonDocument.Parse(File.ReadAllBytes(path),
            new JsonDocumentOptions { AllowTrailingCommas = true, CommentHandling = JsonCommentHandling.Skip });
        return doc.RootElement.ValueKind == JsonValueKind.Object ? doc.RootElement.Clone() : null;
    }

    private static JsonElement? Prop(JsonElement? e, string name)
    {
        if (e is not { ValueKind: JsonValueKind.Object } obj) return null;
        foreach (var p in obj.EnumerateObject()) {
            if (string.Equals(p.Name, name, StringComparison.OrdinalIgnoreCase)) return p.Value;
        }
        return null;
    }

    private static string? Text(JsonElement? e, string name)
        => Prop(e, name) is { ValueKind: JsonValueKind.String } v ? v.GetString() : null;

    private static int? Int(JsonElement? e, string name)
        => Prop(e, name) is { ValueKind: JsonValueKind.Number } v && v.TryGetInt32(out int i) ? i : null;

    private static bool? Bool(JsonElement? e, string name)
        => Prop(e, name) is { ValueKind: JsonValueKind.True or JsonValueKind.False } v ? v.GetBoolean() : null;

    private static Ulid? UlidOf(JsonElement? e)
        => Text(e, "Id") is { } s && Ulid.TryParse(s, out var id) ? id : null;

    /// <summary>The group type as a name (Single, SingleRequired, Multi, MultiRequired) or its enum number.</summary>
    private static OptionGroupType GroupType(JsonElement? e)
    {
        switch (Prop(e, "Type")) {
            case { ValueKind: JsonValueKind.String } s when Enum.TryParse<OptionGroupType>(s.GetString(), true, out var t):
                return t;
            case { ValueKind: JsonValueKind.Number } n when n.TryGetInt32(out int i) && Enum.IsDefined((OptionGroupType)i):
                return (OptionGroupType)i;
            default:
                return OptionGroupType.Multi;
        }
    }
}
