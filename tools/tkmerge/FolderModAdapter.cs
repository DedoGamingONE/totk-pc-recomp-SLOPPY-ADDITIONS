using System.Collections.Concurrent;
using TkSharp.Core;
using TkSharp.Core.Models;
using TkSharp.Merging;

namespace TotkTkMerge;

/// <summary>
/// Builds a TkChangelog in memory from a loose folder mod's RomFS directory.
/// When <paramref name="only"/> is supplied (paths prefixed with "romfs/"), only those files are
/// inspected, keeping conflict-only merges O(|shared|) even for huge texture packs.
/// </summary>
public static class FolderModAdapter
{
    private sealed class FixedRomProvider(ITkRom rom) : ITkRomProvider
    {
        public ITkRom GetRom() => rom;
    }

    public static string ResolveRomfsRoot(string modOrRomfsDir)
    {
        string[] candidates = [
            Path.Combine(modOrRomfsDir, "romfs"),
            Path.Combine(modOrRomfsDir, "romfslite"),
            Path.Combine(modOrRomfsDir, "atmosphere", "contents", "0100F2C0115B6000", "romfs"),
            Path.Combine(modOrRomfsDir, "contents", "0100F2C0115B6000", "romfs"),
            Path.Combine(modOrRomfsDir, "0100F2C0115B6000", "romfs"),
        ];
        foreach (var c in candidates) {
            if (Directory.Exists(c)) return c;
        }
        return modOrRomfsDir;
    }

    public static TkChangelog BuildChangelog(
        string modOrRomfsDir,
        ITkRom rom,
        string cacheDir,
        HashSet<string>? only)
    {
        Directory.CreateDirectory(cacheDir);
        TkChangelogBuilder.Init(new FixedRomProvider(rom), cacheDir);

        string romfsRoot = ResolveRomfsRoot(modOrRomfsDir);
        var source = new FilteredFolderModSource(romfsRoot, only);
        var store = new MemoryModStore();
        var builder = new TkChangelogBuilder(source, store, rom, store);
        return builder.Build();
    }

    private sealed class FilteredFolderModSource : ITkModSource
    {
        private readonly List<(string FilePath, object Entry)> _files = [];

        public string PathToRoot => string.Empty;

        public IEnumerable<(string FilePath, object Entry)> Files => _files;

        public FilteredFolderModSource(string romfsRoot, HashSet<string>? only)
        {
            if (!Directory.Exists(romfsRoot)) return;

            if (only is not null) {
                var added = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
                foreach (var want in only) {
                    string rel = want.StartsWith("romfs/", StringComparison.OrdinalIgnoreCase)
                        ? want["romfs/".Length..]
                        : want;
                    string full = ProgressModWriter.Inside(romfsRoot, rel);
                    if (File.Exists(full)) {
                        if (added.Add(rel)) _files.Add(($"romfs/{rel}", full));
                        continue;
                    }
                    // Mals files carry a game version in their filename (e.g. Mals/USen.Product.110.sarc.zs);
                    // match any versioned file for the same locale when the exact installed version is absent.
                    if (rel.StartsWith("Mals/", StringComparison.OrdinalIgnoreCase)) {
                        int dot = rel.IndexOf(".Product.", StringComparison.OrdinalIgnoreCase);
                        string malsDir = Path.Combine(romfsRoot, "Mals");
                        if (dot > 5 && Directory.Exists(malsDir)) {
                            string prefix = rel[5..(dot + ".Product.".Length)];
                            foreach (var cand in Directory.EnumerateFiles(malsDir, $"{prefix}*")) {
                                string candRel = "Mals/" + Path.GetFileName(cand);
                                if (added.Add(candRel)) _files.Add(($"romfs/{candRel}", cand));
                            }
                        }
                    }
                }
                return;
            }

            foreach (var full in Directory.EnumerateFiles(romfsRoot, "*", SearchOption.AllDirectories)) {
                string rel = Path.GetRelativePath(romfsRoot, full).Replace('\\', '/');
                _files.Add(($"romfs/{rel}", full));
            }
        }

        public Stream OpenRead(object entry) => File.OpenRead((string)entry);
    }

    private sealed class MemoryModStore(string prefix = "", ConcurrentDictionary<string, byte[]>? shared = null)
        : ITkModWriter, ITkSystemSource
    {
        private readonly ConcurrentDictionary<string, byte[]> _files =
            shared ?? new ConcurrentDictionary<string, byte[]>(StringComparer.OrdinalIgnoreCase);
        private string _writeRoot = prefix;

        private string Normalize(string path)
        {
            string norm = path.Replace('\\', '/').TrimStart('/');
            if (string.IsNullOrEmpty(_writeRoot)) return norm;
            return $"{_writeRoot}/{norm}";
        }

        public void SetRelativeFolder(string rootFolder)
        {
            _writeRoot = rootFolder.Replace('\\', '/').Trim('/');
        }

        public Stream OpenWrite(string filePath)
        {
            string key = Normalize(filePath);
            return new CaptureStream(key, _files);
        }

        public Stream OpenRead(string relativeFilePath)
        {
            string key = Normalize(relativeFilePath);
            if (!_files.TryGetValue(key, out var data)) {
                throw new FileNotFoundException($"In-memory changelog entry '{key}' not found.");
            }
            return new MemoryStream(data, writable: false);
        }

        public bool Exists(string relativeFilePath) => _files.ContainsKey(Normalize(relativeFilePath));

        public ITkSystemSource GetRelative(string relativeSourcePath)
        {
            string sub = Normalize(relativeSourcePath).Trim('/');
            return new MemoryModStore(sub, _files);
        }

        private sealed class CaptureStream(string key, ConcurrentDictionary<string, byte[]> target) : MemoryStream
        {
            protected override void Dispose(bool disposing)
            {
                if (disposing) {
                    target[key] = ToArray();
                }
                base.Dispose(disposing);
            }
        }
    }
}
