# Fails (exit 1) if any tracked text file still contains a common British spelling.
#   .\tools\check-american.ps1            # whole tree (tracked + new files, not ignored ones), prints file:line: word
#   .\tools\check-american.ps1 -Path x    # one file or folder instead
# Scope: everything a user can see (UI strings, menus, tooltips, dialogs, log and status lines,
# CLI help, README / ARCHITECTURE / eval docs) and, to keep it simple and strict, comments and
# identifiers too. The only exceptions are wxWidgets API names that are spelled the British
# way (wxColour, SetBackgroundColour, wxSYS_COLOUR_..., ...) and external tool options that are spelled
# that way (Rubber Band CLI `--centre-focus`): they are removed from each line
# before matching. Binary files (images, ONNX graphs, WAV) are skipped.
param([string]$Path = '')
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent

# British spelling -> American (the message says what to write instead).
$rules = [ordered]@{
    '(?i)colour'                                   = 'color'
    '(?i)\bcentr(e|es|ed|ing)\b'                    = 'center'
    '(?i)behaviour'                                = 'behavior'
    '(?i)favour'                                   = 'favor'
    '(?i)honour'                                   = 'honor'
    '(?i)flavour'                                  = 'flavor'
    '(?i)neighbour'                                = 'neighbor'
    '(?i)(odour|rumour|vapour|labour|endeavour)'   = '-or'
    '(?i)licence'                                  = 'license'
    '(?i)\bdefence|\boffence'                      = 'defense / offense'
    '(?i)\bpractis(e|ed|es|ing)\b'                 = 'practice / practicing'
    '(?i)\banalys(e|ed|es|ing|er|ers)\b'           = 'analyze'
    '(?i)\bparalys(e|ed|es|ing)\b'                 = 'paralyze'
    '(?i)normalis'                                 = 'normaliz-'
    '(?i)(organ|recogn|optim|synchron|custom|initial|visual|minim|maxim|summar|serial|util|priorit|categor|standard|equal|stabil|random|final|author|digit|quant|harmon|memor|emphas|apolog|special|capital|material|sanit|token|vector|parametr|character|critic|local|penal|neutral|general)is(e|ed|es|ing|ation|ations|er|ers)\b' = '-iz-'
    '(?i)\breal(is(e|ed|es|ing)|isation)\b'        = 'realize'
    '(?i)\b(cancell(ed|ing)|labell(ed|ing)|modell(ed|ing|er)|travell(ed|ing|er)|signall(ed|ing)|levell(ed|ing)|channell(ed|ing)|totall(ed|ing)|diall(ed|ing)|fuell(ed|ing)|marvell(ed|ing|ous)|counsell(ed|ing|or)|quarrell(ed|ing)|pedall(ed|ing)|equall(ed|ing)|tunnell(ed|ing)|benefitt(ed|ing)|focuss(ed|es|ing))\b' = 'single l / t / s'
    '(?i)\bcancellab(le|ility)\b'                  = 'cancelable'
    '(?i)\b(jewellery|speciality|specialities)\b'  = 'jewelry / specialty'
    '(?i)\bgrey(s|ed|ish)?\b'                      = 'gray'
    '(?i)\b(metre|metres|fibre|fibres|litre|litres|theatre|theatres|calibre|sabre|lustre|spectre|meagre)\b' = '-er'
    '(?i)\b(kilo|milli|centi)metres?\b'            = '-meter'
    '(?i)\bprogrammes?\b'                          = 'program'
    '(?i)\b(catalogue|catalogues|dialogue|dialogues|analogue|analogues)\b' = 'catalog / dialog / analog'
    '(?i)\bjudgement'                              = 'judgment'
    '(?i)\bartefact'                               = 'artifact'
    '(?i)\b(whilst|amongst)\b'                     = 'while / among'
    '(?i)\b(learnt|spelt|dreamt|spoilt|burnt)\b'   = '-ed'
    '(?i)\b(fulfil|fulfils|fulfilment|enrol|enrols|enrolment|instalment|skilful|wilful)\b' = 'fulfill / enroll / installment / skillful'
    '(?i)\bageing\b'                               = 'aging'
    '(?i)\b(aeroplane|manoeuvre|sceptic|sceptical|aluminium|cheque|tyre|kerb|mould|plough|storey|maths|pyjamas|yoghurt|draught|sulphur|moustache)\b' = 'American spelling'
    '(?i)(paediatric|anaesthe|oesophag|haemo|leukaem|encyclopaed|archaeo|mediaeval|oestrogen)' = 'American spelling'
}

# wxWidgets API names that keep the British spelling (cannot be renamed).
# Names of external tools that keep the British spelling (an option renamed here would break the command).
$allowExt = "--centre-focus|wxWindows Library Licence|docs/licence\.txt|wxwidgets/licence\.txt|pcre/LICENCE\.md"   # flag alias + the official title / file name of the wxWidgets licence
$allow = 'wx/colour\.h|\b(wx(Colour\w*|NullColour|SystemColour|MenuColour|TheColourDatabase|SYS_COLOUR_\w+)|(Set|Get)(Own)?(Background|Foreground)Colour|(Set|Get|Use)Colour|GetMenuColour|InheritsBackgroundColour|wxColourDialog|wxColourData|wxColourPickerCtrl)\b'
$binary = '\.(png|jpg|jpeg|gif|ico|wav|mp3|flac|ogg|onnx|tsv|bin|zip|exe|dll|lib|pdb|def)$'
# This script names the British words it looks for, so it does not check itself.
$self = 'tools/check-american.ps1'

if ($Path) {
    $p = Resolve-Path $Path
    $files = if (Test-Path $p -PathType Container) { Get-ChildItem $p -Recurse -File | ForEach-Object { $_.FullName } } else { @($p.Path) }
} else {
    Push-Location $root
    # .claude/ holds the user's local agent tooling, not app text.
    try { $files = git ls-files --cached --others --exclude-standard | Where-Object { $_ -notlike '.claude/*' } | ForEach-Object { Join-Path $root $_ } } finally { Pop-Location }
}

$hits = 0
foreach ($f in $files) {
    $rel = $f.Substring($root.Length).TrimStart('\', '/').Replace('\', '/')
    if ($rel -eq $self -or $rel -match $binary -or -not (Test-Path $f -PathType Leaf)) { continue }
    $n = 0
    foreach ($line in [System.IO.File]::ReadLines($f)) {
        $n++
        $clean = [regex]::Replace([regex]::Replace($line, $allow, ''), $allowExt, '')
        foreach ($r in $rules.GetEnumerator()) {
            $m = [regex]::Match($clean, $r.Key)
            if ($m.Success) {
                Write-Output ("{0}:{1}: '{2}' (American: {3})  {4}" -f $rel, $n, $m.Value, $r.Value, $line.Trim())
                $hits++
            }
        }
    }
}
if ($hits) { Write-Output "check-american: FAIL, $hits British spelling(s)"; exit 1 }
Write-Output ("check-american: PASS ({0} files, no British spellings)" -f @($files).Count)
exit 0
