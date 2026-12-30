<#
.SYNOPSIS
    Offline speech helper for the xixi gadget voice adapter. Windows PowerShell 5.1.

.DESCRIPTION
    Uses the .NET Framework System.Speech assembly only. Nothing is downloaded.
    No speech, transcript text or exception detail is ever written to a log or
    to stderr, only a short stage name.

    -Action recognize
        Reads input.wav (16 kHz, mono, 16-bit PCM) from the current working
        directory, recognizes it offline with the installed recognizer for
        $env:XIXI_CULTURE using a DictationGrammar and writes the recognized
        text to transcript.txt in the same directory as UTF-8 without BOM.

    -Action speak
        Reads reply.txt (UTF-8) from the current working directory and writes
        output.wav (16 kHz, mono, 16-bit PCM) in the same directory. The voice
        is the exact installed voice named by $env:XIXI_VOICE, otherwise the
        first installed voice whose culture matches $env:XIXI_CULTURE.

    -Action check
        Lists installed recognizer cultures and installed voice names and
        cultures. Nothing else.

    The working directory is expected to be a private per-turn temporary
    directory that holds input.wav and reply.txt.

.PARAMETER Action
    recognize, speak or check.

.ENVIRONMENT
    XIXI_CULTURE  Culture name such as en-US. Required for recognize, and for
                  speak when XIXI_VOICE is not set.
    XIXI_VOICE    Exact installed voice name. Optional for speak.

.EXAMPLE
    powershell -NoProfile -File .\speech.ps1 -Action check

.EXAMPLE
    powershell -NoProfile -File .\speech.ps1 -Action recognize

.NOTES
    Exit codes: 0 success, 1 configuration error, 41 recognition failed,
    44 synthesis failed, 45 input missing, 47 no speech.
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [ValidateSet('recognize', 'speak', 'check')]
    [string]$Action
)

Set-StrictMode -Version 2.0
$ErrorActionPreference = 'Stop'

$script:ExitConfig = 1
$script:ExitAsr = 41
$script:ExitTts = 44
$script:ExitInput = 45
$script:ExitNoSpeech = 47

function Stop-Speech {
    param(
        [Parameter(Mandatory = $true)][int]$Code,
        [Parameter(Mandatory = $true)][string]$Stage
    )
    [Console]::Error.WriteLine("speech.ps1: $Stage failed")
    exit $Code
}

function Get-WorkPath {
    $location = Get-Location
    if ($location.Provider.Name -ne 'FileSystem') {
        Stop-Speech -Code $script:ExitConfig -Stage 'location'
    }
    return $location.ProviderPath
}

function Get-RequiredCulture {
    $raw = [Environment]::GetEnvironmentVariable('XIXI_CULTURE')
    if ([string]::IsNullOrWhiteSpace($raw)) {
        Stop-Speech -Code $script:ExitConfig -Stage 'XIXI_CULTURE'
    }
    try {
        return [System.Globalization.CultureInfo]::new($raw.Trim())
    } catch {
        Stop-Speech -Code $script:ExitConfig -Stage 'XIXI_CULTURE'
    }
}

function Select-VoiceName {
    param([Parameter(Mandatory = $true)]$Synth)
    $voices = @($Synth.GetInstalledVoices())
    $requested = [Environment]::GetEnvironmentVariable('XIXI_VOICE')
    if (-not [string]::IsNullOrWhiteSpace($requested)) {
        $requested = $requested.Trim()
        foreach ($voice in $voices) {
            if ($voice.VoiceInfo.Name -eq $requested) {
                if (-not $voice.Enabled) {
                    Stop-Speech -Code $script:ExitTts -Stage 'voice'
                }
                return $voice.VoiceInfo.Name
            }
        }
        Stop-Speech -Code $script:ExitTts -Stage 'voice'
    }
    $culture = Get-RequiredCulture
    $match = @($voices | Where-Object { $_.Enabled -and $_.VoiceInfo.Culture.Name -eq $culture.Name })
    if ($match.Count -eq 0) {
        Stop-Speech -Code $script:ExitTts -Stage 'voice'
    }
    return $match[0].VoiceInfo.Name
}

