using System.Diagnostics;
using TkSharp.Core;
using TkSharp.Core.IO.Caching;
using TkSharp.Core.Models;
using TkSharp.Data.Embedded;
using TotkTkMerge;

namespace Tkmm.Core;

// This provider belongs to the portable desktop build. Keep its input separate from the stock TKMM settings.
public sealed class RecompTarget : ITkRomProvider
{
    private static readonly string Install = Path.GetFullPath(File.ReadAllText(
        Path.Combine(AppContext.BaseDirectory, "recomp-install.txt")).Trim());
    private static readonly Lazy<(TkChecksums Checksums, TkPackFileLookup Lookup)> Tables = new(() => {
        using var sums = TkEmbeddedDataSource.GetChecksumsBin();
        using var packs = TkEmbeddedDataSource.GetPackFileLookup();
        return (TkChecksums.FromStream(sums), new TkPackFileLookup(packs));
    });

    public ITkRom GetRom() => new RecompTkRom(Install, Tables.Value.Checksums, Tables.Value.Lookup);

    public ITkRom? TryGetRom(out bool hasBaseGame, out bool hasUpdate, out string? error)
    {
        try {
            var rom = GetRom();
            hasBaseGame = hasUpdate = true;
            error = null;
            return rom;
        } catch (Exception ex) {
            hasBaseGame = hasUpdate = false;
            error = ex.Message;
            return null;
        }
    }

    private const string Marker = ".tkmm-recomp";

    private static string? GameLocale()
    {
        var ini = Path.Combine(Install, "totk.ini");
        if (!File.Exists(ini)) return null;
        string? language = null;
        foreach (var line in File.ReadLines(ini)) {
            int split = line.IndexOf('=');
            if (split < 0) continue;
            var key = line[..split].Trim().ToLowerInvariant();
            if (key is not ("lang" or "totk_lang")) continue;
            var value = line[(split + 1)..].Trim().Trim('"');
            if (value.Length > 0) language = value;
        }
        return language switch {
            "en-US" => "USen", "en-GB" => "EUen", "ja" => "JPja", "fr" => "EUfr", "fr-CA" => "USfr",
            "de" => "EUde", "it" => "EUit", "es" => "EUes", "es-419" => "USes", "pt" or "pt-BR" => "USpt",
            "nl" => "EUnl", "ru" => "EUru", "ko" => "KRko", "zh-Hans" or "zh-CN" => "CNzh",
            "zh-Hant" or "zh-TW" => "TWzh", _ => null
        };
    }

    // Publish a completed profile only. Never replace a hand-installed folder or follow a destination link.
    public static async Task Export(TkProfile profile, bool launch, CancellationToken ct)
    {
        var exe = Path.Combine(Install, "totk.exe");
        if (!File.Exists(exe)) throw new FileNotFoundException("Missing Recomp executable", exe);
        var target = Path.Combine(Install, "mods", "TKMM-Recomp");
        var cache = Path.Combine(Install, "build-cache");
        Directory.CreateDirectory(cache);
        using var gate = File.Open(Path.Combine(cache, "tkmm-export.lock"), FileMode.OpenOrCreate,
                                   FileAccess.Write, FileShare.None);
        var stage = Path.Combine(cache, "tkmm-" + Guid.NewGuid().ToString("N"));
        var backup = stage + ".previous";
        if (Directory.Exists(target) && ((File.GetAttributes(target) & FileAttributes.ReparsePoint) != 0 ||
            !File.Exists(Path.Combine(target, Marker))))
            throw new IOException($"Move the existing folder before exporting to {target}.");
        Directory.CreateDirectory(stage);
        try {
            await TKMM.Merge(profile, mergeOutput: stage, ct: ct, recompLocale: GameLocale());
            ct.ThrowIfCancellationRequested();
            var exefs = Path.Combine(stage, "exefs");
            if (Directory.Exists(exefs)) {
                foreach (var file in Directory.EnumerateFiles(exefs, "subsdk*"))
                    if (PluginClassifier.IsSwitchOnly(PluginClassifier.Classify(File.ReadAllBytes(file))))
                        File.Delete(file);
            }
            File.WriteAllText(Path.Combine(stage, Marker), profile.Id.ToString());
            Directory.CreateDirectory(Path.GetDirectoryName(target)!);
            if (Directory.Exists(target)) Directory.Move(target, backup);
            try {
                Directory.Move(stage, target);
            } catch {
                if (Directory.Exists(backup)) Directory.Move(backup, target);
                throw;
            }
            if (Directory.Exists(backup)) Directory.Delete(backup, true);
        } finally {
            if (Directory.Exists(stage)) Directory.Delete(stage, true);
        }
        if (launch) Process.Start(new ProcessStartInfo(exe) { WorkingDirectory = Install, UseShellExecute = false });
    }
}
