# Fails (exit 1) if a tracked file still uses a name the app must not use:
#   1. the app's old name (before it was renamed RiffRider), in any capitalization, and
#   2. a third-party product name the legal department ruled out (never allowed anywhere, no exceptions).
#   .\tools\check-names.ps1            # whole tree (tracked + new files, not ignored ones), prints file:line: text
#   .\tools\check-names.ps1 -Path x    # one file or folder instead
# Both are checked in file contents and in file paths. The names are stored encoded below so that this
# script does not contain them itself.
# Allowed for the old name only:
#   - folder paths that keep their name on purpose: the repo folder (C:\dev\git\<old>, its -wt worktrees
#     and the -judge evidence folder next to it) and the shared deps folder (C:\dev\deps\<old>, or
#     ~/.local/share/<old>-deps); with -Path only the part of a file's path below -Path (or below the
#     repo) is checked as a file name;
#   - lines marked "names-check: legacy": the migration code that moves the per-user data and settings
#     from the old name, the fallbacks for the old environment variable names, the stem cache key of
#     edited audio (changing it would make every cached split of edited audio look new), and the one
#     note in ARCHITECTURE.md about that migration.
param([string]$Path = '')
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent

function Decode([string]$b64) { [Text.Encoding]::UTF8.GetString([Convert]::FromBase64String($b64)) }
# Each name as a pattern that also catches a space, '-' or '_' between its two halves.
function NamePattern([string]$name, [int]$split) { '(?i)' + [regex]::Escape($name.Substring(0, $split)) + '[\s_-]*' + [regex]::Escape($name.Substring($split)) }
$oldName = Decode 'cmlmZm1hc3Rlcg=='
$banned = Decode 'cmlmZnN0YXRpb24='
$rules = @(
    @{ re = (NamePattern $oldName 4); what = 'old app name (use RiffRider)'; allowLegacy = $true },
    @{ re = (NamePattern $banned 4); what = 'third-party product name ruled out by legal (remove it, reword neutrally)'; allowLegacy = $false }
)
# Folder paths that keep the old name (removed from a line before matching the old name).
$o = [regex]::Escape($oldName)
# ('-' also stands for the separator: tools name per-repo temp folders after the path, e.g. C--dev-git-<old>.)
$allowedPaths = '(?i)(\b(deps|git)[\\/-]+' + $o + '(?=$|[\\/"''`\s;:,)\]-])|\b' + $o + '-(wt|judge|deps)\b)'
$marker = 'names-check: legacy'
$binary = '\.(png|jpg|jpeg|gif|ico|wav|mp3|flac|ogg|onnx|bin|zip|exe|dll|lib|pdb)$'

$base = ''
if ($Path) {
    $p = Resolve-Path $Path
    $base = if (Test-Path $p -PathType Container) { $p.Path } else { Split-Path $p.Path -Parent }
    $files = if (Test-Path $p -PathType Container) { Get-ChildItem $p -Recurse -File | ForEach-Object { $_.FullName } } else { @($p.Path) }
} else {
    Push-Location $root
    # .claude/ holds the user's local agent tooling, not part of the app.
    try { $files = git ls-files --cached --others --exclude-standard | Where-Object { $_ -notlike '.claude/*' } | ForEach-Object { Join-Path $root $_ } } finally { Pop-Location }
}

$hits = 0
foreach ($f in $files) {
    # Only the part of a path inside the repo (or inside -Path when that lies elsewhere) is checked as a file
    # name: the folders above it (e.g. a temp or tool folder named after the repo folder) are not its files.
    $rel = if ($f.StartsWith($root + [IO.Path]::DirectorySeparatorChar)) { $f.Substring($root.Length) }
           elseif ($base -and $f.StartsWith($base)) { $f.Substring($base.Length) }
           else { [IO.Path]::GetFileName($f) }
    $rel = $rel.TrimStart('\', '/').Replace('\', '/')
    foreach ($r in $rules) {
        $name = if ($r.allowLegacy) { [regex]::Replace($rel, $allowedPaths, '') } else { $rel }
        if ([regex]::IsMatch($name, $r.re)) { Write-Output ("{0}: file name: {1}" -f $rel, $r.what); $hits++ }
    }
    if ($rel -match $binary -or -not (Test-Path $f -PathType Leaf)) { continue }
    $n = 0
    foreach ($line in [System.IO.File]::ReadLines($f)) {
        $n++
        foreach ($r in $rules) {
            $text = $line
            if ($r.allowLegacy) {
                if ($line.Contains($marker)) { continue }
                $text = [regex]::Replace($line, $allowedPaths, '')
            }
            if ([regex]::IsMatch($text, $r.re)) {
                $t = $line.Trim(); if ($t.Length -gt 160) { $t = $t.Substring(0, 160) + ' ...' }
                Write-Output ("{0}:{1}: {2}  {3}" -f $rel, $n, $r.what, $t)
                $hits++
            }
        }
    }
}
if ($hits) { Write-Output "check-names: FAIL, $hits hit(s)"; exit 1 }
Write-Output ("check-names: PASS ({0} files)" -f @($files).Count)
exit 0
