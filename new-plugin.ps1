# Turns a copy of this template into a new plugin: its name, its codes and its type.
# Run it once, straight after creating the new repo from the template:
#
#   .\new-plugin.ps1 -Name "Vocal Chopper" -Code Vch1 -Type Instrument
#
#   -Name   what Waveform shows, spaces allowed
#   -Code   4 characters, unique to this plugin, starting with a capital (Vch1, Pmp1...)
#   -Type   Instrument  plays sound from MIDI (a synth, a sampler)
#           Effect      changes the track's audio (a filter, a pump)
#           Midi        makes or changes MIDI only
param(
    [Parameter(Mandatory = $true)] [string]$Name,
    [Parameter(Mandatory = $true)] [ValidatePattern('^[A-Z][A-Za-z0-9]{3}$')] [string]$Code,
    [ValidateSet("Instrument", "Effect", "Midi")] [string]$Type = "Instrument",
    [string]$Company = "Matthew Bellis",
    [ValidatePattern('^[A-Z][A-Za-z0-9]{3}$')] [string]$Manufacturer = "Mbel"
)

$ErrorActionPreference = "Stop"
$root = $PSScriptRoot
$project = $Name -replace '[^A-Za-z0-9]', ''
if (-not $project) { throw "The name needs at least one letter or number." }
$bundle = "com." + (($Company -replace '[^A-Za-z0-9]', '').ToLower()) + "." + $project.ToLower()

$flags = @{
    Instrument = @{ IS_SYNTH = "TRUE";  NEEDS_MIDI_INPUT = "TRUE";  NEEDS_MIDI_OUTPUT = "FALSE"; IS_MIDI_EFFECT = "FALSE" }
    Effect     = @{ IS_SYNTH = "FALSE"; NEEDS_MIDI_INPUT = "FALSE"; NEEDS_MIDI_OUTPUT = "FALSE"; IS_MIDI_EFFECT = "FALSE" }
    Midi       = @{ IS_SYNTH = "FALSE"; NEEDS_MIDI_INPUT = "TRUE";  NEEDS_MIDI_OUTPUT = "TRUE";  IS_MIDI_EFFECT = "TRUE" }
}[$Type]

# Reads a file, changes it, writes it back (UTF-8 without a BOM, line endings kept)
function Update-File ([string]$relative, [scriptblock]$change) {
    $path = Join-Path $root $relative
    $text = [IO.File]::ReadAllText($path)
    $changed = & $change $text
    [IO.File]::WriteAllText($path, $changed, (New-Object System.Text.UTF8Encoding $false))
    Write-Host "  updated $relative"
}

Write-Host "Making this '$Name' ($project, $Type, code $Code)..." -ForegroundColor Cyan

Update-File "CMakeLists.txt" {
    param($t)
    $t = $t -replace '(?m)^set\(PROJECT_NAME "[^"]*"\)', "set(PROJECT_NAME `"$project`")"
    $t = $t -replace '(?m)^set\(PRODUCT_NAME "[^"]*"\)', "set(PRODUCT_NAME `"$Name`")"
    $t = $t -replace '(?m)^set\(COMPANY_NAME "[^"]*"\)', "set(COMPANY_NAME `"$Company`")"
    $t = $t -replace '(?m)^set\(BUNDLE_ID "[^"]*"\)', "set(BUNDLE_ID `"$bundle`")"
    $t = $t -replace '(?m)^(\s*)PLUGIN_MANUFACTURER_CODE \w+', "`${1}PLUGIN_MANUFACTURER_CODE $Manufacturer"
    $t = $t -replace '(?m)^(\s*)PLUGIN_CODE \w+', "`${1}PLUGIN_CODE $Code"
    foreach ($flag in $flags.Keys) {
        $t = $t -replace "(?m)^(\s*)$flag \w+", "`${1}$flag $($flags[$flag])"
    }
    $t
}

Update-File ".github\workflows\build_and_test.yml" {
    param($t)
    $t -replace '(?m)^name: [^\r\n]*', "name: $Name"
}

foreach ($file in "README.md", "CLAUDE.md") {
    Update-File $file {
        param($t)
        ($t -replace 'My Plugin', $Name) -replace 'MyPlugin', $project
    }
}

Write-Host "`nDone. Next:" -ForegroundColor Green
Write-Host "  .\build.cmd       builds it and copies it to ..\VST3 for Waveform"
Write-Host "  .\build.cmd -Test runs the tests"
Write-Host "Then commit and push: the cloud build runs on GitHub."