function Invoke-Recognize {
    $work = Get-WorkPath
    $wav = Join-Path $work 'input.wav'
    $out = Join-Path $work 'transcript.txt'
    if (-not (Test-Path -LiteralPath $wav -PathType Leaf)) {
        Stop-Speech -Code $script:ExitInput -Stage 'input'
    }
    $culture = Get-RequiredCulture
    Add-Type -AssemblyName System.Speech
    $engine = $null
    $failed = $false
    $parts = @()
    try {
        $engine = [System.Speech.Recognition.SpeechRecognitionEngine]::new($culture)
        $grammar = [System.Speech.Recognition.DictationGrammar]::new()
        $engine.LoadGrammar($grammar)
        $engine.SetInputToWaveFile($wav)
        while ($true) {
            $result = $engine.Recognize()
            if ($null -eq $result) { break }
            if (-not [string]::IsNullOrWhiteSpace($result.Text)) {
                $parts += $result.Text.Trim()
            }
        }
    } catch {
        $failed = $true
    } finally {
        if ($null -ne $engine) { $engine.Dispose() }
    }
    if ($failed) {
        Stop-Speech -Code $script:ExitAsr -Stage 'recognize'
    }
    $text = ($parts -join ' ').Trim()
    if ($text.Length -eq 0) {
        Stop-Speech -Code $script:ExitNoSpeech -Stage 'nospeech'
    }
    $encoding = [System.Text.UTF8Encoding]::new($false)
    [System.IO.File]::WriteAllText($out, $text, $encoding)
}

function Invoke-Speak {
    $work = Get-WorkPath
    $reply = Join-Path $work 'reply.txt'
    $out = Join-Path $work 'output.wav'
    if (-not (Test-Path -LiteralPath $reply -PathType Leaf)) {
        Stop-Speech -Code $script:ExitTts -Stage 'reply'
    }
    $text = $null
    try {
        $text = [System.IO.File]::ReadAllText($reply, [System.Text.Encoding]::UTF8)
    } catch {
        Stop-Speech -Code $script:ExitTts -Stage 'reply'
    }
    if ([string]::IsNullOrWhiteSpace($text)) {
        Stop-Speech -Code $script:ExitTts -Stage 'reply'
    }
    Add-Type -AssemblyName System.Speech
    $synth = $null
    $failed = $false
    try {
        $synth = [System.Speech.Synthesis.SpeechSynthesizer]::new()
        $voiceName = Select-VoiceName -Synth $synth
        $synth.SelectVoice($voiceName)
        $format = [System.Speech.AudioFormat.SpeechAudioFormatInfo]::new(
            16000,
            [System.Speech.AudioFormat.AudioBitsPerSample]::Sixteen,
            [System.Speech.AudioFormat.AudioChannel]::Mono)
        $synth.SetOutputToWaveFile($out, $format)
        $synth.Speak($text)
        $synth.SetOutputToNull()
    } catch {
        $failed = $true
    } finally {
        if ($null -ne $synth) { $synth.Dispose() }
    }
    if ($failed) {
        Stop-Speech -Code $script:ExitTts -Stage 'synthesize'
    }
    if (-not (Test-Path -LiteralPath $out -PathType Leaf)) {
        Stop-Speech -Code $script:ExitTts -Stage 'synthesize'
    }
    if ((Get-Item -LiteralPath $out).Length -le 44) {
        Stop-Speech -Code $script:ExitTts -Stage 'synthesize'
    }
}

function Invoke-Check {
    Add-Type -AssemblyName System.Speech
    $installed = [System.Speech.Recognition.SpeechRecognitionEngine]::InstalledRecognizers()
    foreach ($info in $installed) {
        Write-Output ("recognizer`t{0}" -f $info.Culture.Name)
    }
    $synth = $null
    try {
        $synth = [System.Speech.Synthesis.SpeechSynthesizer]::new()
        foreach ($voice in $synth.GetInstalledVoices()) {
            Write-Output ("voice`t{0}`t{1}" -f $voice.VoiceInfo.Name, $voice.VoiceInfo.Culture.Name)
        }
    } finally {
        if ($null -ne $synth) { $synth.Dispose() }
    }
}

try {
    switch ($Action) {
        'recognize' { Invoke-Recognize }
        'speak' { Invoke-Speak }
        'check' { Invoke-Check }
    }
} catch {
    [Console]::Error.WriteLine('speech.ps1: action failed')
    exit $script:ExitConfig
}

exit 0
