# Speaks the "say" lines of a recording script with Windows' own voice, into voice\say-001.wav, say-002.wav ...
# beside the script, where "WorldCraft2.exe --record" looks for them.
#   powershell -ExecutionPolicy Bypass -File editor\make-voice.ps1 [-Script editor\tutorial.rec] [-Voice "Microsoft Zira Desktop"]
param(
    [string]$Script = (Join-Path $PSScriptRoot 'tutorial.rec'),
    [string]$Voice = 'Microsoft Zira Desktop',
    [int]$Rate = 0
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Speech
$out = Join-Path (Split-Path -Parent (Resolve-Path $Script)) 'voice'
New-Item -ItemType Directory -Path $out -Force | Out-Null
$speaker = New-Object System.Speech.Synthesis.SpeechSynthesizer
try { $speaker.SelectVoice($Voice) } catch { Write-Warning "voice '$Voice' not installed; using the default voice" }
$speaker.Rate = $Rate
# 44.1 kHz, 16-bit, mono: what the recorder reads
$format = New-Object System.Speech.AudioFormat.SpeechAudioFormatInfo(44100, [System.Speech.AudioFormat.AudioBitsPerSample]::Sixteen, [System.Speech.AudioFormat.AudioChannel]::Mono)
$n = 0
$words = 0
foreach ($line in Get-Content -LiteralPath $Script -Encoding UTF8) {
    if ($line -notmatch '^\s*say\s+(.+)$') { continue }
    $n++
    $text = $Matches[1]
    $words += ($text -split '\s+').Count
    $speaker.SetOutputToWaveFile((Join-Path $out ('say-{0:000}.wav' -f $n)), $format)
    $speaker.Speak($text)
    $speaker.SetOutputToNull()
}
$speaker.Dispose()
"$n lines, $words words spoken into $out"
