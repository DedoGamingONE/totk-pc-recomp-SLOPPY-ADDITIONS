"""Build the optional portable TKMM desktop target from a pinned, isolated source tree."""
import argparse
from pathlib import Path
import shutil
import subprocess

ROOT = Path(__file__).resolve().parents[2]
REVISION = 'c51e258e1fbca5a4ffa724307065e03769474655'
WORK = ROOT / 'build' / 'tkmm-desktop'
SOURCE = WORK / 'source'
OUTPUT = WORK / 'app'


def git(*args):
    return subprocess.check_output(['git', *args], cwd=SOURCE).decode('utf-8').strip()


def adapt(path, changes):
    # Always transform the pinned original, including on incremental builds.
    text = git('show', f'{REVISION}:src/{path}')
    for old, new in changes:
        if text.count(old) != 1:
            raise RuntimeError(f'Unexpected TKMM source in {path}: {old}')
        text = text.replace(old, new)
    (SOURCE / 'src' / path).write_text(text + '\n', encoding='utf-8')


def build(install):
    install = install.resolve()
    for path in ('totk.exe', 'romfs/romfs.bin'):
        if not (install / path).is_file():
            raise SystemExit(f'Missing {install / path}')
    SOURCE.mkdir(parents=True, exist_ok=True)
    if not (SOURCE / '.git').exists():
        git('init')
        git('remote', 'add', 'origin', 'https://github.com/TKMM-Team/Tkmm.git')
    if not (SOURCE / 'src').exists():
        git('fetch', '--depth=1', 'origin', REVISION)
        git('checkout', '--detach', REVISION)
    if git('rev-parse', 'HEAD') != REVISION:
        raise SystemExit(f'Unexpected TKMM revision in {SOURCE}')
    git('submodule', 'update', '--init', '--depth=1')
    core = SOURCE / 'src/Tkmm.Core'
    for name in ('RecompTkRom.cs', 'PluginClassifier.cs'):
        shutil.copy2(ROOT / 'tools/tkmerge' / name, core / name)
    shutil.copy2(ROOT / 'tools/tkmm/RecompTarget.cs', core / 'RecompTarget.cs')
    adapt('Tkmm.Core/TKMM.cs', [
        ('TkExtensibleRomProvider RomProvider => TkConfig.Shared.CreateRomProvider();',
         'RecompTarget RomProvider { get; } = new();'),
        ('if (ShouldUseRomfsLiteEx(profile))', 'if (mergeOutput == MergedOutputFolder && ShouldUseRomfsLiteEx(profile))'),
        ('if (Environment.ProcessPath is null)', 'if (Environment.ProcessPath is null || RomProvider is RecompTarget)'),
        ('string? mergeOutput = null, CancellationToken ct = default)',
         'string? mergeOutput = null, CancellationToken ct = default, string? recompLocale = null)'),
        (': [Config.Shared.GameLanguage];', ': [recompLocale ?? Config.Shared.GameLanguage.Value];'),
        ('MergeAsync(GetMergeTargets(profile),', 'MergeAsync(GetMergeTargets(profile, recompLocale),'),
        ('GetMergeTargets(TkProfile? profile = null)', 'GetMergeTargets(TkProfile? profile = null, string? locale = null)'),
        ('CreateDefaultMalsChangelog(Config.Shared.GameLanguage)',
         'CreateDefaultMalsChangelog(locale ?? Config.Shared.GameLanguage.Value)'),
    ])
    adapt('Tkmm.Core/Services/SingleInstanceAppManager.cs', [('ID = "TKMM-', 'ID = "TKMM-Recomp-')])
    adapt('Tkmm.Core/Config.cs', [('DataFolderName = "tkmm2"', 'DataFolderName = "tkmm-recomp"')])
    adapt('Tkmm/App.axaml.cs', [('settingsModel.AppendAndValidate<TkConfig>(ref isValid);', 'isValid = true;')])
    adapt('Tkmm/ViewModels/ShellViewModel.cs', [('!Config.Shared.ConfigExists() || TKMM.TryGetTkRom() is null', 'false')])
    adapt('Tkmm/ViewModels/Pages/HomePageViewModel.cs', [
        ('_ = Dispatcher.UIThread.InvokeAsync(async () => await SystemActions.CheckForUpdates(isUserInvoked: false));', ''),
        ('public HomePageViewModel()', '''
    [RelayCommand]
    private static async Task Recomp(CancellationToken ct)
    {
        try {
            await RecompTarget.Export(TKMM.ModManager.GetCurrentProfile(), true, ct);
        } catch (Exception ex) {
            await Tkmm.Dialogs.ErrorDialog.ShowAsync(ex);
        }
    }

    public HomePageViewModel()'''),
    ])
    anchor = '<Button Margin="2.5"\n                            Command="{Binding ApplyCommand}"'
    adapt('Tkmm/Views/Pages/HomePageView.axaml', [(anchor,
        '<Button Margin="2.5" Command="{Binding RecompCommand}" Content="Merge &amp; play" '
        'ToolTip.Tip="Export this profile and launch TotK Recomp" />\n                    ' + anchor)])
    subprocess.run(['dotnet', 'publish', 'src/Tkmm/Tkmm.csproj', '-c', 'Release', '--no-self-contained',
                    '-p:NuGetAudit=false', '-p:PublishSingleFile=false', '-o', str(OUTPUT)], cwd=SOURCE, check=True)
    (OUTPUT / 'recomp-install.txt').write_text(str(install), encoding='utf-8')
    shutil.copy2(SOURCE / 'License.md', OUTPUT / 'TKMM-License.md')
    print(OUTPUT / 'Tkmm.exe')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('install', type=Path)
    build(parser.parse_args().install)
